/** @file drv_scl3300_internal.h
 * @brief Driver 层 SCL3300 寄存器、帧及状态机私有定义。
 * @details 来源：同工作区主工程 drv_scl3300.c，STM32F103C8T6 / QP/C QV。
 */
#ifndef DRV_SCL3300_INTERNAL_H
#define DRV_SCL3300_INTERNAL_H

#include "drv_scl3300.h"

/*! 命令帧的 ADDR 字段（OP[4:0]），取自手册表 15/18 的寄存器地址。 */
#define SCL_ADDR_ACC_X      (0x01U)
#define SCL_ADDR_ACC_Y      (0x02U)
#define SCL_ADDR_ACC_Z      (0x03U)
#define SCL_ADDR_TEMP       (0x05U)
#define SCL_ADDR_STATUS     (0x06U)
#define SCL_ADDR_ANG_X      (0x09U)
#define SCL_ADDR_ANG_Y      (0x0AU)
#define SCL_ADDR_ANG_Z      (0x0BU)
#define SCL_ADDR_ANG_CTRL   (0x0CU)
#define SCL_ADDR_CMD        (0x0DU)
#define SCL_ADDR_WHOAMI     (0x10U)

/*! 手册表 15 固定写命令的低 16 位表示：高字节为动作数据低字节，低字节为示例 CRC。
 * NOTE (表示方式)：例如 Mode 3 的完整帧是 B4 00 02 25，此处保存 0x0225；
 * BuildFrame() 保留 0x0200、重新计算 CRC。这里不是可直接赋值的完整 D[23:8]。 */
#define SCL_DATA_SW_RESET   (0x2098U)
#define SCL_DATA_MODE1      (0x001FU)
#define SCL_DATA_MODE2      (0x0102U)
#define SCL_DATA_MODE3      (0x0225U)
#define SCL_DATA_MODE4      (0x0338U)
#define SCL_DATA_ANG_EN     (0x1F6FU)

/*! WHOAMI 的期望返回值（手册 6.7：Returned value is C1h）。 */
#define SCL_WHOAMI_VALUE    (0x00C1U)

/*! RS 位取值（手册 5.1.5 表 16）：01 = 正常运行、无标志。 */
#define SCL_RS_OK           (0x01U)

/*! STATUS（状态摘要）位定义，手册 6.3 表 27 逐位照抄；不是自研约定。
*  NOTE (为什么必须逐位分清，2026-10-14 现场实测)：手册 5.1.5 明确「状态摘要寄存器里
*   有**任何**标志活动时，RS 位显示错误（'11'）」。也就是说哪怕只锁存了复位标志，
*   之后每一条应答都带 RS=11。把「良性位」当成器件故障去整片重初始化，就会陷入
*   「复位 → 改模式 → 置位 → 采样被判错 → 又复位」的死循环（用户实测正是如此）。 */
#define SCL_STATUS_PIN_CONTINUITY (1U << 0)  /* 器件内部连接错误，可能器件故障 */
#define SCL_STATUS_PD             (1U << 2)  /* 未请求的掉电 */
#define SCL_STATUS_MEM            (1U << 3)  /* 非易失存储器错误 */
#define SCL_STATUS_CLK            (1U << 7)  /* 时钟错误 */
#define SCL_STATUS_DIGI2          (1U << 8)  /* 数字块错误 2 */
#define SCL_STATUS_DIGI1          (1U << 9)  /* 数字块错误 1 */

/*! 手册表 27 里明写「需要软件或硬件复位」的位：只有这些才值得整片重初始化。
*  NOTE (SAT/TEMP_SAT 不入列)：它们是**量程/温度条件**位，不是器件故障；出现时本帧
*   数据无效（由 RS=11 拦下），但不能靠复位器件解决。 */
#define SCL_STATUS_FAULT_MASK \
    (SCL_STATUS_DIGI1 | SCL_STATUS_DIGI2 | SCL_STATUS_CLK | SCL_STATUS_MEM | \
     SCL_STATUS_PD | SCL_STATUS_PIN_CONTINUITY)

/*! 状态摘要读清的上限帧数。手册 6.3.1 的例子连读三帧才返回 0x0000，这里留足余量。 */
#define SCL_STATUS_READ_MAX  (8U)

/*! 单个采样点因 RS≠01 允许的重做次数（先读清摘要再重做本点）。 */
#define SCL_POINT_RETRY_MAX  (2U)

/*! 还没读到过 STATUS。 */
#define SCL_STATUS_INVALID  (0xFFFFU)

/*! 帧长度：4 字节（32 位）。 */
#define SCL_FRAME_LEN       (4U)

/*! 采样点数：X/Y/Z 角度 + X/Y/Z 加速度 + 温度。 */
#define SCL_POINT_COUNT     (7U)

/*! `point` 的哨兵值：表示「当前没有在等某个采样点的响应」。 */
#define SCL_POINT_NONE      (0xFFU)

