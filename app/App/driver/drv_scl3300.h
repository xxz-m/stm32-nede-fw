/** @file drv_scl3300.h
 * @brief SCL3300-D01 唯一公开入口：命令帧、寄存器、测量模式、采样/状态/复位与标度换算。
 * @details 层次定位：Driver 器件驱动层，只经 BSP 访问 SPI；不包含 HAL/QP/RTOS，
 *          不打印、不分配内存。SPI 为 32 位帧（MSB 先发），一帧承载一条命令，而 MISO
 *          返回的是**上一条命令**的应答（错帧协议），因此每次读取都要两帧才能拿到数据。
 *          器件：Murata SCL3300-D01，3.0~3.6 V，SPI Mode 0，ODR 固定 2000 Hz。
 *          寄存器/时序细节见 `2.模块数据手册及资料/SCL3300-D01_数据手册_中英对照_Rev2.pdf`。
 */
#ifndef DRV_SCL3300_H
#define DRV_SCL3300_H

#include <stdbool.h>
#include <stdint.h>

#include "app_config.h"

/* ==================== 命令帧与寄存器 ==================== */
/*! 32 位帧布局：bit31..26 操作码（写位 + 地址），bit25..8 数据，bit7..0 CRC8。
 *  写命令 = 0x20 | 地址；读命令 = 地址。地址在首字节的 bit7..2。 */
enum
{
    SCL3300_REG_ACC_X = 0x01, /**< X 轴加速度，16 位有符号，LSB 随模式变化。 */
    SCL3300_REG_ACC_Y = 0x02, /**< Y 轴加速度。 */
    SCL3300_REG_ACC_Z = 0x03, /**< Z 轴加速度，含重力分量。 */
    SCL3300_REG_TEMP = 0x05, /**< 片内温度，16 位有符号，T = raw / 18.9 − 273。 */
    SCL3300_REG_STATUS = 0x06, /**< 状态摘要；**读一次即清**，有标志时 RS 位为 11。 */
    SCL3300_REG_ANG_X = 0x09, /**< X 轴倾角，16 位有符号，±16384 对应 ±90°。 */
    SCL3300_REG_ANG_Y = 0x0A, /**< Y 轴倾角，标度同 X。 */
    SCL3300_REG_ANG_Z = 0x0B, /**< Z 轴倾角，标度同 X。 */
    SCL3300_REG_ANG_CTRL = 0x0C, /**< 角度输出使能；不写则角度寄存器读不到有效值。 */
    SCL3300_REG_CMD = 0x0D, /**< 命令寄存器：模式切换、软件复位。 */
    SCL3300_REG_WHOAMI = 0x10 /**< 器件身份，固定返回 0x00C1。 */
};

/** 写命令标志位（操作码 bit5）。 */
#define SCL3300_OP_WRITE 0x20U

/*! 写 `SCL3300_REG_CMD` 时数据字段 bit15..8 的动作码（手册表 15/18）。 */
#define SCL3300_ACTION_MODE1 0x00U /**< 模式 1：±1.2 g / ±90°，40 Hz 硬件低通，6000 LSB/g。 */
#define SCL3300_ACTION_MODE2 0x01U /**< 模式 2：±2.4 g / ±90°，70 Hz 硬件低通，3000 LSB/g。 */
#define SCL3300_ACTION_MODE3 0x02U /**< 模式 3：±10°，10 Hz 硬件低通，12000 LSB/g。 */
#define SCL3300_ACTION_MODE4 0x03U /**< 模式 4：±10°，10 Hz 硬件低通，12000 LSB/g。 */
#define SCL3300_ACTION_ANGLE_EN 0x1FU /**< 写 `ANG_CTRL`：使能角度输出。 */
#define SCL3300_ACTION_SW_RESET 0x20U /**< 写 `CMD`：软件复位，之后至少等 3 ms。 */

/** 应答帧首字节 bit1..0 的 RS 位。 */
#define SCL3300_RS_OK 0x01U /**< 状态摘要干净。 */
#define SCL3300_RS_ERROR 0x03U /**< 状态摘要中至少有一位被置起。 */

