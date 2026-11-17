/** @file drv_adxl355.c
 * @brief ADXL355器件语义的唯一实现；SPI硬件/DMA访问通过BSP完成。
 * @details 初始化：上电等待 -> NVM就绪 -> 身份校验 -> 影子基线 -> 待机配置/读回 -> 测量。
 *          请求：接受参数 -> Step发起DMA -> AO通知后收取 -> 校验 -> TakeResult。
 *          所有等待记录毫秒起点后返回，不忙等，不在ISR中解析或访问器件API。
 */
#include "drv_adxl355.h"
#include "bsp.h"
#include <string.h>
/* ==================== 私有状态和函数声明 ==================== */
/**
 * @brief 器件主状态，保存在device->phase中，描述初始化和自动最新值采样的进度。
 * @note 这些值是驱动内部的流程状态，不是对外返回的错误码。
 *       NVM/ID/SHADOW/DATA既决定发起哪笔SPI读取，也决定DMA完成后如何解释结果。
 */
enum
{
    ADXL355_STATE_WAIT_POWER, /**< 等待上电稳定时间，到期后读取STATUS并进入NVM检查。 */
    ADXL355_STATE_NVM, /**< 检查NVM_BUSY；忙则后续Step重读，超时失败，就绪后读取身份。 */
    ADXL355_STATE_ID, /**< 读取并校验AD/MEMS/PART标识，成功后读取工厂影子寄存器。 */
    ADXL355_STATE_SHADOW, /**< 首次保存0x50..0x54基线，恢复时比对；通过后启动完整配置流程。 */
    ADXL355_STATE_MEASURE, /**< 初始化完成，等待DRDY；允许自动采样时发起XYZ九字节读取。 */
    ADXL355_STATE_DATA, /**< 等待XYZ读取完成，解码并更新时间戳，再回到MEASURE。 */
    ADXL355_STATE_FAILED /**< 故障停采；允许自动恢复时等待重试间隔，严重错误需显式处理。 */
};

/**
 * @brief 单次异步API请求的子阶段，保存在device->api.phase中。
 * @note 与器件主状态分开：主状态表示器件处境，子阶段表示当前请求走到哪一步。
 *       ProcessRequest按阶段发起DMA，完成后AdvanceRequestPhase校验结果并推进下一阶段。
 *       WAIT阶段只比较毫秒时间后返回，不阻塞AO；VERIFY失败不会提交目标配置。
 */
enum
{
    /* 普通读取、在线单字节设置及温度一致性检查。 */
    ADXL355_PHASE_READ = 1, /**< 读取请求指定的寄存器；温度读取后还需TEMP_HIGH复核。 */
    ADXL355_PHASE_WRITE, /**< 写入单字节HPF/自检设置；DMA完成后进入VERIFY读回。 */
    ADXL355_PHASE_VERIFY, /**< 读回并比较单字节目标值，一致才更新配置缓存并结束请求。 */
    ADXL355_PHASE_TEMP_HIGH, /**< 重读TEMP2，与先前两字节的高位比较；跨更新则有限重试。 */

    /* FIFO读取：先取状态/数量，再读取数据，最后确认读取后的状态。 */
    ADXL355_PHASE_FIFO_STATUS, /**< 读取STATUS/FIFO_ENTRIES，保存溢出标志并限定读取组数。 */
    ADXL355_PHASE_FIFO_DATA, /**< 从FIFO_DATA突发读取完整XYZ组，检查标记并保存数据副本。 */
    ADXL355_PHASE_FIFO_ACK, /**< 再读状态/余量，确认水位并合并期间新增的溢出标志，然后交付。 */

    /* 软件复位：等待NVM完成并验证身份，早期修订额外比较工厂影子基线。 */
    ADXL355_PHASE_RESET_WRITE, /**< 向RESET写入0x52并累计尝试次数，完成后开始复位等待。 */
    ADXL355_PHASE_RESET_WAIT, /**< 等待复位稳定时间，到期进入RESET_NVM检查。 */
    ADXL355_PHASE_RESET_NVM, /**< 检查NVM_BUSY；就绪后读身份，超时结束请求并报告错误。 */
    ADXL355_PHASE_RESET_ID, /**< 验证复位后身份；REVID<=1转影子检查，否则直接恢复配置。 */
    ADXL355_PHASE_RESET_SHADOW, /**< 对比冷启动影子基线；不匹配则有界重试，通过后恢复配置。 */

    /* 完整配置：保持待机写入/读回，验证后才恢复目标电源模式。 */
    ADXL355_PHASE_CFG_STANDBY, /**< 写POWER_CTL进入待机，防止写入过程中使用部分生效的配置。 */
    ADXL355_PHASE_CFG_WAIT, /**< 等待待机稳定时间，到期后写入整段目标配置。 */
    ADXL355_PHASE_CFG_WRITE, /**< 连续写0x1E..0x2E，暂时强制POWER_CTL保持待机。 */
    ADXL355_PHASE_CFG_VERIFY, /**< 读回整段并逐字节比对；一致后进入目标电源恢复阶段。 */
    ADXL355_PHASE_CFG_POWER, /**< 写入目标POWER_CTL，恢复调用方指定的测量/待机及通路开关。 */
    ADXL355_PHASE_CFG_POWER_VERIFY /**< 读回POWER_CTL，一致才提交target到config并完成请求。 */
};

/** @brief 把命令和数据复制到实例缓冲后发起DMA；true已接受，false未启动。 */
static bool Adxl355_StartTransfer(DrvAdxl355 *device, uint32_t now, uint8_t address, uint16_t count,
                                  bool read, const uint8_t *data);
/** @brief 非阻塞收取DMA结果并检查超时；0等待，正值完成，负值错误/超时。 */
static int Adxl355_PollTransfer(DrvAdxl355 *device, uint32_t now);
/** @brief 取消在途SPI，记录故障原因/重试时间并进入FAILED；返回-1通知调用方。 */
static int Adxl355_FailInitialization(DrvAdxl355 *device, uint32_t now, uint8_t reason);
/** @brief 推进一个异步请求：至多收取一笔结果、发起一笔DMA，等待时立即返回。 */
static int Adxl355_ProcessRequest(DrvAdxl355 *device, uint32_t now);
/** @brief 保存最终结果及状态；初始化成功返回2，普通请求结果就绪返回3。 */
static int Adxl355_CompleteRequest(DrvAdxl355 *device, uint32_t now, int code, uint16_t size);
/** @brief 检查就绪及事务槽所有权并登记请求；返回接受/忙/未就绪等API状态码。 */
static int Adxl355_AcceptRequest(DrvAdxl355 *device, uint8_t op, uint8_t phase);
/** @brief 将完整配置编码为0x1E..0x2E的17字节寄存器镜像，高字节在前。 */
static void Adxl355_PackConfig(const DrvAdxl355Config *config, uint8_t data[ADXL355_CONFIG_BYTES]);
/** @brief 把17字节配置镜像解码为结构体；字段合法性仍由ConfigValid另行检查。 */
static void Adxl355_UnpackConfig(DrvAdxl355Config *config,
                                 const uint8_t data[ADXL355_CONFIG_BYTES]);

