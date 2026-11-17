/** @file drv_adxl355.h
 * @brief ADXL355唯一公开入口：寄存器、配置、XYZ/温度、FIFO、中断映射和自检。
 * @details 完整寄存器复位值/权限表见app/README.md；SPI硬件DMA封装在BSP。
 */
#ifndef DRV_ADXL355_H
#define DRV_ADXL355_H
#include <stdint.h>
#include <stdbool.h>
#include "app_config.h"
enum
{
    ADXL355_REG_DEVID_AD = 0x00, /**< ADI厂商ID，期望0xAD，只读。 */
    ADXL355_REG_DEVID_MST = 0x01, /**< MEMS ID，期望0x1D，只读。 */
    ADXL355_REG_PARTID = 0x02, /**< 器件ID，期望0xED，只读。 */
    ADXL355_REG_REVID = 0x03, /**< 硅片修订号，只读。 */
    ADXL355_REG_STATUS = 0x04, /**< 数据就绪/FIFO/活动/NVM状态，读取存在清标志副作用。 */
    ADXL355_REG_FIFO_ENTRIES = 0x05, /**< FIFO现有单轴字数，最大96。 */
    ADXL355_REG_TEMP2 = 0x06, /**< 12位温度码高4位，低8位在TEMP1。 */
    ADXL355_REG_TEMP1 = 0x07, /**< 温度原始12位码的低8位。 */
    ADXL355_REG_XDATA3 = 0x08, /**< X轴高字节，XYZ共连续9字节。 */
    ADXL355_REG_XDATA2 = 0x09, /**< X轴20位原始值的中间字节。 */
    ADXL355_REG_XDATA1 = 0x0A, /**< X轴低4位数据位于高半字节，低半字节不属于加速度。 */
    ADXL355_REG_YDATA3 = 0x0B, /**< Y轴高字节。 */
    ADXL355_REG_YDATA2 = 0x0C, /**< Y轴原始值中间字节。 */
    ADXL355_REG_YDATA1 = 0x0D, /**< Y轴原始值低4位在高半字节。 */
    ADXL355_REG_ZDATA3 = 0x0E, /**< Z轴高字节。 */
    ADXL355_REG_ZDATA2 = 0x0F, /**< Z轴原始值中间字节。 */
    ADXL355_REG_ZDATA1 = 0x10, /**< Z轴原始值低4位在高半字节。 */
    ADXL355_REG_FIFO_DATA = 0x11, /**< FIFO特殊突发读取端口，禁止普通递增跨区读取。 */
    ADXL355_REG_OFFSET_X_H = 0x1E, /**< X偏移高字节，XYZ偏移共6字节。 */
    ADXL355_REG_OFFSET_X_L = 0x1F, /**< X轴有符号偏移修正低字节。 */
    ADXL355_REG_OFFSET_Y_H = 0x20, /**< Y轴有符号偏移修正高字节。 */
    ADXL355_REG_OFFSET_Y_L = 0x21, /**< Y轴有符号偏移修正低字节。 */
    ADXL355_REG_OFFSET_Z_H = 0x22, /**< Z轴有符号偏移修正高字节。 */
    ADXL355_REG_OFFSET_Z_L = 0x23, /**< Z轴有符号偏移修正低字节。 */
    ADXL355_REG_ACT_EN = 0x24, /**< 活动检测轴使能。 */
    ADXL355_REG_ACT_THRESH_H = 0x25, /**< 活动阈值高字节。 */
    ADXL355_REG_ACT_THRESH_L = 0x26, /**< 活动检测阈值低字节。 */
    ADXL355_REG_ACT_COUNT = 0x27, /**< 连续超阈样本计数。 */
    ADXL355_REG_FILTER = 0x28, /**< ODR/低通与高通设置。 */
    ADXL355_REG_FIFO_SAMPLES = 0x29, /**< FIFO水位，单位为单轴字。 */
    ADXL355_REG_INT_MAP = 0x2A, /**< 四类事件分别映射到INT1/INT2。 */
    ADXL355_REG_SYNC = 0x2B, /**< 内部/外部时钟与同步选择。 */
    ADXL355_REG_RANGE = 0x2C, /**< 量程、中断极性和I2C速度。 */
    ADXL355_REG_POWER_CTL = 0x2D, /**< 待机、温度通路和DRDY输出控制。 */
    ADXL355_REG_SELF_TEST = 0x2E, /**< 自检使能与静电激励。 */
    ADXL355_REG_RESET = 0x2F, /**< 写0x52触发软件复位，仅SoftReset允许访问。 */
    ADXL355_REG_SHADOW_FIRST = 0x50, /**< 工厂影子基线首地址，用于早期修订的复位校验。 */
    ADXL355_REG_SHADOW_LAST = 0x54 /**< 工厂影子基线末地址，基线总长5字节。 */
};
#define ADXL355_STATUS_DATA_RDY 0x01U
#define ADXL355_STATUS_FIFO_FULL 0x02U
#define ADXL355_STATUS_FIFO_OVR 0x04U
#define ADXL355_STATUS_ACTIVITY 0x08U
#define ADXL355_STATUS_NVM_BUSY 0x10U
#define ADXL355_INT_RDY1 0x01U
#define ADXL355_INT_FULL1 0x02U
#define ADXL355_INT_OVR1 0x04U
#define ADXL355_INT_ACT1 0x08U
#define ADXL355_INT_RDY2 0x10U
#define ADXL355_INT_FULL2 0x20U
#define ADXL355_INT_OVR2 0x40U
#define ADXL355_INT_ACT2 0x80U
#define ADXL355_ACT_X 0x01U
#define ADXL355_ACT_Y 0x02U
#define ADXL355_ACT_Z 0x04U
#define ADXL355_FILTER_HPF_MASK 0x70U
#define ADXL355_FILTER_ODR_MASK 0x0FU
#define ADXL355_SYNC_EXT_CLK 0x04U
#define ADXL355_RANGE_INT_HIGH 0x40U
#define ADXL355_RANGE_I2C_HS 0x80U
#define ADXL355_POWER_STANDBY 0x01U
#define ADXL355_POWER_TEMP_OFF 0x02U
#define ADXL355_POWER_DRDY_OFF 0x04U
#define ADXL355_SELF_ST1 0x01U
#define ADXL355_SELF_ST2 0x02U
#define ADXL355_RESET_KEY 0x52U
#define ADXL355_FIFO_X_MARKER 0x01U
#define ADXL355_FIFO_EMPTY 0x02U
#define ADXL355_FIFO_WORDS 96U
#define ADXL355_FIFO_BYTES 288U
#define ADXL355_CONFIG_BYTES 17U /* 0x1E..0x2E，含POWER_CTL/SELF_TEST。 */
/**
 * @brief 软件写掩码为0表示只读或保留地址；RESET由安全复位API单独管理。
 * @param address 待查询的单个寄存器地址，不访问硬件。
 * @return 可写位掩码；0表示只读或保留。
 */