/** STATUS 位（手册表 27）；只有下面 FAULT 掩码里的位需要重新初始化器件。 */
#define SCL3300_STATUS_PIN_CONTINUITY 0x0001U /**< 器件内部连接异常。 */
#define SCL3300_STATUS_MODE_CHANGE 0x0002U /**< 模式被改变；正常事件，读清即可。 */
#define SCL3300_STATUS_PWR 0x0004U /**< 未请求的掉电/上电事件；复位后置位属正常。 */
#define SCL3300_STATUS_MEM 0x0008U /**< 非易失存储器错误。 */
#define SCL3300_STATUS_CLK 0x0080U /**< 时钟错误。 */
#define SCL3300_STATUS_DIGI2 0x0100U /**< 数字块错误 2。 */
#define SCL3300_STATUS_DIGI1 0x0200U /**< 数字块错误 1。 */
#define SCL3300_STATUS_FAULT_MASK                                                               \
    (SCL3300_STATUS_PIN_CONTINUITY | SCL3300_STATUS_MEM | SCL3300_STATUS_CLK |                  \
     SCL3300_STATUS_DIGI1 | SCL3300_STATUS_DIGI2 | SCL3300_STATUS_PWR) /**< 需要复位的真故障位。 */

/** WHOAMI 期望值。 */
#define SCL3300_WHOAMI_VALUE 0x00C1U

/** 采样点数：角度 X/Y/Z、加速度 X/Y/Z、温度。 */
#define SCL3300_POINT_COUNT 7U

/* ==================== 类型 ==================== */
typedef enum
{
    SCL3300_MODE_1 = 1, /**< 模式 1，40 Hz 硬件低通。 */
    SCL3300_MODE_2 = 2, /**< 模式 2，70 Hz 硬件低通。 */
    SCL3300_MODE_3 = 3, /**< 模式 3，±10° 倾角量程。 */
    SCL3300_MODE_4 = 4 /**< 模式 4，±10° 倾角量程。 */
} DrvScl3300Mode;

typedef struct
{
    uint8_t mode; /**< 1..4，对应 DrvScl3300Mode；决定量程、带宽和加速度标度。 */
} DrvScl3300Config;

typedef struct
{
    int32_t angleCdeg[3]; /**< X/Y/Z 倾角，单位 0.01°，已由原始码换算。 */
    int32_t accMg[3]; /**< X/Y/Z 加速度，单位 mg（1 g = 1000 mg）。 */
    int32_t tempCc; /**< 片内温度，单位 0.01 °C；是芯片自身温度，不是环境温度。 */
    uint16_t status; /**< 本次采样时驱动保存的状态摘要快照。 */
    bool statusValid; /**< status 是否已经读清过一次；false 时 status 无意义。 */
    uint32_t us; /**< 本次采集序列的发起时刻（微秒）；不是器件硬件锁存时刻。 */
} DrvScl3300Sample;

typedef enum
{
    DRV_SCL_OK = 0, /**< 请求受理或最终成功。 */
    DRV_SCL_BUSY = -1, /**< 已有在途请求或未取走结果。 */
    DRV_SCL_ARGUMENT = -2, /**< 参数非法（模式越界、空指针）。 */
    DRV_SCL_NOT_READY = -3, /**< 器件未完成初始化/自检。 */
    DRV_SCL_IO = -4, /**< SPI 启动/传输错误或应答 CRC 不符。 */
    DRV_SCL_TIMEOUT = -5, /**< 单帧或整次请求超过配置时限。 */
    DRV_SCL_VERIFY = -6, /**< 应答地址、CRC 或身份与请求不符。 */
    DRV_SCL_DEVICE = -7, /**< WHOAMI 不是 0xC1。 */
    DRV_SCL_STATUS = -8 /**< 状态摘要里有需要复位的真故障位。 */
} DrvScl3300Code;

typedef enum
{
    DRV_SCL_OP_NONE = 0, /**< 没有在途请求。 */
    DRV_SCL_OP_SAMPLE, /**< 读取一组角度/加速度/温度。 */
    DRV_SCL_OP_STATUS, /**< 读取一次状态摘要。 */
    DRV_SCL_OP_CLEAR, /**< 反复读取直到状态摘要清零。 */
    DRV_SCL_OP_IDENTITY, /**< 读取 WHOAMI。 */
    DRV_SCL_OP_MODE, /**< 切换测量模式（会重新初始化）。 */
    DRV_SCL_OP_RESET /**< 软件复位并重新初始化。 */
} DrvScl3300Operation;