/* ==================== 配置校验与寄存器编解码 ==================== */
/** @brief 软件写掩码为0表示只读或保留地址；RESET由安全复位API单独管理。 */
uint8_t DRV_Adxl355_WriteMask(uint8_t address)
{
    if ((address >= ADXL355_REG_OFFSET_X_H && address <= ADXL355_REG_OFFSET_Z_L) ||
        (address >= ADXL355_REG_ACT_THRESH_H && address <= ADXL355_REG_ACT_COUNT) ||
        address == ADXL355_REG_INT_MAP)
    {
        return 0xFF;
    }
    switch (address)
    {
    case ADXL355_REG_ACT_EN:
        return 7;
    case ADXL355_REG_FILTER:
        return 0x7F;
    case ADXL355_REG_FIFO_SAMPLES:
        return 0x7F;
    case ADXL355_REG_SYNC:
        return 7;
    case ADXL355_REG_RANGE:
        return 0xC3;
    case ADXL355_REG_POWER_CTL:
        return 7;
    case ADXL355_REG_SELF_TEST:
        return 3;
    default:
        return 0;
    }
}

/** @brief 装载项目默认配置；全配置提交会先待机、写入/读回，再恢复目标电源模式。 */
void DRV_Adxl355_DefaultConfig(DrvAdxl355Config *config)
{
    if (!config)
    {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->range = APP_CFG_ACCEL_RANGE;
    config->odr = APP_CFG_ACCEL_FILTER;
    config->hpf = APP_CFG_ACCEL_HPF;
    config->watermark = APP_CFG_ACCEL_WATERMARK;
    config->activityCount = 1;
    config->i2cHighSpeed = true;
#if APP_CFG_ACCEL_STREAM_ENABLE
    config->intMap = ADXL355_INT_FULL1;
    config->interruptHigh = true;
#endif
}

/** @brief 检查所有枚举、保留值、水位1..96及活动计数1..255。 */
bool DRV_Adxl355_ConfigValid(const DrvAdxl355Config *config)
{
    if (!config)
    {
        return false;
    }
    /* 先检查各字段取值范围，再拒绝硬件枚举中的保留编码。 */
    if (config->range < ADXL355_RANGE_2G || config->range > ADXL355_RANGE_8G ||
        config->odr > ADXL355_ODR_3_90625 || config->hpf > ADXL355_HPF_6 || config->watermark < 1 ||
        config->watermark > ADXL355_FIFO_WORDS || config->activityAxes > 7 ||
        config->activityCount == 0)
    {
        return false;
    }
    if (config->selfTest != ADXL355_SELF_OFF && config->selfTest != ADXL355_SELF_BASELINE &&
        config->selfTest != ADXL355_SELF_FORCE)
    {
        return false;
    }
    return config->sync == ADXL355_SYNC_INTERNAL || config->sync == ADXL355_SYNC_INTERPOLATED ||
           config->sync == ADXL355_SYNC_EXT_CLOCK || config->sync == ADXL355_SYNC_EXT_DIRECT ||
           config->sync == ADXL355_SYNC_EXT_INTERPOLATED;
}

/** @brief 把目标配置编码为0x1E..0x2E连续17字节，不提交至已验证配置。 */
static void Adxl355_PackConfig(const DrvAdxl355Config *config, uint8_t bytes[ADXL355_CONFIG_BYTES])
{
    /* 0x1E..0x23：XYZ偏移各占两字节，高字节先传输。 */
    for (unsigned i = 0; i < 3; ++i)
    {
        uint16_t value = (uint16_t)config->offset[i];
        bytes[i * 2] = (uint8_t)(value >> 8);
        bytes[i * 2 + 1] = (uint8_t)value;
    }
    /* 0x24..0x27：活动检测轴、16位阈值、连续超阈值次数。 */
    bytes[6] = config->activityAxes;
    bytes[7] = (uint8_t)(config->activityThreshold >> 8);
    bytes[8] = (uint8_t)config->activityThreshold;
    bytes[9] = config->activityCount;
    /* FILTER高三位为HPF，低四位为ODR；FIFO水位的单位为单轴字。 */
    bytes[10] = (uint8_t)((config->hpf << 4) | config->odr);
    bytes[11] = config->watermark;
    /* 0x2A..0x2E：中断映射、同步、量程/极性、电源控制、自检。 */
    bytes[12] = config->intMap;
    bytes[13] = config->sync;
    bytes[14] = (uint8_t)(config->range | (config->interruptHigh ? 0x40U : 0U) |
                          (config->i2cHighSpeed ? 0x80U : 0U));
    bytes[15] = (uint8_t)((config->standby ? 1U : 0U) | (config->temperatureOff ? 2U : 0U) |
                          (config->drdyOff ? 4U : 0U));
    bytes[16] = config->selfTest;
}

/** @brief 解码配置寄存器快照，调用方仍需校验枚举和保留位。 */
static void Adxl355_UnpackConfig(DrvAdxl355Config *config,
                                 const uint8_t bytes[ADXL355_CONFIG_BYTES])
{
    /* 0x1E..0x23：XYZ偏移各占两字节，高字节先传输。 */
    for (unsigned i = 0; i < 3; ++i)
    {
        uint32_t value = ((uint32_t)bytes[i * 2] << 8) | bytes[i * 2 + 1];
        config->offset[i] = (int16_t)((int32_t)value - ((value & 0x8000U) ? 65536 : 0));
    }
    config->activityAxes = bytes[6];
    config->activityThreshold = (uint16_t)(((uint16_t)bytes[7] << 8) | bytes[8]);
    config->activityCount = bytes[9];
    config->odr = bytes[10] & 15U;
    config->hpf = bytes[10] >> 4;
    config->watermark = bytes[11];
    config->intMap = bytes[12];
    config->sync = bytes[13];
    config->range = bytes[14] & 3U;
    config->interruptHigh = (bytes[14] & 0x40U) != 0;
    config->i2cHighSpeed = (bytes[14] & 0x80U) != 0;
    config->standby = (bytes[15] & 1U) != 0;
    config->temperatureOff = (bytes[15] & 2U) != 0;
    config->drdyOff = (bytes[15] & 4U) != 0;
    config->selfTest = bytes[16];
}

/* ==================== 原始数据解码与物理量换算 ==================== */
/** @brief 高位优先20位二补码转换；忽略最低四位标志/保留位。 */
int32_t DRV_Adxl355_Decode(const uint8_t bytes[3])
{
    if (!bytes)
    {
        return 0;
    }
    /* 高20位是二补码；低4位保留/携带FIFO标志，拼接后显式扩展符号。 */
    uint32_t value = ((uint32_t)bytes[0] << 12) | ((uint32_t)bytes[1] << 4) | (bytes[2] >> 4);
    return (int32_t)value - ((value & 0x80000U) ? 0x100000 : 0);
}

/** @brief 根据有效量程转换为微g；非法原始范围或量程返回0。 */
int32_t DRV_Adxl355_MicroG(int32_t raw, uint8_t range)
{
    if (range < 1 || range > 3 || raw < -524288 || raw > 524287)
    {
        return 0;
    }
    /* ±2g标称256000 LSB/g；量程扩大一倍则灵敏度减半，64位中间值避免溢出。 */
    int64_t value = (int64_t)raw * 1000000 * (1U << (range - 1U));
    return (int32_t)((value + (value < 0 ? -128000 : 128000)) / 256000);
}

/** @brief 标称未校准温度，单位0.001℃。 */
int32_t DRV_Adxl355_TemperatureMilliC(uint16_t raw)
{
    if (raw > 4095)
    {
        return INT32_MIN;
    }
    /* 手册标称25℃对应1885码，斜率为-9.05 LSB/℃；该换算未做温度校准。 */
    int32_t value = (1885 - (int32_t)raw) * 100000;
    return 25000 + (value + (value < 0 ? -452 : 452)) / 905;
}

/** @brief 按FIFO的X标记恢复完整XYZ组；错轴或空字后重新同步，不输出半组。 */
int DRV_Adxl355_FifoDecode(const uint8_t *data, uint16_t size, DrvAccelSample *samples,
                           uint8_t capacity, uint8_t *count)
{
    if (!data || !samples || !count || size % 3U || size > ADXL355_FIFO_BYTES)
    {
        return DRV_API_ARGUMENT;
    }
    *count = 0;
    unsigned axis = 0;
    int error = DRV_API_OK;
    DrvAccelSample frame = {0, 0, 0, 0};
    for (unsigned i = 0; i < size; i += 3)
    {
        /* X标记用来重新寻找XYZ边界，空字/半组不能输出为完整样本。 */
        uint8_t flags = data[i + 2] & 3U;
        if (flags & ADXL355_FIFO_EMPTY)
        {
            axis = 0;
            error = DRV_API_FIFO_ALIGN;
            continue;
        }
        if (flags & ADXL355_FIFO_X_MARKER)
        {
            if (axis)
            {
                error = DRV_API_FIFO_ALIGN;
            }
            frame.x = DRV_Adxl355_Decode(data + i);
            axis = 1;
        }
        else if (axis == 1)
        {
            frame.y = DRV_Adxl355_Decode(data + i);
            axis = 2;
        }
        else if (axis == 2)
        {
            frame.z = DRV_Adxl355_Decode(data + i);
            axis = 0;
            if (*count >= capacity)
            {
                return DRV_API_CAPACITY;
            }
            samples[(*count)++] = frame;
        }
        else
        {
            error = DRV_API_FIFO_ALIGN;
        }
    }
    return axis ? DRV_API_FIFO_ALIGN : error;
}

/* ==================== 初始化、SPI传输和自动采样 ==================== */
/** @brief 冷启动自定义配置；非法配置立即返回false且不开始传输。 */
bool DRV_Adxl355_InitConfigured(DrvAdxl355 *device, uint32_t now, const DrvAdxl355Config *config)
{
    if (!device || !DRV_Adxl355_ConfigValid(config))
    {
        return false;
    }
    DrvAdxl355Config copy = *config;
    memset(device, 0, sizeof(*device));
    device->config = device->target = copy;
    device->autoRead = true;
    device->since = now;
    device->phase = ADXL355_STATE_WAIT_POWER;
    return true;
}

/** @brief 冷启动默认配置，不执行软件复位；shadow基线仅在已知真实上电后首次建立。 */
void DRV_Adxl355_Init(DrvAdxl355 *device, uint32_t now)
{
    DrvAdxl355Config config;
    DRV_Adxl355_DefaultConfig(&config);
    (void)DRV_Adxl355_InitConfigured(device, now, &config);
}

/** @brief 关闭自动最新值读取后可手动管理FIFO，不取消在途DMA。 */
void DRV_Adxl355_AutoRead(DrvAdxl355 *device, bool enable)
{
    if (device)
    {
        device->autoRead = enable;
    }
}

/** @brief 总线故障后重新初始化但保留工厂影子基线；不能用它覆盖软件复位校验失败。 */
void DRV_Adxl355_Reinitialize(DrvAdxl355 *device, uint32_t now)
{
    if (!device)
    {
        return;
    }
    BSP_spiCancel();
    device->pending = device->ready = device->api.done = false;
    device->api.op = DRV_OP_NONE;
    device->since = now;
    device->phase = ADXL355_STATE_WAIT_POWER;
    device->recoveryRequired = false;
}

/** @brief 停止事务，记录初始化/自动采样故障和重试时间。 */
static int Adxl355_FailInitialization(DrvAdxl355 *device, uint32_t now, uint8_t reason)
{
    BSP_spiCancel();
    device->ready = device->pending = false;
    device->phase = ADXL355_STATE_FAILED;
    device->api.op = DRV_OP_NONE;
    device->fault = reason;
    device->retry = now;
    return -1;
}

/** @brief 构造并提交一笔SPI DMA，输入复制进实例tx；true表示BSP接受。 */
static bool Adxl355_StartTransfer(DrvAdxl355 *device, uint32_t now, uint8_t address, uint16_t bytes,
                                  bool read, const uint8_t *data)
{
    if (bytes + 1U > sizeof(device->tx) || (!read && !data))
    {
        return false;
    }
    /* 命令=(地址<<1)|读写位；rx[0]为命令阶段占位，实际数据从rx[1]开始。 */
    device->size = bytes + 1U;
    memset(device->tx, 0, device->size);
    device->tx[0] = (uint8_t)((address << 1) | (read ? 1U : 0U));
    if (!read)
    {
        memcpy(device->tx + 1, data, bytes);
    }
    if (!BSP_spiStart(device->tx, device->size))
    {
        return false;
    }
    device->pending = true;
    device->transaction = now;
    return true;
}

/** @brief 立即收取结果：0等待，正值完成，负值错误/超时；不阻塞。 */
static int Adxl355_PollTransfer(DrvAdxl355 *device, uint32_t now)
{
    int result = BSP_spiTake(device->rx, device->size);
    if (!result && now - device->transaction >= APP_CFG_ACCEL_SPI_TIMEOUT_MS)
    {
        result = DRV_API_TIMEOUT;
    }
    if (result)
    {
        device->pending = false;
    }
    return result;
}

/** @brief 推进初始化/自动采样/请求状态，等待硬件时立即返回；返回值含义见头文件。 */
int DRV_Adxl355_Step(DrvAdxl355 *device, uint32_t now)
{
    if (!device)
    {
        return -1;
    }
    /* 完成结果未交付时暂停自动读取，避免后续DMA覆盖结果。 */
    if (device->api.done)
    {
        return 0;
    }
    if (device->api.op)
    {
        return Adxl355_ProcessRequest(device, now);
    }
    if (device->phase == ADXL355_STATE_FAILED)
    {
        if (!device->recoveryRequired && now - device->retry >= APP_CFG_ACCEL_RETRY_MS)
        {
            DRV_Adxl355_Reinitialize(device, now);
        }
        return 0;
    }
    if (device->pending)
    {
        int result = Adxl355_PollTransfer(device, now);
        if (result < 0)
        {
            return Adxl355_FailInitialization(device, now, DRV_ACCEL_IO);
        }
        if (!result)
        {
            return 0;
        }
        switch (device->phase)
        {
        case ADXL355_STATE_NVM:
            if (device->rx[1] & ADXL355_STATUS_NVM_BUSY)
            {
                if (now - device->since >= APP_CFG_ACCEL_INIT_TIMEOUT_MS)
                {
                    return Adxl355_FailInitialization(device, now, DRV_ACCEL_NVM);
                }
                return 0;
            }
            device->phase = ADXL355_STATE_ID;
            break;
        case ADXL355_STATE_ID:
            memcpy(device->ids, device->rx + 1, 4);
            if (device->ids[0] != 0xAD || device->ids[1] != 0x1D || device->ids[2] != 0xED)
            {
                return Adxl355_FailInitialization(device, now, DRV_ACCEL_ID);
            }
            device->phase = ADXL355_STATE_SHADOW;
            break;
        case ADXL355_STATE_SHADOW:
            /* 恢复只能比较冷启动基线，不能把错误影子值学习成新基线。 */
            if (device->shadowValid && memcmp(device->shadow, device->rx + 1, 5))
            {
                device->recoveryRequired = true;
                return Adxl355_FailInitialization(device, now, DRV_ACCEL_CONFIG);
            }
            memcpy(device->shadow, device->rx + 1, 5);
            device->shadowValid = true;
            device->target = device->config;
            device->api.op = DRV_OP_INIT;
            device->api.phase = ADXL355_PHASE_CFG_STANDBY;
            return Adxl355_ProcessRequest(device, now);
        case ADXL355_STATE_DATA:
            device->sample.x = DRV_Adxl355_Decode(device->rx + 1);
            device->sample.y = DRV_Adxl355_Decode(device->rx + 4);
            device->sample.z = DRV_Adxl355_Decode(device->rx + 7);
            device->sample.ms = now;
            device->phase = ADXL355_STATE_MEASURE;
            device->lastSample = now;
            return 1;
        default:
            return Adxl355_FailInitialization(device, now, DRV_ACCEL_IO);
        }
    }
    uint8_t address = 0;
    uint16_t bytes = 0;
    switch (device->phase)
    {
    case ADXL355_STATE_WAIT_POWER:
        if (now - device->since < APP_CFG_ACCEL_POWERUP_MS)
        {
            return 0;
        }
        device->phase = ADXL355_STATE_NVM;
        address = ADXL355_REG_STATUS;
        bytes = 1;
        break;
    case ADXL355_STATE_NVM:
        address = ADXL355_REG_STATUS;
        bytes = 1;
        break;
    case ADXL355_STATE_ID:
        address = ADXL355_REG_DEVID_AD;
        bytes = 4;
        break;
    case ADXL355_STATE_SHADOW:
        address = ADXL355_REG_SHADOW_FIRST;
        bytes = 5;
        break;
    case ADXL355_STATE_MEASURE:
    {
        if (!device->autoRead || device->config.standby || device->config.drdyOff ||
            device->config.sync)
        {
            return 0;
        }
        /* 低ODR至少允许三个采样周期，避免把正常慢采样误判为停滞。 */
        uint32_t stale = APP_CFG_ACCEL_STALE_MS;
        uint32_t period = (1000UL * (1UL << device->config.odr) + 3999U) / 4000U;
        if (stale < 3U * period)
        {
            stale = 3U * period;
        }
        if (now - device->lastSample >= stale)
        {
            return Adxl355_FailInitialization(device, now, DRV_ACCEL_STALE);
        }
        if (!BSP_accelDataReady())
        {
            return 0;
        }
        device->phase = ADXL355_STATE_DATA;
        address = ADXL355_REG_XDATA3;
        bytes = 9;
        break;
    }
    default:
        return 0;
    }
    return Adxl355_StartTransfer(device, now, address, bytes, true, 0)
               ? 0
               : Adxl355_FailInitialization(device, now, DRV_ACCEL_IO);
}

/* ==================== 公开异步请求入口 ==================== */
/** @brief 统一仲裁唯一事务槽，结果尚未消费也视为忙。 */
static int Adxl355_AcceptRequest(DrvAdxl355 *device, uint8_t op, uint8_t phase)
{
    if (!device)
    {
        return DRV_API_ARGUMENT;
    }
    if (device->pending || device->api.op || device->api.done)
    {
        return DRV_API_BUSY;
    }
    if (!device->ready)
    {
        return DRV_API_NOT_READY;
    }
    memset(&device->api, 0, sizeof(device->api));
    device->api.op = op;
    device->api.phase = phase;
    return DRV_API_OK;
}

/** @brief 提交完整目标配置，经待机写入和逐字节读回后才提交为生效配置。 */
int DRV_Adxl355_Configure(DrvAdxl355 *device, const DrvAdxl355Config *config)
{
    if (!DRV_Adxl355_ConfigValid(config))
    {
        return DRV_API_ARGUMENT;
    }
    int result = Adxl355_AcceptRequest(device, DRV_OP_CONFIG, ADXL355_PHASE_CFG_STANDBY);
    if (!result)
    {
        device->target = *config;
    }
    return result;
}

/** @brief 设置±2/4/8g，成功后config.range才更新，后续换算须使用该量程。 */
int DRV_Adxl355_SetRange(DrvAdxl355 *device, DrvAccelRange range)
{
    if (!device || (unsigned)range < 1 || (unsigned)range > 3)
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.range = (uint8_t)range;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief 同时设置ODR/LPF及HPF档位；执行待机配置流程。 */
int DRV_Adxl355_SetFilter(DrvAdxl355 *device, DrvAccelOdr odr, DrvAccelHpf hpf)
{
    if (!device || (unsigned)odr > 10 || (unsigned)hpf > 6)
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.odr = (uint8_t)odr;
    config.hpf = (uint8_t)hpf;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief 仅修改HPF并读回校验，允许测量时更新，不清空FIFO。 */
int DRV_Adxl355_SetHighPass(DrvAdxl355 *device, DrvAccelHpf hpf)
{
    if (!device || (unsigned)hpf > 6)
    {
        return DRV_API_ARGUMENT;
    }
    int result = Adxl355_AcceptRequest(device, DRV_OP_HPF, ADXL355_PHASE_WRITE);
    if (!result)
    {
        device->api.address = ADXL355_REG_FILTER;
        device->api.value = (uint8_t)(((unsigned)hpf << 4) | device->config.odr);
    }
    return result;
}

/** @brief 水位单位是单轴字数，范围1..96；建议使用3的倍数。 */
int DRV_Adxl355_SetFifoWatermark(DrvAdxl355 *device, uint8_t words)
{
    if (!device)
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.watermark = words;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief INT_MAP使用ADXL355_INT_*按位或；极性仅作用于INT1/2。 */
int DRV_Adxl355_SetInterrupts(DrvAdxl355 *device, uint8_t map, bool activeHigh)
{
    if (!device)
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.intMap = map;
    config.interruptHigh = activeHigh;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief axes使用ACT_X/Y/Z，阈值单位=8个原始计数，连续次数1..255。 */
int DRV_Adxl355_SetActivity(DrvAdxl355 *device, uint8_t axes, uint16_t threshold, uint8_t count)
{
    if (!device)
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.activityAxes = axes;
    config.activityThreshold = threshold;
    config.activityCount = count;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief 三个有符号16位修正量会被加到结果；每单位=16个原始计数。 */
int DRV_Adxl355_SetOffsets(DrvAdxl355 *device, int16_t x, int16_t y, int16_t z)
{
    if (!device)
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.offset[0] = x;
    config.offset[1] = y;
    config.offset[2] = z;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief 设置待机、温度及DRDY开关；关闭数据通路后相关读取返回NOT_READY。 */
int DRV_Adxl355_SetPower(DrvAdxl355 *device, bool standby, bool temperatureEnabled,
                         bool drdyEnabled)
{
    if (!device)
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.standby = standby;
    config.temperatureOff = !temperatureEnabled;
    config.drdyOff = !drdyEnabled;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief 外部模式需调用方先具备手册要求的SYNC/1.024MHz硬件信号；本接口不改GPIO方向。 */
int DRV_Adxl355_SetSync(DrvAdxl355 *device, DrvAccelSync sync)
{
    if (!device || (sync != 0 && sync != 2 && sync != 4 && sync != 5 && sync != 6))
    {
        return DRV_API_ARGUMENT;
    }
    DrvAdxl355Config config = device->config;
    config.sync = (uint8_t)sync;
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief OFF/BASELINE/FORCE控制；上层需等待稳定、比较均值并恢复OFF。 */
int DRV_Adxl355_SetSelfTest(DrvAdxl355 *device, DrvAccelSelfTest mode)
{
    if (mode != 0 && mode != 1 && mode != 3)
    {
        return DRV_API_ARGUMENT;
    }
    int result = Adxl355_AcceptRequest(device, DRV_OP_SELF_TEST, ADXL355_PHASE_WRITE);
    if (!result)
    {
        device->api.address = ADXL355_REG_SELF_TEST;
        device->api.value = (uint8_t)mode;
    }
    return result;
}

/** @brief 只允许普通连续寄存器区，排除FIFO特殊端口和RESET。 */
static bool Adxl355_IsReadableRange(uint8_t address, uint16_t count)
{
    unsigned end = (unsigned)address + count;
    return count && ((address <= 0x10U && end <= 0x11U) || (address >= 0x1EU && end <= 0x2FU) ||
                     (address >= 0x50U && end <= 0x55U));
}

/** @brief 普通寄存器连续读；拒绝保留区/RESET/FIFO跨地址读取。FIFO必须使用ReadFifo。 */
int DRV_Adxl355_ReadRegisters(DrvAdxl355 *device, uint8_t address, uint16_t count)
{
    if (!Adxl355_IsReadableRange(address, count))
    {
        return DRV_API_ARGUMENT;
    }
    int result = Adxl355_AcceptRequest(device, DRV_OP_READ, ADXL355_PHASE_READ);
    if (!result)
    {
        device->api.address = address;
        device->api.count = count;
    }
    return result;
}

/** @brief 配置寄存器受保护写入；检查保留位并通过完整配置流程验证，RESET必须用SoftReset。 */
int DRV_Adxl355_WriteRegisters(DrvAdxl355 *device, uint8_t address, const uint8_t *data,
                               uint16_t count)
{
    if (!device || !data || !count || address < 0x1E || (unsigned)address + count > 0x2F)
    {
        return DRV_API_ARGUMENT;
    }
    uint8_t bytes[ADXL355_CONFIG_BYTES];
    Adxl355_PackConfig(&device->config, bytes);
    for (unsigned i = 0; i < count; ++i)
    {
        uint8_t mask = DRV_Adxl355_WriteMask((uint8_t)(address + i));
        if (!mask || (data[i] & (uint8_t)~mask))
        {
            return DRV_API_ARGUMENT;
        }
        bytes[address - 0x1EU + i] = data[i];
    }
    if (address == 0x2E && count == 1)
    {
        return DRV_Adxl355_SetSelfTest(device, (DrvAccelSelfTest)data[0]);
    }
    DrvAdxl355Config config;
    Adxl355_UnpackConfig(&config, bytes);
    return DRV_Adxl355_Configure(device, &config);
}

/** @brief 登记读请求，下一次Step才启动DMA。 */
static int Adxl355_RequestRead(DrvAdxl355 *device, uint8_t op, uint8_t address, uint16_t count)
{
    int result = Adxl355_AcceptRequest(device, op, ADXL355_PHASE_READ);
    if (!result)
    {
        device->api.address = address;
        device->api.count = count;
    }
    return result;
}

/** @brief 请求最新XYZ九字节；按数据就绪调度，单纯连续读不承诺完整连续采样。 */
int DRV_Adxl355_ReadSample(DrvAdxl355 *device)
{
    if (device && device->config.standby)
    {
        return DRV_API_NOT_READY;
    }
    return Adxl355_RequestRead(device, DRV_OP_SAMPLE, ADXL355_REG_XDATA3, 9);
}

/** @brief TEMP2/TEMP1突发读后重读TEMP2，检查跨字节更新；有限重试后报告不一致。 */
int DRV_Adxl355_ReadTemperature(DrvAdxl355 *device)
{
    if (device && (device->config.standby || device->config.temperatureOff))
    {
        return DRV_API_NOT_READY;
    }
    return Adxl355_RequestRead(device, DRV_OP_TEMPERATURE, ADXL355_REG_TEMP2, 2);
}

/** @brief 读取一次STATUS并保存快照，读清副作用由实例拥有者统一处理。 */
int DRV_Adxl355_ReadStatus(DrvAdxl355 *device)
{
    return Adxl355_RequestRead(device, DRV_OP_STATUS, ADXL355_REG_STATUS, 1);
}

/** @brief 先读取状态/数量，再从0x11独立突发读取至多maxFrames组，保留覆盖丢样标志。 */
int DRV_Adxl355_ReadFifo(DrvAdxl355 *device, uint8_t maxFrames)
{
    if (!maxFrames || maxFrames > APP_CFG_ACCEL_FIFO_FRAMES)
    {
        return DRV_API_ARGUMENT;
    }
    int result = Adxl355_AcceptRequest(device, DRV_OP_FIFO, ADXL355_PHASE_FIFO_STATUS);
    if (!result)
    {
        device->api.count = (uint16_t)maxFrames * 9U;
    }
    return result;
}

/** @brief REVID<=1使用初始化保存的0x50..0x54基线校验，有限重试并恢复原配置。 */
int DRV_Adxl355_SoftReset(DrvAdxl355 *device)
{
    if (!device)
    {
        return DRV_API_ARGUMENT;
    }
    if (device->ids[3] <= 1 && !device->shadowValid)
    {
        return DRV_API_RESET_SHADOW;
    }
    int result = Adxl355_AcceptRequest(device, DRV_OP_RESET, ADXL355_PHASE_RESET_WRITE);
    if (!result)
    {
        device->target = device->config;
    }
    return result;
}

/** @brief 取走一次完成结果；未取走前不开始下一请求或自动采样。 */
bool DRV_Adxl355_TakeResult(DrvAdxl355 *device, DrvAdxl355Result *result)
{
    if (!device || !result || !device->api.done)
    {
        return false;
    }
    *result = device->api.result;
    device->api.done = false;
    device->api.op = DRV_OP_NONE;
    return true;
}

/** @brief 再读取AD/MEMS/PART/REV四字节身份信息。 */
int DRV_Adxl355_ReadIdentity(DrvAdxl355 *device)
{
    return Adxl355_RequestRead(device, DRV_OP_READ, ADXL355_REG_DEVID_AD, 4);
}

/** @brief 取得已验证配置；初始化/配置事务未完成或实例未就绪时拒绝。 */
int DRV_Adxl355_GetConfig(const DrvAdxl355 *device, DrvAdxl355Config *config)
{
    if (!device || !config)
    {
        return DRV_API_ARGUMENT;
    }
    if (device->api.op || device->pending || device->api.done)
    {
        return DRV_API_BUSY;
    }
    if (!device->ready)
    {
        return DRV_API_NOT_READY;
    }
    *config = device->config;
    return DRV_API_OK;
}

/* ==================== 请求结果校验与状态推进 ==================== */
/** @brief 冻结完成结果；初始化返回2，普通API返回3；严重错误停止自动采样。 */
static int Adxl355_CompleteRequest(DrvAdxl355 *device, uint32_t now, int code, uint16_t size)
{
    if (device->api.op == DRV_OP_INIT)
    {
        device->api.op = DRV_OP_NONE;
        if (code)
        {
            return Adxl355_FailInitialization(
                device, now,
                (code == DRV_API_IO || code == DRV_API_TIMEOUT) ? DRV_ACCEL_IO : DRV_ACCEL_CONFIG);
        }
        device->ready = true;
        device->fault = 0;
        device->phase = ADXL355_STATE_MEASURE;
        device->lastSample = now;
        return 2;
    }
    if (code == DRV_API_IO || code == DRV_API_TIMEOUT || code == DRV_API_VERIFY ||
        code == DRV_API_RESET_SHADOW || code == DRV_API_NVM)
    {
        BSP_spiCancel();
        device->pending = device->ready = false;
        device->phase = ADXL355_STATE_FAILED;
        device->recoveryRequired = true;
    }
    device->api.result.code = code;
    device->api.result.operation = device->api.op;
    device->api.result.ms = now;
    device->api.result.status = device->api.status;
    device->api.result.fifoEntries = device->api.entries;
    device->api.result.size = size;
    if (size && device->api.phase != ADXL355_PHASE_FIFO_ACK)
    {
        memcpy(device->api.result.data, device->rx + 1, size);
    }
    device->api.done = true;
    if (device->api.op == DRV_OP_CONFIG || device->api.op == DRV_OP_RESET)
    {
        device->lastSample = now;
    }
    return 3;
}

/** @brief 整理读取结果；温度还需复核高字节，不能立即提交。 */
static int Adxl355_CompleteRead(DrvAdxl355 *device, uint32_t now)
{
    /* 温度读数不按整值锁存，读两字节后复核高字节，发现跨更新则有限重试。 */
    if (device->api.op == DRV_OP_TEMPERATURE)
    {
        device->api.temp = (uint16_t)(((device->rx[1] & 15U) << 8) | device->rx[2]);
        device->api.phase = ADXL355_PHASE_TEMP_HIGH;
        return 0;
    }
    if (device->api.op == DRV_OP_SAMPLE)
    {
        device->sample.x = DRV_Adxl355_Decode(device->rx + 1);
        device->sample.y = DRV_Adxl355_Decode(device->rx + 4);
        device->sample.z = DRV_Adxl355_Decode(device->rx + 7);
        device->sample.ms = now;
        device->lastSample = now;
    }
    if (device->api.op == DRV_OP_STATUS ||
        (device->api.op == DRV_OP_READ && device->api.address == ADXL355_REG_STATUS))
    {
        device->api.status = device->rx[1];
    }
    return Adxl355_CompleteRequest(device, now, DRV_API_OK, device->api.count);
}

/** @brief 只处理一笔DMA完成结果、校验并切换阶段；不在本函数发起硬件事务。 */
static int Adxl355_AdvanceRequestPhase(DrvAdxl355 *device, uint32_t now)
{
    uint8_t packed[ADXL355_CONFIG_BYTES];
    switch (device->api.phase)
    {
    case ADXL355_PHASE_READ:
        return Adxl355_CompleteRead(device, now);
    case ADXL355_PHASE_TEMP_HIGH:
        if ((device->rx[1] & 15U) != (device->api.temp >> 8))
        {
            if (++device->api.attempt >= APP_CFG_ACCEL_TEMP_RETRIES)
            {
                return Adxl355_CompleteRequest(device, now, DRV_API_INCOHERENT, 0);
            }
            device->api.phase = ADXL355_PHASE_READ;
            break;
        }
        device->rx[1] = (uint8_t)(device->api.temp >> 8);
        device->rx[2] = (uint8_t)device->api.temp;
        return Adxl355_CompleteRequest(device, now, DRV_API_OK, 2);
    case ADXL355_PHASE_WRITE:
        device->api.phase = ADXL355_PHASE_VERIFY;
        break;
    case ADXL355_PHASE_VERIFY:
        if (device->rx[1] != device->api.value)
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_VERIFY, 0);
        }
        if (device->api.op == DRV_OP_HPF)
        {
            device->config.hpf = device->api.value >> 4;
        }
        else
        {
            device->config.selfTest = device->api.value;
        }
        return Adxl355_CompleteRequest(device, now, DRV_API_OK, 0);
    case ADXL355_PHASE_FIFO_STATUS:
    {
        device->api.status = device->rx[1];
        device->api.entries = device->rx[2] & 0x7FU;
        /* 对应读取前FIFO数量的主机时刻，用于首批名义采样时间轴重建。 */
        device->api.result.fifoReadUs = BSP_uptimeUs();
        if (device->api.status & ADXL355_STATUS_NVM_BUSY)
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_NVM, 0);
        }
        if (device->api.entries > 96)
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_VERIFY, 0);
        }
        uint16_t available = (uint16_t)(device->api.entries / 3U) * 9U;
        if (device->api.count > available)
        {
            device->api.count = available;
        }
        if (!device->api.count)
        {
            return Adxl355_CompleteRequest(
                device, now, (device->api.status & 4U) ? DRV_API_FIFO_OVERRUN : DRV_API_OK, 0);
        }
        device->api.phase = ADXL355_PHASE_FIFO_DATA;
        break;
    }
    case ADXL355_PHASE_FIFO_DATA:
    {
        /* 后续ACK会覆盖rx，先复制FIFO数据；再读STATUS/数量清水位并检查新溢出。 */
        int code =
            (device->api.status & ADXL355_STATUS_FIFO_OVR) ? DRV_API_FIFO_OVERRUN : DRV_API_OK;
        for (unsigned i = 0; i < device->api.count; i += 3)
        {
            uint8_t flags = device->rx[i + 3] & 3U;
            if ((flags & 2U) || ((flags & 1U) != ((i % 9U == 0) ? 1U : 0U)))
            {
                code = DRV_API_FIFO_ALIGN;
            }
        }
        device->api.result.code = code;
        memcpy(device->api.result.data, device->rx + 1, device->api.count);
        device->api.phase = ADXL355_PHASE_FIFO_ACK;
        break;
    }
    case ADXL355_PHASE_FIFO_ACK:
        device->api.status |= device->rx[1];
        device->api.result.fifoRemaining = device->rx[2] & 0x7FU;
        if (device->api.result.fifoRemaining > 96)
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_VERIFY, 0);
        }
        if (device->api.status & ADXL355_STATUS_NVM_BUSY)
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_NVM, 0);
        }
        if (!device->api.result.code && (device->api.status & 4U))
        {
            device->api.result.code = DRV_API_FIFO_OVERRUN;
        }
        return Adxl355_CompleteRequest(device, now, device->api.result.code, device->api.count);
    case ADXL355_PHASE_CFG_STANDBY:
        device->api.since = now;
        device->api.phase = ADXL355_PHASE_CFG_WAIT;
        break;
    case ADXL355_PHASE_CFG_WRITE:
        device->api.phase = ADXL355_PHASE_CFG_VERIFY;
        break;
    case ADXL355_PHASE_CFG_VERIFY:
        /* 整段读回期间保持待机，确认一致后才恢复目标电源状态。 */
        Adxl355_PackConfig(&device->target, packed);
        packed[15] = ADXL355_POWER_STANDBY;
        if (memcmp(packed, device->rx + 1, sizeof(packed)))
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_VERIFY, 0);
        }
        device->api.phase = ADXL355_PHASE_CFG_POWER;
        break;
    case ADXL355_PHASE_CFG_POWER:
        device->api.phase = ADXL355_PHASE_CFG_POWER_VERIFY;
        break;
    case ADXL355_PHASE_CFG_POWER_VERIFY:
        Adxl355_PackConfig(&device->target, packed);
        if (device->rx[1] != packed[15])
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_VERIFY, 0);
        }
        device->config = device->target;
        device->ready = true;
        device->fault = 0;
        device->phase = ADXL355_STATE_MEASURE;
        return Adxl355_CompleteRequest(device, now, DRV_API_OK, 0);
    case ADXL355_PHASE_RESET_WRITE:
        device->api.since = now;
        device->api.phase = ADXL355_PHASE_RESET_WAIT;
        break;
    case ADXL355_PHASE_RESET_NVM:
        if (device->rx[1] & ADXL355_STATUS_NVM_BUSY)
        {
            if (now - device->api.since >= APP_CFG_ACCEL_INIT_TIMEOUT_MS)
            {
                return Adxl355_CompleteRequest(device, now, DRV_API_NVM, 0);
            }
        }
        else
        {
            device->api.phase = ADXL355_PHASE_RESET_ID;
        }
        break;
    case ADXL355_PHASE_RESET_ID:
        if (device->rx[1] != 0xAD || device->rx[2] != 0x1D || device->rx[3] != 0xED)
        {
            return Adxl355_CompleteRequest(device, now, DRV_API_VERIFY, 0);
        }
        memcpy(device->ids, device->rx + 1, 4);
        device->api.phase =
            (device->ids[3] <= 1) ? ADXL355_PHASE_RESET_SHADOW : ADXL355_PHASE_CFG_STANDBY;
        break;
    case ADXL355_PHASE_RESET_SHADOW:
        /* 早期修订需比对上电基线，重试次数有界；失败后不能自动继续采样。 */
        if (memcmp(device->shadow, device->rx + 1, 5))
        {
            if (device->api.attempt >= APP_CFG_ACCEL_RESET_RETRIES)
            {
                return Adxl355_CompleteRequest(device, now, DRV_API_RESET_SHADOW, 0);
            }
            device->api.phase = ADXL355_PHASE_RESET_WRITE;
        }
        else
        {
            device->api.phase = ADXL355_PHASE_CFG_STANDBY;
        }
        break;
    default:
        return Adxl355_CompleteRequest(device, now, DRV_API_IO, 0);
    }
    return 0;
}