uint8_t DRV_Adxl355_WriteMask(uint8_t address);

typedef struct
{
    int32_t x; /**< X轴原始20位有符号计数，尚未换算为g。 */
    int32_t y; /**< Y轴原始计数。 */
    int32_t z; /**< Z轴原始计数。 */
    uint32_t ms; /**< 主机取得数据/结果的单调毫秒时间。 */
} DrvAccelSample;
typedef enum
{
    ADXL355_RANGE_2G = 1, /**< 量程±2g，数值对应RANGE字段编码。 */
    ADXL355_RANGE_4G = 2, /**< 量程±4g，数值对应RANGE字段编码。 */
    ADXL355_RANGE_8G = 3 /**< 量程±8g，数值对应RANGE字段编码。 */
} DrvAccelRange;
typedef enum
{
    ADXL355_ODR_4000 = 0, /**< 输出数据率4000 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_2000, /**< 输出数据率2000 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_1000, /**< 输出数据率1000 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_500, /**< 输出数据率500 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_250, /**< 输出数据率250 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_125, /**< 输出数据率125 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_62_5, /**< 输出数据率62.5 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_31_25, /**< 输出数据率31.25 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_15_625, /**< 输出数据率15.625 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_7_8125, /**< 输出数据率7.8125 Hz，对应FILTER的ODR编码。 */
    ADXL355_ODR_3_90625 /**< 输出数据率3.90625 Hz，对应FILTER的ODR编码。 */
} DrvAccelOdr;
typedef enum
{
    ADXL355_HPF_OFF = 0, /**< 关闭高通滤波。 */
    ADXL355_HPF_1, /**< 高通档位1，截止频率随ODR变化，比例见手册FILTER表。 */
    ADXL355_HPF_2, /**< 高通档位2，截止频率随ODR变化，比例见手册FILTER表。 */
    ADXL355_HPF_3, /**< 高通档位3，截止频率随ODR变化，比例见手册FILTER表。 */
    ADXL355_HPF_4, /**< 高通档位4，截止频率随ODR变化，比例见手册FILTER表。 */
    ADXL355_HPF_5, /**< 高通档位5，截止频率随ODR变化，比例见手册FILTER表。 */
    ADXL355_HPF_6 /**< 高通档位6，截止频率随ODR变化，比例见手册FILTER表。 */
} DrvAccelHpf;
typedef enum
{
    ADXL355_SELF_OFF = 0, /**< 关闭自检使能和激励。 */
    ADXL355_SELF_BASELINE = 1, /**< 仅使能自检，尚未施加静电激励。 */
    ADXL355_SELF_FORCE = 3 /**< 同时使能自检和静电激励。 */
} DrvAccelSelfTest;
typedef enum
{
    ADXL355_SYNC_INTERNAL = 0, /**< 内部时钟，默认自由运行。 */
    ADXL355_SYNC_INTERPOLATED = 2, /**< 内部时钟配合同步/插值模式。 */
    ADXL355_SYNC_EXT_CLOCK = 4, /**< 外部时钟模式，需要相应硬件时钟输入。 */
    ADXL355_SYNC_EXT_DIRECT = 5, /**< 外部时钟与直接同步模式。 */
    ADXL355_SYNC_EXT_INTERPOLATED = 6 /**< 外部时钟与插值同步模式。 */
} DrvAccelSync;
typedef struct
{
    uint8_t range; /**< DrvAccelRange，选择±2/4/8g。 */
    uint8_t odr; /**< DrvAccelOdr，输出速率及对应低通带宽。 */
    uint8_t hpf; /**< DrvAccelHpf，0关闭，1..6为高通档位。 */
    uint8_t watermark; /**< FIFO水位1..96个单轴字，一组XYZ占3字。 */
    uint8_t intMap; /**< INT_MAP位图，使用ADXL355_INT_*按位或。 */
    uint8_t sync; /**< DrvAccelSync；外部模式需要实际接入时钟/同步信号。 */
    uint8_t activityAxes; /**< ACT_X/Y/Z组合，0关闭活动检测。 */
    uint8_t activityCount; /**< 连续超阈次数，1..255。 */
    uint8_t selfTest; /**< DrvAccelSelfTest，自检使能/激励开关。 */
    uint16_t activityThreshold; /**< 活动阈值，每单位为8个原始加速度计数。 */
    int16_t offset[3]; /**< XYZ有符号偏移修正，每单位为16个原始计数，加到测量结果。 */
    bool interruptHigh; /**< true为INT1/INT2高有效，不影响专用DRDY。 */
    bool i2cHighSpeed; /**< I2C速率控制位；当前SPI接口不受此位影响。 */
    bool standby; /**< true待机，false测量；进入待机会重置FIFO。 */
    bool temperatureOff; /**< true关闭温度通路。 */
    bool drdyOff; /**< true关闭专用DRDY输出。 */
} DrvAdxl355Config;
enum
{
    DRV_ACCEL_IO = 1, /**< SPI启动、传输或超时导致初始化/采样失败。 */
    DRV_ACCEL_ID, /**< 器件身份与ADXL355期望标识不符。 */
    DRV_ACCEL_CONFIG, /**< 配置读回或影子基线校验失败。 */
    DRV_ACCEL_NVM, /**< 上电NVM忙状态超过初始化期限。 */
    DRV_ACCEL_STALE /**< 自动采样长时间没有取得新样本。 */
};
typedef enum
{
    DRV_API_OK = 0, /**< 请求接受或最终操作成功，具体阶段看接口约定。 */
    DRV_API_BUSY = -1, /**< 已有在途事务或未消费结果，稍后重试。 */
    DRV_API_ARGUMENT = -2, /**< 参数越界、空指针或寄存器保留编码。 */
    DRV_API_NOT_READY = -3, /**< 器件未就绪或所需数据通路已关闭。 */
    DRV_API_IO = -4, /**< SPI事务启动或传输错误。 */
    DRV_API_TIMEOUT = -5, /**< SPI事务超过配置的时间上限。 */
    DRV_API_VERIFY = -6, /**< 硬件读回与目标不符或计数非法。 */
    DRV_API_NVM = -7, /**< NVM仍忙，当前操作不可继续。 */
    DRV_API_RESET_SHADOW = -8, /**< 软件复位后的影子值与冷启动基线不符。 */
    DRV_API_INCOHERENT = -9, /**< 温度高字节复核仍不一致，超过有限重试次数。 */
    DRV_API_FIFO_ALIGN = -10, /**< FIFO空字或轴标记破坏XYZ对齐。 */
    DRV_API_FIFO_OVERRUN = -11, /**< FIFO发生覆盖，不能承诺样本连续。 */
    DRV_API_CAPACITY = -12 /**< 输出数组不能容纳恢复出的全部完整XYZ组。 */
} DrvAccelApiCode;
typedef enum
{
    DRV_OP_NONE = 0, /**< 无在途API请求。 */
    DRV_OP_INIT, /**< 初始化内部使用的完整配置流程。 */
    DRV_OP_READ, /**< 普通连续寄存器读取。 */
    DRV_OP_CONFIG, /**< 完整目标配置提交及读回验证。 */
    DRV_OP_SAMPLE, /**< 单次最新XYZ读取。 */
    DRV_OP_TEMPERATURE, /**< 温度读取及高字节一致性复核。 */
    DRV_OP_STATUS, /**< 读取一次STATUS并保存快照。 */
    DRV_OP_FIFO, /**< FIFO数量/数据/读后确认流程。 */
    DRV_OP_SELF_TEST, /**< 在线写入并校验自检控制。 */
    DRV_OP_HPF, /**< 在线写入并校验高通档位。 */
    DRV_OP_RESET /**< 软件复位、影子核验及原配置恢复。 */
} DrvAccelOperation;
typedef struct
{
    int code; /**< DrvAccelApiCode；FIFO错误仍需结合size判断是否存在可用数据。 */
    uint32_t ms; /**< 主机取得数据/结果的单调毫秒时间。 */
    uint16_t size; /**< 结果data中的有效字节数。 */
    uint8_t operation; /**< DrvAccelOperation，完成请求的种类。 */
    uint8_t status; /**< 本请求保存的STATUS快照，避免上层重复读清。 */
    uint8_t fifoEntries; /**< FIFO读取前的单轴字数。 */
    uint8_t fifoRemaining; /**< FIFO读取后的单轴字数。 */
    uint32_t fifoReadUs; /**< FIFO数量快照完成的主机微秒时刻，非传感器硬件锁存时间。 */
    uint8_t data[ADXL355_FIFO_BYTES]; /**< 结果副本，XYZ每组9字节，温度高字节在前。 */
} DrvAdxl355Result;
typedef struct
{
    uint32_t since; /**< 当前阶段开始的毫秒时间。 */
    uint32_t transaction; /**< DMA事务起点，用于有界超时。 */
    uint32_t retry; /**< 故障起点，用于控制自动重试间隔。 */
    uint32_t lastSample; /**< 最近取得样本时间，用于检测数据停滞。 */
    uint8_t phase; /**< 私有状态机阶段，调用方不得修改。 */
    uint8_t ids[4]; /**< AD、MEMS、PART、REV四个身份寄存器。 */
    uint8_t fault; /**< 最近初始化/自动采样故障，DRV_ACCEL_*。 */
    uint16_t size; /**< 有效数据字节数；内部SPI事务长度包含命令字节。 */
    uint8_t tx[APP_CFG_SPI_MAX_BYTES]; /**< 实例持有的DMA发送缓冲。 */
    uint8_t rx[APP_CFG_SPI_MAX_BYTES]; /**< DMA接收缓冲；rx[0]为命令阶段占位，数据从rx[1]开始。 */
    bool pending; /**< 存在尚未收取的BSP事务。 */
    bool ready; /**< 身份和配置读回已通过。 */
    bool autoRead; /**< 是否启用DRDY驱动的最新值采样。 */
    bool shadowValid; /**< 已保存冷启动工厂影子基线。 */
    bool recoveryRequired; /**< 严重错误，阻止未经确认的自动恢复。 */
    uint8_t shadow[5]; /**< 0x50..0x54冷启动基线，不允许被复位失败结果覆盖。 */
    DrvAccelSample sample; /**< 最近一次成功的三轴样本。 */
    DrvAdxl355Config config; /**< 最后一次读回验证成功的配置。 */
    DrvAdxl355Config target; /**< 在途目标配置，验证成功后才提交至config。 */
    struct
    {
        uint8_t op; /**< 当前请求种类，DRV_OP_NONE表示空闲。 */
        uint8_t phase; /**< 私有状态机阶段，调用方不得修改。 */
        uint8_t address; /**< 请求寄存器首地址。 */
        uint8_t value; /**< 单字节写入目标值。 */
        uint8_t attempt; /**< 温度一致性/软件复位重试次数。 */
        uint8_t entries; /**< FIFO读取前数量快照。 */
        uint8_t status; /**< 本请求保存的STATUS快照，避免上层重复读清。 */
        uint16_t count; /**< 请求数据字节数，不含命令。 */
        uint16_t temp; /**< 温度高字节复核暂存值。 */
        uint32_t since; /**< 当前阶段开始的毫秒时间。 */
        bool done; /**< 结果等待TakeResult，此时禁止下一请求覆盖缓冲。 */
        DrvAdxl355Result result; /**< 待交付的完成结果。 */
    } api;
} DrvAdxl355;
/* ==================== 公开接口与异步调用约定 ==================== */
/**
 * @par 调用顺序
 * 1. 初始化BSP/SPI DMA后，用Init或InitConfigured建立长期有效的实例。
 * 2. 由唯一拥有者Sensor AO在DMA通知/10ms后备事件中调用Step(device, now_ms)。
 * 3. Step返回2表示初始化完成，才允许提交配置、温度或FIFO等请求。
 * 4. 请求返回DRV_API_OK只表示接受，继续Step，返回3后调用TakeResult检查最终code。
 * 5. 未TakeResult前不覆盖结果，也不会自动采样；手动FIFO采集先AutoRead(false)。
 * @note 所有接口在同一个AO上下文调用，ISR只通知AO。禁止循环等待Step，以免阻塞QV。
 *       实例的sample/config/ids/fault供拥有者读取，其余字段仅由驱动管理。
 *       实例及内部DMA缓冲在事务完成前必须保持地址有效，不能并发争用SPI。
 */