typedef struct
{
    int code; /**< DrvScl3300Code。 */
    uint32_t ms; /**< 结果产生的主机毫秒时刻。 */
    uint8_t operation; /**< DrvScl3300Operation，产生本结果的请求。 */
    uint8_t mode; /**< 结果产生时实际生效的模式。 */
    uint16_t status; /**< 状态摘要快照。 */
    uint16_t identity; /**< WHOAMI 返回值；未读过时为 0。 */
    bool statusValid; /**< status 是否有效。 */
    DrvScl3300Sample sample; /**< 仅 DRV_SCL_OP_SAMPLE 且 code 为 OK 时有效。 */
} DrvScl3300Result;

/**
 * @brief 驱动实例。由唯一拥有者 AO 静态分配，生命周期覆盖全部 SPI 事务。
 * @note sample/config 供拥有者读取；其余字段由驱动维护，调用方不得改写。
 *       实例内含 DMA 收发缓冲，事务完成前地址必须保持有效。
 */
typedef struct
{
    uint32_t since; /**< 当前阶段起点，毫秒。 */
    uint32_t transaction; /**< 在途帧起点，毫秒，用于单帧超时。 */
    uint32_t retry; /**< 恢复退避起点，毫秒。 */
    uint32_t lastBusUs; /**< 上一次片选释放的微秒时刻，用于帧间隔。 */
    uint8_t phase; /**< 私有状态机阶段。 */
    uint8_t mode; /**< 当前生效模式 1..4。 */
    uint8_t inflightPoint; /**< 已发出、数据将在下一帧返回的点号；0xFF 表示无。 */
    uint8_t expectPoint; /**< 本帧应答对应的点号；0xFF 表示残留应答，丢弃。 */
    uint8_t sampleSent; /**< 本次采样已发出的命令数，0..8。 */
    uint8_t clearReads; /**< 状态摘要已读次数，用于有界清状态。 */
    uint8_t recoverFrames; /**< 恢复流程已收帧数。 */
    uint8_t fault; /**< 最近一次失败码（DrvScl3300Code），仅供诊断。 */
    uint16_t status; /**< 最近一次状态摘要。 */
    uint16_t identity; /**< 最近一次 WHOAMI。 */
    bool statusValid; /**< status 是否有效。 */
    bool pending; /**< 有未收取的 BSP 事务。 */
    bool initDone; /**< 初始化刚完成，等待 Step 上报一次。 */
    bool initialized; /**< 已完成初始化且未进入恢复；采样期保持 true。 */
    uint8_t tx[4]; /**< DMA 发送缓冲（一帧）。 */
    uint8_t rx[4]; /**< DMA 接收缓冲（一帧）。 */
    DrvScl3300Sample sample; /**< 最近一次成功样本。 */
    DrvScl3300Config config; /**< 已通过自检的配置。 */
    DrvScl3300Config target; /**< 正在应用的配置，自检通过后才提交。 */
    struct
    {
        uint8_t op; /**< 在途请求种类，DrvScl3300Operation。 */
        bool done; /**< 结果待 TakeResult 取走。 */
        uint32_t since; /**< 请求起点，毫秒，用于整体超时。 */
        DrvScl3300Result result; /**< 待交付结果。 */
    } api;
} DrvScl3300;

/* ==================== 公开接口与异步调用约定 ==================== */
/**
 * @par 调用顺序
 * 1. BSP/SPI DMA 初始化后调用 Init 或 InitConfigured，实例必须长期有效。
 * 2. 唯一拥有者 AO 在 SPI 完成通知和 10 ms 后备事件里调用 Step(device, now_ms)。
 * 3. Step 返回 2 表示初始化完成，之后才允许提交采样/状态/复位请求。
 * 4. 请求返回 DRV_SCL_OK 只表示受理；继续 Step，返回 3 后调用 TakeResult 取最终 code。
 * 5. TakeResult 之前不得提交新请求，驱动也不会覆盖结果。
 * @note 所有接口都在同一个 AO 上下文调用，ISR 只负责通知；禁止在接口内循环等待。
 *       驱动每次只推进一帧，2 kHz 全字段采样的时序由 BSP 帧序列化能力决定，见 README。
 */