/** @brief 每次至多收取一笔结果并发起一笔DMA，等待阶段直接返回，保证QV及时调度。 */
static int Adxl355_ProcessRequest(DrvAdxl355 *device, uint32_t now)
{
    if (device->pending)
    {
        int result = Adxl355_PollTransfer(device, now);
        if (result < 0)
        {
            return Adxl355_CompleteRequest(
                device, now, result == DRV_API_TIMEOUT ? DRV_API_TIMEOUT : DRV_API_IO, 0);
        }
        if (!result)
        {
            return 0;
        }
        int done = Adxl355_AdvanceRequestPhase(device, now);
        if (done)
        {
            return done;
        }
    }
    /* 待机/复位等待由时间戳推进，未到期直接返回，让出QV执行权。 */
    if (device->api.phase == ADXL355_PHASE_CFG_WAIT ||
        device->api.phase == ADXL355_PHASE_RESET_WAIT)
    {
        uint32_t wait = device->api.phase == ADXL355_PHASE_CFG_WAIT ? APP_CFG_ACCEL_STANDBY_MS
                                                                    : APP_CFG_ACCEL_POWERUP_MS;
        if (now - device->api.since < wait)
        {
            return 0;
        }
        device->api.phase = device->api.phase == ADXL355_PHASE_CFG_WAIT ? ADXL355_PHASE_CFG_WRITE
                                                                        : ADXL355_PHASE_RESET_NVM;
    }
    uint8_t address = 0;
    uint8_t value = 0;
    uint8_t packed[ADXL355_CONFIG_BYTES];
    uint16_t count = 1;
    bool read = true;
    const uint8_t *data = &value;
    switch (device->api.phase)
    {
    case ADXL355_PHASE_READ:
        address = device->api.address;
        count = device->api.count;
        break;
    case ADXL355_PHASE_TEMP_HIGH:
        address = ADXL355_REG_TEMP2;
        break;
    case ADXL355_PHASE_WRITE:
        address = device->api.address;
        value = device->api.value;
        read = false;
        break;
    case ADXL355_PHASE_VERIFY:
        address = device->api.address;
        break;
    case ADXL355_PHASE_FIFO_STATUS:
    case ADXL355_PHASE_FIFO_ACK:
        address = ADXL355_REG_STATUS;
        count = 2;
        break;
    case ADXL355_PHASE_FIFO_DATA:
        address = ADXL355_REG_FIFO_DATA;
        count = device->api.count;
        break;
    case ADXL355_PHASE_CFG_STANDBY:
        address = ADXL355_REG_POWER_CTL;
        value = 1;
        read = false;
        break;
    case ADXL355_PHASE_CFG_WRITE:
        /* 写0x1E..0x2E时强制POWER_CTL为待机，避免一半配置就开始测量。 */
        address = ADXL355_REG_OFFSET_X_H;
        count = sizeof(packed);
        read = false;
        Adxl355_PackConfig(&device->target, packed);
        packed[15] = 1;
        data = packed;
        break;
    case ADXL355_PHASE_CFG_VERIFY:
        /* 整段读回期间保持待机，确认一致后才恢复目标电源状态。 */
        address = ADXL355_REG_OFFSET_X_H;
        count = sizeof(packed);
        break;
    case ADXL355_PHASE_CFG_POWER:
        address = ADXL355_REG_POWER_CTL;
        Adxl355_PackConfig(&device->target, packed);
        value = packed[15];
        read = false;
        break;
    case ADXL355_PHASE_CFG_POWER_VERIFY:
        address = ADXL355_REG_POWER_CTL;
        break;
    case ADXL355_PHASE_RESET_WRITE:
        address = ADXL355_REG_RESET;
        value = ADXL355_RESET_KEY;
        read = false;
        ++device->api.attempt;
        break;
    case ADXL355_PHASE_RESET_NVM:
        address = ADXL355_REG_STATUS;
        break;
    case ADXL355_PHASE_RESET_ID:
        address = ADXL355_REG_DEVID_AD;
        count = 4;
        break;
    case ADXL355_PHASE_RESET_SHADOW:
        /* 早期修订需比对上电基线，重试次数有界；失败后不能自动继续采样。 */
        address = ADXL355_REG_SHADOW_FIRST;
        count = 5;
        break;
    default:
        return Adxl355_CompleteRequest(device, now, DRV_API_IO, 0);
    }
    return Adxl355_StartTransfer(device, now, address, count, read, data)
               ? 0
               : Adxl355_CompleteRequest(device, now, DRV_API_IO, 0);
}