/**
 * @brief 装载项目默认配置；全配置提交会先待机、写入/读回，再恢复目标电源模式。
 * @param config 输出：填入项目默认配置；之后可按需修改字段。
 */
void DRV_Adxl355_DefaultConfig(DrvAdxl355Config *config);
/**
 * @brief 检查所有枚举、保留值、水位1..96及活动计数1..255。
 * @param config 输入：待检查的完整配置，只检查合法性，不访问SPI。
 * @return true配置合法；false为空指针或字段取值非法。
 */
bool DRV_Adxl355_ConfigValid(const DrvAdxl355Config *config);
/**
 * @brief 冷启动默认配置，不执行软件复位；shadow基线仅在已知真实上电后首次建立。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param now 当前单调毫秒时间，允许uint32_t自然回绕。
 */
void DRV_Adxl355_Init(DrvAdxl355 *device, uint32_t now);
/**
 * @brief 冷启动自定义配置；非法配置立即返回false且不开始传输。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param now 当前单调毫秒时间，允许uint32_t自然回绕。
 * @param config 输入：冷启动目标配置；在调用中复制进实例。
 * @return true已建立初始化状态；false为实例指针/配置非法，尚未发起SPI。
 */
bool DRV_Adxl355_InitConfigured(DrvAdxl355 *device, uint32_t now, const DrvAdxl355Config *config);
/**
 * @brief 推进初始化、自动采样及异步请求，每次立即返回。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param now 当前单调毫秒时间，允许uint32_t自然回绕。
 * @return 0等待，1自动新样本，2初始化完成，3请求结果就绪，-1初始化/自动采样失败。
 */