/** @brief 装载项目默认配置（APP_CFG_SCL3300_MODE），不访问硬件。 */
void DRV_Scl3300_DefaultConfig(DrvScl3300Config *config);
/** @brief 检查配置是否合法；只查参数，不访问硬件。 */
bool DRV_Scl3300_ConfigValid(const DrvScl3300Config *config);
/**
 * @brief 冷启动：复位软件上下文，建立初始化流程，不立即发起 SPI。
 * @param device 拥有者 AO 持有的实例。
 * @param nowMs 当前单调毫秒时间。
 */
void DRV_Scl3300_Init(DrvScl3300 *device, uint32_t nowMs);
/**
 * @brief 冷启动并使用指定配置。
 * @return true 已受理；false 参数非法（此时不会发起任何传输）。
 */
bool DRV_Scl3300_InitConfigured(DrvScl3300 *device, uint32_t nowMs, const DrvScl3300Config *config);
/** @brief 总线故障后保留配置重新初始化；清空状态与在途结果，不取消已完成的样本。 */
void DRV_Scl3300_Reinitialize(DrvScl3300 *device, uint32_t nowMs);
/**
 * @brief 推进初始化、恢复或在途请求，每次调用最多推进一帧。
 * @return 0 等待；2 初始化完成；3 请求结果就绪；-1 参数为空。
 */
int DRV_Scl3300_Step(DrvScl3300 *device, uint32_t nowMs);
/**
 * @brief 切换测量模式并重新完成自检；结果通过 Step/TakeResult 交付。
 * @param mode 1..4。
 */
int DRV_Scl3300_SetMode(DrvScl3300 *device, uint8_t mode);
/**
 * @brief 请求一组完整采样（角度/加速度/温度），结果在 TakeResult 的 sample 里。
 * @note 采用错帧流水线：7 条读命令 + 1 条收尾帧，共 8 帧；1.125 MHz、12 µs 帧间隔下
 *       约 300 µs/组（每点两帧的旧写法要 14 帧、约 530 µs）。采样时刻取发起时刻。
 */
int DRV_Scl3300_ReadSample(DrvScl3300 *device);
/** @brief 请求读取一次状态摘要；读取本身会清标志。 */
int DRV_Scl3300_ReadStatus(DrvScl3300 *device);
/** @brief 请求反复读取状态摘要直到清零；超过上限按 DRV_SCL_STATUS 失败。 */
int DRV_Scl3300_ClearStatus(DrvScl3300 *device);
/** @brief 请求读取 WHOAMI，结果在 identity 里。 */
int DRV_Scl3300_ReadIdentity(DrvScl3300 *device);
/** @brief 请求软件复位并重新初始化，配置保持不变。 */
int DRV_Scl3300_SoftReset(DrvScl3300 *device);
/**
 * @brief 取走一次结果；未取走前驱动不再受理新请求。
 * @return true 已复制并消费；false 无结果或参数为空。
 */
bool DRV_Scl3300_TakeResult(DrvScl3300 *device, DrvScl3300Result *result);
/** @brief 取已通过自检的配置；未就绪时返回 DRV_SCL_NOT_READY。 */
int DRV_Scl3300_GetConfig(const DrvScl3300 *device, DrvScl3300Config *config);
/** @brief 自检是否已完成（READY）。 */
bool DRV_Scl3300_Ready(const DrvScl3300 *device);
/** @brief 最近一次失败码，仅供诊断；成功不会自动清零。 */
int DRV_Scl3300_Fault(const DrvScl3300 *device);
/** @brief 取最近一次状态摘要；valid 输出该值是否可用。 */
uint16_t DRV_Scl3300_LastStatus(const DrvScl3300 *device, bool *valid);

/* ---- 标度换算：输入均为器件原始码，纯函数，不访问硬件 ---- */
/** @brief 倾角原始码 → 0.01°，16 位补码，±16384 对应 ±90°。 */
int32_t DRV_Scl3300_AngleCdeg(uint16_t raw);
/** @brief 加速度原始码 → mg，按模式选 6000/3000/12000 LSB/g。 */
int32_t DRV_Scl3300_AccMg(int16_t raw, uint8_t mode);
/** @brief 温度原始码 → 0.01 °C，T = raw / 18.9 − 273。 */
int32_t DRV_Scl3300_TempCc(uint16_t raw);
/** @brief 提取需要复位的真故障位；SAT/TEMP_SAT 等量程位不在其中。 */
uint16_t DRV_Scl3300_FaultBits(uint16_t status);

#endif /* DRV_SCL3300_H */
