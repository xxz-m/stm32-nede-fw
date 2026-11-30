/** @file svc_device_protocol.c
 * @brief Service 层的 SCL3300 倾角仪 RS485 协议编解码、CRC 与采集准入计算。
 */
#include "svc_device_protocol.h"
#include <string.h>

/** @brief 小端取 16 位。 */
static uint16_t readU16(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

/** @brief 小端取 32 位。 */
static uint32_t readU32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

/** @brief 小端写 16 位。 */
static void writeU16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

/** @brief CRC16/MODBUS，以半字节推进，缩短高速组帧占用 AO 的时间。 */
uint16_t SVC_Device_Crc16(const uint8_t *data, uint16_t size)
{
    /* 反射多项式 0xA001，对低 4 位连续推进 4 次的余数。 */
    static const uint16_t remainder[16] = {
        0x0000U, 0xCC01U, 0xD801U, 0x1400U, 0xF001U, 0x3C00U, 0x2800U, 0xE401U,
        0xA001U, 0x6C00U, 0x7800U, 0xB401U, 0x5000U, 0x9C01U, 0x8801U, 0x4400U
    };
    uint16_t crc = 0xFFFFU;
    for (uint16_t i = 0; i < size; ++i)
    {
        crc ^= data[i];
        crc = (uint16_t)((crc >> 4) ^ remainder[crc & 0x0FU]);
        crc = (uint16_t)((crc >> 4) ^ remainder[crc & 0x0FU]);
    }
    return crc;
}

/** @brief 按掩码计算单组长度，位 0～3 依次对应三轴倾角、三轴加速度、温度、微秒时间戳。 */
uint8_t SVC_Device_MaskBytes(uint8_t mask)
{
    uint8_t bytes = 0U;
    if ((mask & 0x01U) != 0U)
    {
        bytes += 6U;
    }
    if ((mask & 0x02U) != 0U)
    {
        bytes += 6U;
    }
    if ((mask & 0x04U) != 0U)
    {
        bytes += 2U;
    }
    if ((mask & 0x08U) != 0U)
    {
        bytes += 4U;
    }
    return bytes;
}

/** @brief 计算 03 11 帧的长度，包含 5 字节帧头、各组数据及 2 字节 CRC。 */
uint16_t SVC_Device_FrameBytes(uint8_t mask, uint8_t count)
{
    uint8_t bytes = SVC_Device_MaskBytes(mask);
    if ((bytes == 0U) || (count == 0U) || (count > 13U))
    {
        return 0U;
    }
    return (uint16_t)(7U + (uint16_t)count * bytes);
}

/** @brief 将配置帧的波特率档位换算为 bps，未知档位返回 0。 */
uint32_t SVC_Device_Baud(uint8_t code)
{
    static const uint32_t kBauch[] = {9600U, 115200U, 256000U, 460800U};
    return (code < 4U) ? kBauch[code] : 0U;
}

/** @brief 返回 SCL3300 当前测量模式的硬件低通截止频率，单位为 Hz。 */
uint8_t SVC_Device_HwCutoff(uint8_t modeCode)
{
    switch (modeCode)
    {
    case 0x00U:
        return 40U;
    case 0x02U:
        return 70U;
    case 0x04U:
    case 0x08U:
        return 10U;
    default:
        return 0U;
    }
}

/** @brief 将低通档位换算为整机目标截止频率，档位 00 表示关闭软件低通。 */
uint8_t SVC_Device_LpCutoff(uint8_t lpCode)
{
    static const uint8_t kCut[] = {0U, 5U, 10U, 15U, 20U, 30U, 40U};
    return (lpCode < 7U) ? kCut[lpCode] : 0U;
}

/** @brief 校验测量模式与整机低通档位的组合，目标截止频率受硬件低通限制。 */
bool SVC_Device_LpValid(uint8_t lpCode, uint8_t modeCode)
{
    uint8_t hw = SVC_Device_HwCutoff(modeCode);
    if ((hw == 0U) || (lpCode > 6U))
    {
        return false;
    }
    if ((modeCode == 0x04U || modeCode == 0x08U) && (lpCode > 2U))
    {
        return false;
    }
    return (lpCode == 0U) || (SVC_Device_LpCutoff(lpCode) <= hw);
}

/**
 * @brief 校验并识别单条 RS485 请求，按命令写入对应的输出参数。
 * @param data 完整请求，包含末尾两字节 CRC16/MODBUS。
 * @param size 请求总字节数，协议使用 5、7 或 19 字节。
 * @param address 本机当前生效的地址，用于识别发给本机的请求。
 * @param request 开始采集时填入采集参数，参数准入由 SVC_Device_Check 处理。
 * @param reg 写寄存器时填入寄存器地址。
 * @param value 写寄存器时填入寄存器值。
 * @param newAddress 改地址时填入新地址。
 * @return 匹配的命令类型，本机采集请求长度错误时返回 SVC_CMD_BAD_START。
 */
SvcDeviceCommand SVC_Device_Parse(const uint8_t *data, uint16_t size, uint8_t address,
                                  SvcDeviceRequest *request, uint16_t *reg, uint16_t *value,
                                  uint8_t *newAddress)
{
    /* 最短请求是 5 字节的停止帧，先检查长度再访问报文。 */
    if (data == (const uint8_t *)0 || size < 5U)
    {
        return SVC_CMD_INVALID;
    }
    /* CRC 覆盖末尾校验字段之前的全部字节，线上低字节在前。 */
    if (SVC_Device_Crc16(data, (uint16_t)(size - 2U)) != readU16(data + size - 2U))
    {
        return SVC_CMD_INVALID;
    }
    if (size == 7U)
    {
        /* 7 字节优先按配置帧解释，03 10 在该长度下还可表示寄存器 0x1003。 */
        /* 地址操作共用偏移 1～3 的 02 00 00，偏移 4 携带地址。 */
        if ((data[1] == SVC_DEVICE_CMD_CONFIG) && (data[2] == 0U) && (data[3] == 0U))
        {
            if ((data[0] == SVC_DEVICE_CMD_CONFIG) && (data[4] == 0U))
            {
                return SVC_CMD_DISCOVER;
            }
            /* 当前判定顺序优先识别信息查询，地址相等时走此分支。 */
            if (data[4] == address)
            {
                return SVC_CMD_INFO;
            }
            if ((data[0] == SVC_DEVICE_CMD_WRITE) && (data[4] != 0U))
            {
                *newAddress = data[4];
                return SVC_CMD_SET_ADDRESS;
            }
            return SVC_CMD_INVALID;
        }
        /* 写寄存器使用偏移 0 寻址，后接两个小端 16 位字段。 */
        if (data[0] == address)
        {
            *reg = readU16(data + 1);
            *value = readU16(data + 3);
            return SVC_CMD_WRITE;
        }
        return SVC_CMD_INVALID;
    }
    if ((data[0] == address) && (data[1] == SVC_DEVICE_CMD_READ) &&
        (data[2] == SVC_DEVICE_SUB_START))
    {
        if (size != 19U)
        {
            return SVC_CMD_BAD_START;
        }
        if (request == (SvcDeviceRequest *)0)
        {
            return SVC_CMD_INVALID;
        }
        /* 03 10 开始采集，偏移 3～11 是模式、频率、总组数、每帧组数和数据掩码。 */
        request->mode = data[3];
        request->hz = readU16(data + 4);
        request->total = readU32(data + 6);
        request->groups = data[10];
        request->mask = data[11];
        /* 偏移 12～16 是监听触发参数，问询与持续模式要求这些字段为零。 */
        request->trigger = data[12];
        request->axes = data[13];
        request->threshold = readU16(data + 14);
        request->hits = data[16];
        return SVC_CMD_START;
    }
    /* 03 14 停止请求由设备地址、两字节命令和两字节 CRC 组成。 */
    if ((size == 5U) && (data[0] == address) && (data[1] == SVC_DEVICE_CMD_READ) &&
        (data[2] == SVC_DEVICE_SUB_STOP))
    {
        return SVC_CMD_STOP;
    }
    return SVC_CMD_INVALID;
}

/** @brief 追加 CRC 并返回总长。 */
static uint16_t appendCrc(uint8_t *out, uint16_t payload)
{
    uint16_t crc = SVC_Device_Crc16(out, payload);
    writeU16(out + payload, crc);
    return (uint16_t)(payload + 2U);
}

/** @brief 打包 43 信息帧，报告当前地址、波特率、测量模式和低通档位。 */
uint16_t SVC_Device_BuildInfo(uint8_t *out, const SvcDeviceConfig *config)
{
    out[0] = config->address;
    out[1] = 0x43U;
    out[2] = config->baudCode;
    out[3] = config->modeCode;
    out[4] = config->lpCode;
    return appendCrc(out, 5U);
}

/** @brief 打包发现回复，将设备当前地址写入偏移 4。 */
uint16_t SVC_Device_BuildDiscovery(uint8_t *out, uint8_t address)
{
    out[0] = SVC_DEVICE_CMD_CONFIG;
    out[1] = SVC_DEVICE_CMD_CONFIG;
    out[2] = 0U;
    out[3] = 0U;
    out[4] = address;
    return appendCrc(out, 5U);
}

/** @brief 打包 03 12 错误帧，带宽超限时在附加字段返回允许的采集率。 */
uint16_t SVC_Device_BuildError(uint8_t *out, uint8_t address, uint8_t code, uint16_t limit)
{
    out[0] = address;
    out[1] = SVC_DEVICE_CMD_READ;
    out[2] = SVC_DEVICE_SUB_ERROR;
    out[3] = code;
    writeU16(out + 4, limit);
    return appendCrc(out, 6U);
}

/** @brief 打包 03 13 状态帧，状态码由会话层指定。 */
uint16_t SVC_Device_BuildStatus(uint8_t *out, uint8_t address, uint8_t status)
{
    out[0] = address;
    out[1] = SVC_DEVICE_CMD_READ;
    out[2] = SVC_DEVICE_SUB_STATUS;
    out[3] = status;
    return appendCrc(out, 4U);
}

/** @brief 按协议字段顺序和小端字节序写入一组数据，返回实际写入的字节数。 */
static uint16_t writeSample(uint8_t *out, uint8_t mask, const SvcDeviceSample *sample)
{
    uint16_t size = 0U;
    if ((mask & 0x01U) != 0U)
    {
        for (uint8_t axis = 0; axis < 3U; ++axis)
        {
            writeU16(out + size, (uint16_t)sample->angle[axis]);
            size += 2U;
        }
    }
    if ((mask & 0x02U) != 0U)
    {
        for (uint8_t axis = 0; axis < 3U; ++axis)
        {
            writeU16(out + size, (uint16_t)sample->acc[axis]);
            size += 2U;
        }
    }
    if ((mask & 0x04U) != 0U)
    {
        writeU16(out + size, (uint16_t)sample->temp);
        size += 2U;
    }
    if ((mask & 0x08U) != 0U)
    {
        out[size++] = (uint8_t)sample->us;
        out[size++] = (uint8_t)(sample->us >> 8);
        out[size++] = (uint8_t)(sample->us >> 16);
        out[size++] = (uint8_t)(sample->us >> 24);
    }
    return size;
}

/** @brief 打包 03 11 数据帧，帧头和 CRC 均按本帧编码的组数处理，包含调用方提供的补零组。 */
uint16_t SVC_Device_BuildData(uint8_t *out, const SvcDeviceConfig *config,
                              const SvcDeviceRequest *request, const SvcDeviceSample *samples,
                              uint8_t count)
{
    uint16_t bytes = SVC_Device_FrameBytes(request->mask, count);
    if (bytes == 0U)
    {
        return 0U;
    }
    uint8_t perSample = SVC_Device_MaskBytes(request->mask);
    out[0] = config->address;
    out[1] = SVC_DEVICE_CMD_READ;
    out[2] = SVC_DEVICE_SUB_DATA;
    out[3] = request->mask;
    out[4] = count;
    uint16_t offset = 5U;
    for (uint8_t i = 0; i < count; ++i)
    {
        (void)writeSample(out + offset, request->mask, &samples[i]);
        offset += perSample;
    }
    return appendCrc(out, offset);
}

/**
 * @brief 按串口带宽估算每秒最多发送的采样组数，结果向下取整且最多为 2000 Hz。
 * @details 8N1 每个字节占 10 位。每帧有 7 字节固定开销（5 字节帧头和 2 字节 CRC），
 *          加上 groups × perSample 字节样本数据。使用 85% 的线速预算，留出发送余量。
 */
static uint16_t wireLimit(uint32_t baud, uint8_t groups, uint8_t perSample)
{
    uint32_t numerator = 85U * baud * groups;
    uint32_t denominator = 100U * 10U * (7U + (uint32_t)groups * perSample);
    uint32_t limit = numerator / denominator;
    return (limit > 2000U) ? 2000U : (uint16_t)limit;
}

/**
 * @brief 检查已解析的采集请求能否按当前设备配置运行。
 * @param request 从 03 10 帧解出的采集参数。
 * @param baudCode 当前生效的波特率档位。
 * @param lpCode 当前生效的整机低通档位，00 表示关闭软件低通。
 * @param limit 带宽不足时填入当前波特率、掩码和组数下的速率上限，其他结果填 0。
 * @retval 0 参数通过，可启动采集。
 * @retval 1 当前串口带宽不足。
 * @retval 2 采集参数不符合协议。
 * @retval 3 采集率超过本版固件允许的上限。
 * @retval 4 采集率过低，无法使用当前软件低通设定。
 */
uint8_t SVC_Device_Check(const SvcDeviceRequest *request, uint8_t baudCode, uint8_t lpCode,
                         uint16_t *limit)
{
    uint8_t perSample = SVC_Device_MaskBytes(request->mask);
    uint32_t baud = SVC_Device_Baud(baudCode);
    *limit = 0U;
    /* 协议频率范围为 1～2000 Hz，每帧 1～13 组。掩码位 4～7 保留，位 0～1 至少选一位，
     * 使每组至少有倾角或加速度，温度和时间戳可按需附带。 */
    if ((baud == 0U) || (request->hz == 0U) || (request->hz > 2000U) ||
        (request->groups == 0U) || (request->groups > 13U) || (perSample == 0U) ||
        ((request->mask & 0xF0U) != 0U) || ((request->mask & 0x03U) == 0U))
    {
        return 2U;
    }
    /* 00 问询、01 持续、02 监听。具体模式能否启用由会话层判断。 */
    if (request->mode > 2U)
    {
        return 2U;
    }
    if (request->mode == 2U)
    {
        /* 监听按 01 倾角或 02 加速度触发。轴掩码低 3 位至少选一轴，阈值须大于 0。 */
        if ((request->trigger < 1U) || (request->trigger > 2U) || (request->axes == 0U) ||
            (request->axes > 7U) || (request->threshold == 0U))
        {
            return 2U;
        }
    }
    /* 问询和持续模式的四个触发字段均填 0。 */
    else if ((request->trigger != 0U) || (request->axes != 0U) || (request->threshold != 0U) ||
             (request->hits != 0U))
    {
        return 2U;
    }
    /* 持续采集用总组数 0 表示持续到停止命令。 */
    if ((request->mode == 1U) && (request->total != 0U))
    {
        return 2U;
    }
    /* 问询需要指定大于 0 的总组数，供会话层在采满后自动结束。 */
    if ((request->mode == 0U) && (request->total == 0U))
    {
        return 2U;
    }
    /* 主机可依据回复的上限降低采样率，或调整组数、掩码和波特率后重新请求。 */
    uint16_t speedLimit = wireLimit(baud, request->groups, perSample);
    if (request->hz > speedLimit)
    {
        *limit = speedLimit;
        return 1U;
    }
    /* 启用软件低通时，目标截止频率必须严格低于奈奎斯特频率（采样率的一半）。 */
    uint8_t cutoff = SVC_Device_LpCutoff(lpCode);
    if ((cutoff != 0U) && ((uint32_t)cutoff * 2U >= request->hz))
    {
        return 4U;
    }
    /* 固件可将上限设得低于协议的 2000 Hz，供不同性能的构建使用。 */
    if (request->hz > APP_CFG_SCL3300_MAX_HZ)
    {
        return 3U;
    }
    return 0U;
}