int DRV_Adxl355_Step(DrvAdxl355 *device, uint32_t now);

/**
 * @brief 总线故障后重新初始化但保留工厂影子基线；不能用它覆盖软件复位校验失败。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param now 当前单调毫秒时间，允许uint32_t自然回绕。
 */
void DRV_Adxl355_Reinitialize(DrvAdxl355 *device, uint32_t now);
/**
 * @brief 关闭自动最新值读取后可手动管理FIFO，不取消在途DMA。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param enable true开启自动最新值采样，false停止发起后续自动读取。
 */
void DRV_Adxl355_AutoRead(DrvAdxl355 *device, bool enable);
/**
 * @brief 原子提交完整目标配置并读回；进入待机会重置FIFO，调用方须标记采集中断。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param config 输入：完整目标配置；在请求接受后复制进实例。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_Configure(DrvAdxl355 *device, const DrvAdxl355Config *config);
/**
 * @brief 设置±2/4/8g，成功后config.range才更新，后续换算须使用该量程。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param range DrvAccelRange；换算时使用实际生效量程。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetRange(DrvAdxl355 *device, DrvAccelRange range);
/**
 * @brief 同时设置ODR/LPF及HPF档位；执行待机配置流程。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param odr DrvAccelOdr输出速率枚举。
 * @param hpf 高通档位0..6，0关闭。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetFilter(DrvAdxl355 *device, DrvAccelOdr odr, DrvAccelHpf hpf);
/**
 * @brief 仅修改HPF并读回校验，允许测量时更新，不清空FIFO。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param hpf 高通档位0..6，0关闭。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetHighPass(DrvAdxl355 *device, DrvAccelHpf hpf);
/**
 * @brief 水位单位是单轴字数，范围1..96；建议使用3的倍数。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param words FIFO单轴字水位1..96，XYZ每组占3字。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetFifoWatermark(DrvAdxl355 *device, uint8_t words);
/**
 * @brief INT_MAP使用ADXL355_INT_*按位或；极性仅作用于INT1/2。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param map ADXL355_INT_*按位或。
 * @param activeHigh true高有效，false低有效，仅针对INT1/INT2。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetInterrupts(DrvAdxl355 *device, uint8_t map, bool activeHigh);
/**
 * @brief axes使用ACT_X/Y/Z，阈值单位=8个原始计数，连续次数1..255。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param axes ACT_X/Y/Z按位或，0关闭活动检测。
 * @param threshold 活动阈值寄存器值，每单位8个原始计数。
 * @param count 连续超阈样本数，1..255。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetActivity(DrvAdxl355 *device, uint8_t axes, uint16_t threshold, uint8_t count);
/**
 * @brief 三个有符号16位修正量会被加到结果；每单位=16个原始计数。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param x X偏移寄存器值，每单位16个原始计数。
 * @param y Y偏移寄存器值，每单位16个原始计数。
 * @param z Z偏移寄存器值，每单位16个原始计数。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetOffsets(DrvAdxl355 *device, int16_t x, int16_t y, int16_t z);
/**
 * @brief 设置待机、温度及DRDY开关；关闭数据通路后相关读取返回NOT_READY。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param standby true进入待机，false测量，进入待机会清空FIFO。
 * @param temperatureEnabled true开启温度通路。
 * @param drdyEnabled true开启DRDY输出。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetPower(DrvAdxl355 *device, bool standby, bool temperatureEnabled,
                         bool drdyEnabled);
/**
 * @brief 外部模式需调用方先具备手册要求的SYNC/1.024MHz硬件信号；本接口不改GPIO方向。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param sync DrvAccelSync；外部同步需要先具备相应硬件信号。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetSync(DrvAdxl355 *device, DrvAccelSync sync);
/**
 * @brief OFF/BASELINE/FORCE控制；上层需等待稳定、比较均值并恢复OFF。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param mode OFF关闭，BASELINE使能，FORCE使能并施加激励。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SetSelfTest(DrvAdxl355 *device, DrvAccelSelfTest mode);
/**
 * @brief 普通寄存器连续读；拒绝保留区/RESET/FIFO跨地址读取。FIFO必须使用ReadFifo。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param address 寄存器首地址，普通读写不可跨越保留区或操作FIFO/RESET。
 * @param count 连续读取的字节数，不含SPI命令字节。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_ReadRegisters(DrvAdxl355 *device, uint8_t address, uint16_t count);
/**
 * @brief 配置寄存器受保护写入；检查保留位并通过完整配置流程验证，RESET必须用SoftReset。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param address 寄存器首地址，普通读写不可跨越保留区或操作FIFO/RESET。
 * @param data 寄存器/FIFO原始字节，高字节在前；写入参数在调用中复制。
 * @param count 连续写入的字节数，不含SPI命令字节。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_WriteRegisters(DrvAdxl355 *device, uint8_t address, const uint8_t *data,
                               uint16_t count);
/**
 * @brief 请求最新XYZ九字节；按数据就绪调度，单纯连续读不承诺完整连续采样。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_ReadSample(DrvAdxl355 *device);
/**
 * @brief TEMP2/TEMP1突发读后重读TEMP2，检查跨字节更新；有限重试后报告不一致。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_ReadTemperature(DrvAdxl355 *device);
/**
 * @brief 读取一次STATUS并保存快照，读清副作用由实例拥有者统一处理。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_ReadStatus(DrvAdxl355 *device);
/**
 * @brief 再读取AD/MEMS/PART/REV四字节身份信息。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_ReadIdentity(DrvAdxl355 *device);
/**
 * @brief 取得已验证配置；初始化/配置事务未完成或实例未就绪时拒绝。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param config 输出：最后一次硬件读回验证成功的配置副本。
 * @return DRV_API_OK已取得；ARGUMENT/BUSY/NOT_READY未取得配置。
 */