/*! 以「地址 + 固定命令尾部 + 读/写」描述命令；帧的 CRC 在运行期重新计算。 */
typedef struct {
    uint8_t  addr;
    uint16_t data;            /* 固定命令低 16 位表示，布局见上方 SCL_DATA_* 说明 */
    bool     write;
} SclCmd;

/*--------------------------------------------------------------- 内部状态 */
/* init 与 job 是两套独立状态：init 管器件能否采样，job 管一份结果是否待取。
 * 异常时可以同时处于「器件正在恢复」与「旧作业失败待取」，取走失败结果不会结束恢复。 */
typedef enum {
    SCL_INIT_WAKE = 0,    /* 退出可能保留的掉电模式 */
    SCL_INIT_WAKE_WAIT,   /* 等待唤醒后发软复位 */
    SCL_INIT_RESET,   /* 发 SW Reset                     */
    SCL_INIT_AFTER_RESET, /* 等手册 4.2 的 3 ms              */
    SCL_INIT_SET_MODE,    /* 写测量模式                      */
    SCL_INIT_ANG_EN,      /* 写 ANG_CTRL 使能角度            */
    SCL_INIT_ANG_EN_RESP, /* 丢弃 ANG_CTRL 写命令的响应      */
    SCL_INIT_WHOAMI,      /* 发起 WHOAMI 读取命令            */
    SCL_INIT_WHOAMI_RESP, /* 取 WHOAMI 实际响应              */
    SCL_INIT_DISCARD,     /* 历史名称：当前仅等待模式稳定，不发帧 */
    SCL_INIT_STATUS,      /* 提交一次 STATUS 读（把状态摘要读清） */
    SCL_INIT_STATUS2,     /* 收取并判读上一条命令的应答，决定继续读还是进 WHOAMI */
    SCL_RECOVER_STATUS,   /* 运行期异常：连续四帧读取并清除 STATUS */
    SCL_RECOVER_WAIT,     /* 清除失败：延迟后重新初始化传感器 */
    SCL_READY /* 自检通过 */
} SclInitState;

typedef enum {
    SCL_JOB_NONE = 0,     /* 无待取作业                     */
    SCL_JOB_RUNNING,      /* 逐帧读取中，sample 尚不完整     */
    SCL_JOB_DONE,         /* 完整快照待 GetSample 取走       */
    SCL_JOB_FAILED        /* 错误码待 GetSample 取走，不输出半份快照 */
} SclJobState;

typedef struct {
    SclInitState init;
    SclJobState  job;
    drv_status_t last_error;
    uint8_t mode;            /* 本轮初始化和整份采样统一使用的模式 */

    bool     frame_pending;   /* true = 已发起一笔事务，等 BSP 完成 */
    uint8_t  point;           /* 当前采样点索引；SCL_POINT_NONE = 无 */
    bool     point_first;     /* true = 该点的第 1 帧（提交命令）    */
    uint8_t  retry_stage;     /* 本点重做：1=发 STATUS 读清、2=本点命令帧、3=本点数据帧、0=正常 */
    uint8_t  point_retry;     /* 本点已重做次数（成功存点后归零）    */
    uint8_t  recovery_frame;  /* 本轮已收取的 STATUS 帧数 */
    uint8_t  status_reads;    /* 初始化阶段读清 STATUS 已提交的读次数（有界） */
    bool     recovery_reset;  /* 出现真故障位，读清不足以恢复 */

    uint32_t frame_ms;        /* DMA 事务开始时刻 */
    uint32_t last_bus_us;     /* 片选释放后的微秒时刻  */
    uint32_t reset_ms;        /* SW Reset 发出的时刻（等 3 ms）      */
    uint32_t job_ms;          /* 本次采样作业的起始时刻              */

    /* DMA 异步访问，缓冲必须跨 Process 调用保持有效，不能换成 Submit 的局部数组。 */
    uint8_t  tx[SCL_FRAME_LEN];
    uint8_t  rx[SCL_FRAME_LEN];

    /* 最近一次初始化/恢复读到的状态，不是每次采样都重新读取的实时 STATUS。 */
    uint16_t status;
    bool     status_valid;

    DrvSensorSample sample;
} SclDriver;

/* 驱动私有状态，所有入口均在 Sensor AO 上下文执行。 */
extern SclDriver SCL_device;
extern SclCmd const SCL_readStatus;

uint16_t SCL_RxData(void);
uint8_t SCL_RxRs(void);
bool SCL_RxCrcOk(void);
bool SCL_GapElapsed(void);
bool SCL_Submit(SclCmd const *cmd, uint8_t point, bool first);
bool SCL_Collect(drv_status_t *result);
void SCL_Finish(drv_status_t result);
void SCL_StartRecovery(drv_status_t error);
void SCL_RetryLater(void);
void SCL_RecoverStep(void);
void SCL_InitStep(void);
void SCL_JobStep(void);

#endif /* DRV_SCL3300_INTERNAL_H */