int DRV_Adxl355_GetConfig(const DrvAdxl355 *device, DrvAdxl355Config *config);
/**
 * @brief 先读取状态/数量，再从0x11独立突发读取至多maxFrames组，保留覆盖丢样标志。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param maxFrames 最多读取的完整XYZ组数，1..APP_CFG_ACCEL_FIFO_FRAMES。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_ReadFifo(DrvAdxl355 *device, uint8_t maxFrames);
/**
 * @brief REVID<=1使用初始化保存的0x50..0x54基线校验，有限重试并恢复原配置。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @return
 * DRV_API_OK表示请求接受，BUSY/ARGUMENT/NOT_READY等表示拒绝；最终结果通过Step/TakeResult取得。
 */
int DRV_Adxl355_SoftReset(DrvAdxl355 *device);
/**
 * @brief 取走一次完成结果；未取走前不开始下一请求或自动采样。
 * @param device 唯一拥有者AO管理的长期有效实例。
 * @param result 输出结果副本，仅返回true时有效。
 * @return true已复制并消费一次结果；false为空指针或尚无结果。
 */
bool DRV_Adxl355_TakeResult(DrvAdxl355 *device, DrvAdxl355Result *result);
/**
 * @brief 高位优先20位二补码转换；忽略最低四位标志/保留位。
 * @param bytes 轴数据3字节，高位在前，最低4位不是加速度值。
 * @return 20位有符号原始计数；空指针返回0。
 */
int32_t DRV_Adxl355_Decode(const uint8_t bytes[3]);
/**
 * @brief 根据有效量程转换为微g；非法原始范围或量程返回0。
 * @param raw 原始20位有符号加速度计数，范围-524288..524287。
 * @param range DrvAccelRange；换算时使用实际生效量程。
 * @return 加速度，单位微g；非法输入返回0。
 */
int32_t DRV_Adxl355_MicroG(int32_t raw, uint8_t range);
/**
 * @brief 标称未校准温度，单位0.001℃。
 * @param raw 原始12位温度码，范围0..4095。
 * @return 温度，单位0.001摄氏度；非法输入返回INT32_MIN。
 */
int32_t DRV_Adxl355_TemperatureMilliC(uint16_t raw);
/** @brief 返回状态及已恢复完整三轴组数；遇到空/错轴标记会报告ALIGN，不输出半组。时间戳由上层补充。
 */
/**
 * @param data 输入FIFO原始字节，每个单轴字占3字节，高位在前。
 * @param size FIFO输入字节数，3的倍数且不超过288。
 * @param samples 调用方提供的XYZ输出数组，时间戳由上层另补。
 * @param capacity 输出数组可容纳的完整XYZ组数。
 * @param count 输出已恢复的完整XYZ组数，错误时也可能大于0。
 * @return DRV_API_OK或参数/对齐/容量错误；count仅统计已恢复的完整XYZ组。
 */
int DRV_Adxl355_FifoDecode(const uint8_t *data, uint16_t size, DrvAccelSample *samples,
                           uint8_t capacity, uint8_t *count);
#endif
