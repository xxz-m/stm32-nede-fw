/** @file sensor.c
 * @brief App 层 Sensor 活动对象，负责 STM32F103C8T6 上的传感器采样和 USART2 输出。
 * @details QP/C 6.9.1 + QV，每次事件有界推进，不在 AO 内等待 SPI、Flash 或串口完成。
 *          SCL3300 串口验证与 ADXL355 的三种既有工作模式编译互斥。
 *          统一由 app.c 启动唯一 Sensor AO。
 */
#include "app_config.h"

#if APP_CFG_ACCEL_ENABLE && !APP_CFG_SCL3300_ACTIVE
#include "actors.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_log.h"
#include "drv_adxl355.h"

/* ---------- 共用硬件通知 ---------- */

static volatile bool l_pending; /**< 已投递 Sensor 通知，等待 AO 消费。 */

/** @brief 将 SPI DMA、传感器引脚或串口通知合并为一个静态事件，可从中断调用。
 * @details 事件只提示 AO 检查当前进度。队列满时清除合并标志，后续硬件通知可再次投递，
 *          10 ms 时间事件也会检查驱动及串口状态。
 */
void Sensor_spiSink(void)
{
    static const QEvt event = {(QSignal)SENSOR_SPI_SIG, 0U, 0U};
    if (!l_pending)
    {
        l_pending = true;
        if (!QACTIVE_POST_X(AO_Sensor, &event, 0U, (void *)0))
        {
            l_pending = false;
        }
    }
}

#if APP_CFG_DEVICE_PROTOCOL
#include "svc_accel_stream.h"
#include "svc_device_protocol.h"
#include "svc_device_store.h"
#include <string.h>

/* ---------- V0.4 命令会话状态 ---------- */

typedef enum
{
    SENSOR_CAPTURE_STARTING, /**< 读回测量配置后才请求温度和 FIFO。 */
    SENSOR_CAPTURE_READING, /**< 按 FIFO 顺序读样并组帧。 */
    SENSOR_CAPTURE_STOPPING, /**< 够数后验证待机，再放行最后一帧。 */
    SENSOR_CAPTURE_DRAINING /**< 等软件队列和 UART 末位发送完成。 */
} SensorCapturePhase;

typedef enum
{
    SENSOR_MODE_QUERY, /**< 有限问询，末帧 UART TC 后才释放模式。 */
    SENSOR_MODE_CONTINUOUS, /**< 连续上报，锁定到复位。 */
    SENSOR_MODE_MONITOR /**< 定时采样结束后继续监听，只有复位才释放模式。 */
} SensorMode;

typedef enum
{
    MONITOR_BASELINE, /**< 等高通稳定并收集静止基准。 */
    MONITOR_ACK, /**< 基准就绪，等待布防确认发完。 */
    MONITOR_ARMED, /**< 只比较阈值，尚未向总线发送波形。 */
    MONITOR_TRIGGERED /**< 从触发样本起上报，按请求时长采样。 */
} MonitorPhase;

typedef struct
{
    MonitorPhase phase; /**< 布防与触发阶段，仅监听模式使用。 */
    int32_t baseline[3]; /**< 基准原始计数，建立前保存各轴累加值。 */
    uint32_t thresholdRaw; /**< 工程阈值向上取整到当前量程的原始计数。 */
    uint32_t armedUs; /**< 布防确认或本轮完成状态发完的微秒时刻。 */
    uint32_t groupsPerTrigger; /**< 每次触发的有效组数，0 表示触发后持续上报。 */
    uint8_t axes; /**< 位 0～2 对应 XYZ。 */
    uint8_t requiredHits; /**< 实际要求连续达标的组数，最少为 1。 */
    uint8_t hits; /**< 当前连续达标组数。 */
    uint8_t baselineGroups; /**< 已用于计算静止基准的样本组数。 */
    bool discardBeforeArm; /**< 跳过 FIFO 中早于本次开始监听的样本。 */
} SensorMonitor;

typedef struct
{
    SvcAccelStream stream; /**< 已完整组帧、等待串口发送的有界队列。 */
    DrvAccelSample samples[APP_CFG_ACCEL_FIFO_FRAMES]; /**< 单次 FIFO 解码区。 */
    BspRs485Stats tx; /**< 发送进度及故障计数快照。 */
    SensorCapturePhase phase; /**< 本轮开始、读样或结束阶段。 */
    SensorMode mode; /**< 从命令接纳到收尾期间保持原模式。 */
    SensorMonitor monitor; /**< 监听专用状态，触发后复用同一 FIFO 和组帧器。 */
    uint32_t remaining; /**< 有限采集还需接收的组数。 */
    uint32_t warmupRemaining; /**< 开启高通时，需读出但不上报的起始组数。 */
    uint32_t periodUs; /**< 名义样本周期，单位微秒。 */
    uint32_t nextUs; /**< 下一组的名义采样时间，单位微秒。 */
    uint32_t sampleSince; /**< 上次取得样本的时刻，单位毫秒。 */
    uint32_t fifoSince; /**< 上次请求 FIFO 的时刻，单位毫秒。 */
    uint32_t tempSince; /**< 上次请求温度的时刻，单位毫秒。 */
    uint32_t txSince; /**< 上次确认串口发送进度的时刻，单位毫秒。 */
    uint32_t resetWindowSince; /**< 最近一次实际开放复位接收的毫秒时刻。 */
    int16_t temperature; /**< 最近有效温度，单位 0.1℃。 */
    bool tempValid; /**< 首次取得有效温度后才读取 FIFO。 */
    bool timeValid; /**< 已从首批 FIFO 建立时间锚点。 */
    bool resetWindowHeld; /**< 当前延长接收窗口已打开，串口暂停启动新的波形帧。 */
} SensorCapture;

typedef enum
{
    DEVICE_BOOT, /**< 应用已保存的量程和高通，再上报配置。 */
    DEVICE_READY, /**< 执行查询、配置、启动采集或复位命令。 */
    DEVICE_APPLY, /**< 校验传感器的在线配置，成功后保存。 */
    DEVICE_SAVE, /**< 按 10 ms 事件推进备用页写入，提交后才可原样回包。 */
    DEVICE_REPLY, /**< 等回包 UART TC，决定待命或复位。 */
    DEVICE_REPLY_ABORT, /**< 回包失败，等取消后的线端收尾。 */
    DEVICE_CAPTURE, /**< 从开始采集到最后一帧发完，采样期间只接受复位。 */
    DEVICE_RECOVER, /**< 等器件恢复原配置且总线空闲，再按锁定标记决定后续。 */
    DEVICE_RESET, /**< 回包后的复位动作标记，由回包阶段执行。 */
    DEVICE_LOCKED, /**< 持续或监听故障，保留复位专用接收窗口。 */
    DEVICE_FAULT /**< 保持锁定，等待外部复位。 */
} DevicePhase;

typedef struct
{
    QActive super; /**< QP 基类，必须是首成员。 */
    QTimeEvt timer; /**< 10 ms 后备事件及 Flash 分步推进。 */
    DrvAdxl355 device; /**< 由本 AO 独占的 DMA 事务和生效配置。 */
    DrvAdxl355Result result; /**< 静态 SPI 结果，避免占用 QV 公共栈。 */
    SensorCapture capture; /**< 采集上下文及有界发送队列。 */
    SvcDeviceStore store; /**< 独立版配置页的写入上下文。 */
    SvcDeviceConfig config; /**< 当前使用的配置，来自有效 Flash 记录或启动默认值。 */
    SvcDeviceConfig pending; /**< 等待传感器验证或 Flash 提交的新配置。 */
    BspFrame command; /**< 静态接收段，同时保留修改命令原始回填。 */
    DevicePhase phase; /**< 当前会话阶段。 */
    DevicePhase afterReply; /**< 回包收尾后的动作，待命或按新通信配置复位。 */
    uint32_t since; /**< 本阶段起点，单位毫秒。 */
    uint32_t replyFrames; /**< 本次回复开始时的 UART TC 计数。 */
    uint32_t replyDrops; /**< 本次回复开始时的发送丢弃计数。 */
    bool transportChange; /**< 地址或波特率已变更，回填后复位。 */
    bool recoveryLocked; /**< 连续采集异常后仍锁定到复位。 */
    bool recoveryReady; /**< 恢复配置已读回确认，等总线收尾。 */
    bool bootReport; /**< 启动报告失败时保持锁定。 */
} SensorDevice;

static SensorDevice l_sensor;
QActive *const AO_Sensor = &l_sensor.super;

/* 配置、回包和采集的私有入口实现在主状态机之后。 */
static DrvAdxl355Config SensorDevice_StandbyConfig(const DrvAdxl355Config *base,
                                                  const SvcDeviceConfig *config);
static void SensorDevice_BeginSave(SensorDevice *me, uint32_t now);
static void SensorDevice_ChangeConfig(SensorDevice *me, SvcDeviceCommand command,
                                     const SvcDeviceRequest *request, uint32_t now);
static void SensorDevice_SendReply(SensorDevice *me, const uint8_t *data, uint16_t size,
                                   uint32_t now, DevicePhase afterReply);
static void SensorDevice_StepReply(SensorDevice *me, uint32_t now);
static int SensorCapture_Begin(SensorCapture *capture, DrvAdxl355 *device,
                               const SvcDeviceRequest *request, const SvcDeviceConfig *config,
                               SensorMode mode, uint8_t odr, uint32_t now);
static int SensorCapture_Step(SensorCapture *capture, DrvAdxl355 *device,
                              DrvAdxl355Result *result, uint32_t now);

/* ---------- V0.4 主状态机 ---------- */

/** @brief 把收包窗口交回总线，现有有效配置继续使用。 */
static void SensorDevice_EnterReady(SensorDevice *me)
{
    me->phase = DEVICE_READY;
    BSP_rs485BlockCommands(false);
}

/** @brief 关闭采集期间的接收窗口，丢掉未执行的接收段，允许波形队列继续发送。 */
static void closeResetWindow(SensorCapture *capture)
{
    BSP_rs485BlockCommands(true);
    BSP_rs485HoldTx(false);
    capture->resetWindowHeld = false;
}

/** @brief 接受复位寄存器写入，用原始命令回填，再由回包状态执行普通 MCU 复位。
 * @details 波形发送时接收器关闭。中止 SPI、丢掉未发送的波形后才能回包，
 *          主机可能已收到本轮部分波形，重启后仍使用原先提交的配置。now 为当前毫秒时刻。
 */
static void beginReset(SensorDevice *me, uint32_t now)
{
    if (me->phase == DEVICE_CAPTURE)
    {
        closeResetWindow(&me->capture);
        BSP_spiCancel();
        SVC_AccelStream_Clear(&me->capture.stream);
        BSP_rs485DiscardQueuedTx();
    }
    SensorDevice_SendReply(me, me->command.data, me->command.size, now, DEVICE_RESET);
}

/** @brief 处理波形帧之间收到的报文，只有验证通过的复位帧能打断采集。
 * @details 每个事件只检查有限个已封段报文。周期性暂停新 TX DMA，在途帧等 UART TC，
 *          从线端空闲时开始留出较长的接收窗口。窗口内照常读 FIFO 并缓存波形。
 *          窗口到期后由 BSP 等正在接收的报文封段，再恢复发送。
 * @param me 持有采集上下文的 Sensor AO。
 * @param now 当前时刻，单位毫秒。
 * @return 已接受复位时返回 true，调用方本事件不再推进采集。
 */
static bool pollResetCommand(SensorDevice *me, uint32_t now)
{
    for (unsigned slot = 0; slot < APP_CFG_RS485_RX_SLOTS; ++slot)
    {
        if (!BSP_rs485Read(&me->command))
        {
            break;
        }
        SvcDeviceRequest request = {0};
        if (SVC_Device_Parse(me->command.data, me->command.size, me->config.address,
                             &request) == SVC_DEVICE_RESET)
        {
            beginReset(me, now);
            return true;
        }
    }
    return false;
}

/** @brief 采集期间在复位命令和波形发送间交接总线。 */
static bool pollCaptureReset(SensorDevice *me, uint32_t now)
{
    if (pollResetCommand(me, now))
    {
        return true;
    }
    SensorCapture *capture = &me->capture;
    if (capture->resetWindowHeld)
    {
        if (now - capture->resetWindowSince >= APP_CFG_DEVICE_RESET_WINDOW_MS)
        {
            BSP_rs485HoldTx(false);
            capture->resetWindowHeld = false;
        }
    }
    else if (now - capture->resetWindowSince >= APP_CFG_DEVICE_RESET_WINDOW_PERIOD_MS)
    {
        BSP_rs485HoldTx(true);
        if (BSP_rs485WireIdle())
        {
            capture->resetWindowHeld = true;
            capture->resetWindowSince = now;
        }
    }
    return false;
}

/** @brief 中止本轮会话，取消 RS485 待发送帧，并按当前配置重新初始化 ADXL355。
 * @param me 当前 Sensor AO。
 * @param now 恢复起点，单位毫秒，用于限制等待总线空闲的时间。
 * @param error 要记录到 USART1 的故障码。
 * @param locked 为真时，即使器件恢复成功也保持命令窗口关闭，等待复位。
 */
static void SensorDevice_Recover(SensorDevice *me, uint32_t now, int error, bool locked)
{
    LOG_E("device: phase=%u error=%d locked=%u", (unsigned)me->phase, error, (unsigned)locked);
    closeResetWindow(&me->capture);
    BSP_rs485Abort();
    SVC_AccelStream_Clear(&me->capture.stream);
    me->device.config = SensorDevice_StandbyConfig(&me->device.config, &me->config);
    DRV_Adxl355_Reinitialize(&me->device, now);
    me->recoveryLocked = locked;
    me->recoveryReady = false;
    me->since = now;
    me->phase = DEVICE_RECOVER;
}

/** @brief 待命时消费一个由 USART2 IDLE 封段的接收结果，并启动对应会话。
 * @details 无效报文直接丢弃，再投递一次通知以继续检查排队的接收段。合法命令先关闭接收并
 *          丢弃残段。若进入采集，重新开启只处理复位的接收路径。now 为当前毫秒时刻。
 */
static void readCommand(SensorDevice *me, uint32_t now)
{
    if (!BSP_rs485Read(&me->command))
    {
        return;
    }
    SvcDeviceRequest request = {0};
    SvcDeviceCommand command = SVC_Device_Parse(me->command.data, me->command.size,
                                                me->config.address, &request);
    if (command == SVC_DEVICE_INVALID)
    {
        Sensor_spiSink();
        return;
    }
    BSP_rs485BlockCommands(true);
    uint8_t reply[SVC_DEVICE_ERROR_BYTES];
    if (command == SVC_DEVICE_DISCOVER || command == SVC_DEVICE_INFO)
    {
        SVC_Device_Report(reply, &me->config, command == SVC_DEVICE_DISCOVER);
        SensorDevice_SendReply(me, reply, SVC_DEVICE_CONFIG_BYTES, now, DEVICE_READY);
    }
    else if (command == SVC_DEVICE_START || command == SVC_DEVICE_ARM)
    {
        uint16_t limit;
        uint8_t odr;
        /* 先按波特率、每帧组数和器件 ODR 档位校验，合法请求才启动测量。 */
        uint8_t error = SVC_Device_CheckStart(&request, me->config.baudCode, &odr, &limit);
        if (command == SVC_DEVICE_ARM && (!request.axes || request.axes > 7U || !request.thresholdMg))
        {
            error = 2U;
            limit = 0U;
        }
        if (error)
        {
            SVC_Device_Error(reply, me->config.address, error, limit);
            SensorDevice_SendReply(me, reply, SVC_DEVICE_ERROR_BYTES, now, DEVICE_READY);
            return;
        }
        SensorMode mode = request.total ? SENSOR_MODE_QUERY : SENSOR_MODE_CONTINUOUS;
        if (command == SVC_DEVICE_ARM)
        {
            mode = SENSOR_MODE_MONITOR;
        }
        me->phase = DEVICE_CAPTURE;
        int code = SensorCapture_Begin(&me->capture, &me->device, &request, &me->config, mode, odr, now);
        if (code != DRV_API_OK)
        {
            SensorDevice_Recover(me, now, code, mode != SENSOR_MODE_QUERY);
            return;
        }
        (void)DRV_Adxl355_Step(&me->device, now);
        BSP_rs485BlockCommands(false);
        (void)pollCaptureReset(me, now);
    }
    else if (command == SVC_DEVICE_RESET)
    {
        beginReset(me, now);
    }
    else
    {
        SensorDevice_ChangeConfig(me, command, &request, now);
    }
}

/** @brief 以当前毫秒时刻推进启动、在线配置或恢复期间的异步驱动事务。
 * @details 启动读回成功才发配置报告，在线配置读回成功才启动 Flash 保存。恢复读回成功后，
 *          还要等待软件发送队列及线端都空闲。持续或监听采集发生故障后保留模式锁。
 */
static void stepDriver(SensorDevice *me, uint32_t now)
{
    int step = me->recoveryReady && me->phase == DEVICE_RECOVER ? 0 : DRV_Adxl355_Step(&me->device, now);
    if (me->phase == DEVICE_BOOT && step == 2)
    {
        uint8_t report[SVC_DEVICE_CONFIG_BYTES];
        SVC_Device_Report(report, &me->config, false);
        me->bootReport = true;
        SensorDevice_SendReply(me, report, sizeof(report), now, DEVICE_READY);
    }
    else if (me->phase == DEVICE_APPLY && me->device.api.done)
    {
        if (DRV_Adxl355_TakeResult(&me->device, &me->result) && me->result.code == DRV_API_OK)
        {
            SensorDevice_BeginSave(me, now);
        }
        else
        {
            SensorDevice_Recover(me, now, DRV_API_VERIFY, false);
        }
    }
    else if (me->phase == DEVICE_RECOVER)
    {
        if (step < 0)
        {
            LOG_E("device: sensor initialization failed code=%u", (unsigned)me->device.fault);
        }
        me->recoveryReady |= step == 2;
        if (me->recoveryReady && BSP_rs485Idle() && BSP_rs485WireIdle() && !me->recoveryLocked)
        {
            SensorDevice_EnterReady(me);
        }
        else if (step < 0 || (me->recoveryReady && me->recoveryLocked) ||
                 now - me->since >= APP_CFG_DEVICE_TX_TIMEOUT_MS)
        {
            if (me->recoveryLocked)
            {
                /* 传感器恢复失败也不能封死总线。只开放复位，不解除模式锁。 */
                me->phase = DEVICE_LOCKED;
                BSP_rs485BlockCommands(false);
            }
            else
            {
                me->phase = DEVICE_FAULT;
            }
        }
    }
    else if (step < 0 && me->phase == DEVICE_APPLY)
    {
        SensorDevice_Recover(me, now, step, false);
    }
    else if (step < 0)
    {
        LOG_E("device: sensor initialization failed code=%u", (unsigned)me->device.fault);
        me->phase = DEVICE_FAULT;
    }
}

/** @brief 按会话阶段有界推进一次。tick 表示本次由 10 ms 定时事件唤醒。
 * @details SPI、引脚和 UART 事件也能推进会话。Flash 保存只由定时事件分步推进，
 *          避免硬件通知密集时连续执行多步 Flash 操作。返回 QV 前再服务一次 UART，
 *          让本事件刚入队的配置回包或波形帧可以开始发送。
 */
static void process(SensorDevice *me, bool tick)
{
    l_pending = false;
    uint32_t now = BSP_uptimeMs();
    if (me->phase == DEVICE_CAPTURE &&
        (me->capture.phase == SENSOR_CAPTURE_STARTING || me->capture.phase == SENSOR_CAPTURE_READING) &&
        pollCaptureReset(me, now))
    {
        BSP_rs485Poll();
        return;
    }
    BSP_rs485Poll();
    switch (me->phase)
    {
    case DEVICE_BOOT:
    case DEVICE_APPLY:
    case DEVICE_RECOVER:
        stepDriver(me, now);
        break;
    case DEVICE_READY:
        readCommand(me, now);
        break;
    case DEVICE_LOCKED:
        (void)pollResetCommand(me, now);
        break;
    case DEVICE_SAVE:
        if (tick)
        {
            int status = SVC_DeviceStore_Step(&me->store);
            if (status > 0)
            {
                /* 提交成功后才更新活动配置，原始命令仍保存在接收段中供回填。 */
                me->config = me->pending;
                SensorDevice_SendReply(me, me->command.data, me->command.size, now,
                                       me->transportChange ? DEVICE_RESET : DEVICE_READY);
            }
            else if (status < 0)
            {
                SensorDevice_Recover(me, now, DRV_API_IO, false);
            }
        }
        break;
    case DEVICE_REPLY:
    case DEVICE_REPLY_ABORT:
        SensorDevice_StepReply(me, now);
        break;
    case DEVICE_CAPTURE:
    {
        int status = SensorCapture_Step(&me->capture, &me->device, &me->result, now);
        if (me->capture.mode == SENSOR_MODE_MONITOR &&
            (status == 1 || (status == 0 && me->capture.monitor.phase == MONITOR_ACK)))
        {
            uint8_t reply[SVC_DEVICE_MONITOR_STATUS_BYTES];
            closeResetWindow(&me->capture);
            SVC_Device_MonitorStatus(reply, me->config.address, status == 1 ? 1U : 0U);
            SensorDevice_SendReply(me, reply, sizeof(reply), now, DEVICE_CAPTURE);
        }
        else if (status == 1)
        {
            SensorDevice_EnterReady(me);
        }
        else if (status < 0)
        {
            SensorDevice_Recover(me, now, status, me->capture.mode != SENSOR_MODE_QUERY);
        }
        break;
    }
    default:
        break;
    }
    BSP_rs485Poll();
}

/** @brief QV 运行态：合并硬件通知和周期后备事件。 */
static QState Sensor_running(SensorDevice *const me, QEvt const *const e)
{
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->timer, 1U, 1U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->timer);
        return Q_HANDLED();
    case SENSOR_SPI_SIG:
    case SENSOR_TICK_SIG:
        process(me, e->sig == SENSOR_TICK_SIG);
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief 初始转换在 app.c 启动 AO 时执行，不等待任何外设。 */
static QState Sensor_initial(SensorDevice *const me, void const *const par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&Sensor_running);
}

/** @brief 装配 Sensor AO、加载配置并登记 ADXL355 初始化，供 app.c 启动前调用。
 * @details USART2 在接收 DMA 开启前应用保存的波特率。器件以待机配置启动，关闭驱动的
 *          自动最新值读取，随后由 AO 事件推进初始化。启动报告发送完成才接受主机命令。
 */
void Sensor_ctor(void)
{
    memset(&l_sensor, 0, sizeof(l_sensor));
    l_pending = false;
    QActive_ctor(AO_Sensor, Q_STATE_CAST(&Sensor_initial));
    QTimeEvt_ctorX(&l_sensor.timer, AO_Sensor, SENSOR_TICK_SIG, 0U);
    SVC_DeviceStore_Load(&l_sensor.store, &l_sensor.config);
    DrvAdxl355Config config;
    DRV_Adxl355_DefaultConfig(&config);
    config = SensorDevice_StandbyConfig(&config, &l_sensor.config);
    if (!BSP_deviceBaud(SVC_Device_Baud(l_sensor.config.baudCode)) ||
        !DRV_Adxl355_InitConfigured(&l_sensor.device, BSP_uptimeMs(), &config))
    {
        l_sensor.phase = DEVICE_FAULT;
        LOG_E("device: startup configuration failed");
    }
    DRV_Adxl355_AutoRead(&l_sensor.device, false);
    BSP_rs485BlockCommands(true);
}

/* ---------- V0.4 配置应用与保存 ---------- */

/** @brief 基于 base 复制一份待机配置，将协议配置 config 的量程 g 数映射为 RANGE 编码。
 * @return 带新量程和高通的驱动配置，其余驱动参数沿用 base。
 */
static DrvAdxl355Config SensorDevice_StandbyConfig(const DrvAdxl355Config *base, const SvcDeviceConfig *config)
{
    DrvAdxl355Config target = *base;
    target.range = config->range == 2U ? ADXL355_RANGE_2G :
                   (config->range == 4U ? ADXL355_RANGE_4G : ADXL355_RANGE_8G);
    target.hpf = config->hpf;
    target.standby = true;
    return target;
}

/** @brief 登记待保存的参数，后续由定时事件推进 Flash 写入。
 * @param me 持有当前配置和候选配置的 Sensor AO。
 * @param now 当前毫秒时刻，登记失败时用于启动恢复。
 */
static void SensorDevice_BeginSave(SensorDevice *me, uint32_t now)
{
    if (SVC_DeviceStore_Begin(&me->store, &me->pending))
    {
        me->phase = DEVICE_SAVE;
    }
    else
    {
        SensorDevice_Recover(me, now, DRV_API_IO, false);
    }
}

/** @brief 为已解析的配置命令建立候选值，并选择回填、传感器验证或 Flash 保存路径。
 * @details command 和 request 来自协议解析器，now 为当前毫秒时刻。值相同直接回填，
 *          避免擦写 Flash。量程和高通必须经驱动读回验证再持久化。地址和波特率可直接保存，
 *          运行中的串口继续使用旧波特率发送回填，复位后才应用新通信配置。
 */
static void SensorDevice_ChangeConfig(SensorDevice *me, SvcDeviceCommand command, const SvcDeviceRequest *request,
                                     uint32_t now)
{
    me->pending = me->config;
    if (request->value > UINT8_MAX)
    {
        SensorDevice_EnterReady(me);
        return;
    }
    uint8_t value = (uint8_t)request->value;
    me->transportChange = command == SVC_DEVICE_SET_ADDRESS || request->reg == SVC_DEVICE_REG_BAUD;
    if (command == SVC_DEVICE_SET_ADDRESS)
    {
        me->pending.address = value;
    }
    else if (request->reg == SVC_DEVICE_REG_BAUD)
    {
        me->pending.baudCode = value;
    }
    else if (request->reg == SVC_DEVICE_REG_RANGE)
    {
        me->pending.range = value;
    }
    else
    {
        me->pending.hpf = value;
    }
    if (!SVC_Device_ConfigValid(&me->pending))
    {
        SensorDevice_EnterReady(me);
        return;
    }
    if (!memcmp(&me->pending, &me->config, sizeof(me->config)))
    {
        SensorDevice_SendReply(me, me->command.data, me->command.size, now, DEVICE_READY);
    }
    else if (me->transportChange)
    {
        SensorDevice_BeginSave(me, now);
    }
    else
    {
        DrvAdxl355Config target = SensorDevice_StandbyConfig(&me->device.config, &me->pending);
        int code = DRV_Adxl355_Configure(&me->device, &target);
        if (code != DRV_API_OK)
        {
            SensorDevice_Recover(me, now, code, false);
            return;
        }
        me->phase = DEVICE_APPLY;
        (void)DRV_Adxl355_Step(&me->device, now);
    }
}

/* ---------- V0.4 半双工回包 ---------- */

/** @brief 回包失败时取消待发内容并关闭命令窗口，保留已提交配置。
 * @details 记录取消时的毫秒时刻 now，让后续事件等待线端收尾并执行有界超时处理。
 */
static void abortReply(SensorDevice *me, uint32_t now)
{
    LOG_E("device: reply failed");
    BSP_rs485BlockCommands(true);
    BSP_rs485Abort();
    me->phase = DEVICE_REPLY_ABORT;
    me->since = now;
}

/** @brief 从 data 复制 size 字节到 BSP 发送队列，登记回包收尾后要执行的动作。
 * @details now 是发送超时起点，单位毫秒。BSP 当场复制，调用方可传入栈上的帧。
 *          对回待命的回复，预先安排 UART TC 后恢复接收，以承接紧随回包的主机命令。
 */
static void SensorDevice_SendReply(SensorDevice *me, const uint8_t *data, uint16_t size, uint32_t now,
                                   DevicePhase afterReply)
{
    BspRs485Stats stats;
    BSP_rs485Stats(&stats);
    me->replyFrames = stats.txFrames;
    me->replyDrops = stats.txDrops;
    me->afterReply = afterReply;
    me->since = now;
    me->phase = DEVICE_REPLY;
    if (!BSP_rs485Write(data, size))
    {
        abortReply(me, now);
    }
    else if (afterReply == DEVICE_READY || afterReply == DEVICE_CAPTURE)
    {
        BSP_rs485ReceiveAfterTx();
    }
}

/** @brief 按当前毫秒时刻推进回包完成或取消后的收尾。
 * @details UART TC 表明最后一个停止位已发完，DMA 交付数据时仍可能在发送。启动报告失败
 *          会锁定命令窗口。地址或波特率已提交时，回包失败也会在总线空闲或超时后复位，
 *          让设备以已持久化的参数启动。主动复位沿用同一回包和有界收尾路径。
 */
static void SensorDevice_StepReply(SensorDevice *me, uint32_t now)
{
    if (me->phase == DEVICE_REPLY)
    {
        BspRs485Stats stats;
        BSP_rs485Stats(&stats);
        if (stats.txDrops != me->replyDrops || now - me->since >= APP_CFG_DEVICE_TX_TIMEOUT_MS)
        {
            abortReply(me, now);
            return;
        }
        if (stats.txFrames == me->replyFrames || !BSP_rs485Idle())
        {
            return;
        }
    }
    else if (!BSP_rs485WireIdle() || !BSP_rs485Idle())
    {
        if (now - me->since < APP_CFG_DEVICE_TX_TIMEOUT_MS)
        {
            return;
        }
        if (me->afterReply == DEVICE_READY)
        {
            me->phase = DEVICE_FAULT;
            return;
        }
    }
    if (me->afterReply == DEVICE_RESET)
    {
        me->phase = DEVICE_FAULT;
        BSP_deviceReset();
    }
    else if (me->afterReply == DEVICE_CAPTURE)
    {
        if (me->phase == DEVICE_REPLY_ABORT)
        {
            SensorDevice_Recover(me, now, DRV_API_IO, true);
            return;
        }
        /* 首次布防和定时采样结束共用此处。保留基准与测量配置，重新累计达标组数。 */
        me->capture.monitor.armedUs = BSP_uptimeUs();
        me->capture.monitor.phase = MONITOR_ARMED;
        me->capture.monitor.hits = 0U;
        me->capture.monitor.discardBeforeArm = true;
        me->capture.remaining = me->capture.monitor.groupsPerTrigger;
        me->capture.phase = SENSOR_CAPTURE_READING;
        me->capture.timeValid = false;
        me->capture.sampleSince = now;
        BSP_rs485Stats(&me->capture.tx);
        me->phase = DEVICE_CAPTURE;
        BSP_rs485BlockCommands(false);
    }
    else if (me->bootReport && me->phase == DEVICE_REPLY_ABORT)
    {
        me->phase = DEVICE_FAULT;
    }
    else
    {
        me->bootReport = false;
        SensorDevice_EnterReady(me);
    }
}

/* ---------- V0.4 单轮 FIFO 采集 ---------- */

/** @brief 返回起始丢弃组数，按 ADXL355 一阶高通的名义阶跃响应估算。
 * @details 表按手册的截止频率与 ODR 比值计算，组数为 ceil(ln(1000)/(2*pi*比值))，
 *          对应约 0.1% 残余。用实际 ODR 周期换算等待上限，避免低截止频率阻塞首帧太久。
 * @param config 已校验的当前高通和通信配置。
 * @param periodUs 名义样本周期，单位微秒。
 */
static uint32_t warmupSamples(const SvcDeviceConfig *config, uint32_t periodUs)
{
    static const uint32_t settlingGroups[] = {0U, 446U, 1771U, 7073U, 28468U, 115242U, 461935U};
    if (!config->hpf)
    {
        return 0U;
    }
    uint32_t maxMs = config->baudCode == 0U ? APP_CFG_DEVICE_HPF_WARMUP_SLOW_MS :
                     APP_CFG_DEVICE_HPF_WARMUP_MAX_MS;
    uint32_t maxGroups = maxMs * 1000U / periodUs;
    uint32_t groups = settlingGroups[config->hpf];
    return groups < maxGroups ? groups : maxGroups;
}

/** @brief 根据已校验的主机请求建立本轮采集，并提交 ADXL355 测量配置。
 * @param capture Sensor AO 私有的采集上下文。
 * @param device 本 AO 独占的 ADXL355 驱动实例。
 * @param request 指定总组数与每帧组数，总组数为 0 表示持续采集。
 * @param config 已校验的设备地址、波特率和高通配置。
 * @param mode 已接纳的互斥模式，监听另使用请求中的阈值和轴配置。
 * @param odr ADXL355 采样率档位编码，每降一档，名义采样周期翻倍。
 * @param now 当前时刻，单位毫秒。
 * @return DRV_API_OK 表示配置请求已受理，负值表示失败。采样需等后续事件确认配置读回。
 */
static int SensorCapture_Begin(SensorCapture *capture, DrvAdxl355 *device, const SvcDeviceRequest *request,
                               const SvcDeviceConfig *config, SensorMode mode, uint8_t odr, uint32_t now)
{
    SVC_AccelStream_Begin(&capture->stream, config->address, request->groups);
    capture->phase = SENSOR_CAPTURE_STARTING;
    capture->mode = mode;
    capture->periodUs = 250U << odr;
    capture->remaining = request->total;
    if (mode == SENSOR_MODE_MONITOR)
    {
        capture->monitor = (SensorMonitor){0};
        capture->monitor.axes = request->axes;
        capture->monitor.requiredHits = request->hits ? request->hits : 1U;
        /* 触发样本算第一组，保留名义时刻落在 [触发, 触发 + 时长) 内的样本。 */
        uint64_t durationUs = (uint64_t)request->durationSeconds * 1000000U;
        capture->monitor.groupsPerTrigger = (uint32_t)((durationUs + capture->periodUs - 1U) /
                                                      capture->periodUs);
        /* 与波形换算使用相同灵敏度，向上取整保证原始计数确实达到指定 mg。 */
        uint32_t countsPerG = 256000U >> (device->config.range - 1U);
        capture->monitor.thresholdRaw = (uint32_t)(((uint64_t)request->thresholdMg * countsPerG +
                                                    999U) / 1000U);
    }
    capture->warmupRemaining = warmupSamples(config, capture->periodUs);
    capture->timeValid = false;
    capture->tempValid = false;
    capture->sampleSince = now;
    capture->fifoSince = now;
    capture->txSince = now;
    capture->resetWindowSince = now - APP_CFG_DEVICE_RESET_WINDOW_PERIOD_MS;
    capture->resetWindowHeld = false;
    BSP_rs485Stats(&capture->tx);

    DrvAdxl355Config target = device->config;
    target.odr = odr;
    target.standby = false;
    return DRV_Adxl355_Configure(device, &target);
}

/** @brief 将已组好的帧按顺序交给 BSP，单次循环以发送槽数为上限。
 * @details 串口队列满就返回，把当前帧留在软件队列，等下一个事件继续发送。
 */
static void flushFrames(SensorCapture *capture)
{
    for (unsigned slot = 0; slot < APP_CFG_RS485_TX_SLOTS; ++slot)
    {
        const uint8_t *frame = SVC_AccelStream_Peek(&capture->stream);
        if (!frame || !BSP_rs485CanWrite() ||
            !BSP_rs485Write(frame, SVC_AccelStream_Size(&capture->stream)))
        {
            break;
        }
        SVC_AccelStream_Pop(&capture->stream);
    }
}

/** @brief 用 UART TC、丢弃计数和错误计数检查串口进度，now 为当前毫秒时刻。
 * @return 正常返回 DRV_API_OK，发现新增丢弃或串口错误返回 DRV_API_IO，
 *         队列持续忙且无发送进度超时返回 DRV_API_TIMEOUT。
 */
static int checkTx(SensorCapture *capture, uint32_t now)
{
    BspRs485Stats current;
    BSP_rs485Stats(&current);
    if (current.txDrops != capture->tx.txDrops || current.errors != capture->tx.errors)
    {
        return DRV_API_IO;
    }
    if (current.txFrames != capture->tx.txFrames || BSP_rs485Idle())
    {
        capture->txSince = now;
        capture->tx = current;
    }
    return now - capture->txSince >= APP_CFG_DEVICE_TX_TIMEOUT_MS ? DRV_API_TIMEOUT : DRV_API_OK;
}

/** @brief 按静止基准及选轴判断单组样本，确认触发的当组即进入波形队列。 */
static bool monitorSample(SensorMonitor *monitor, const DrvAccelSample *sample, uint32_t sampleUs)
{
    if (monitor->phase == MONITOR_TRIGGERED)
    {
        return true;
    }
    int32_t raw[] = {sample->x, sample->y, sample->z};
    if (monitor->phase == MONITOR_BASELINE)
    {
        for (unsigned axis = 0; axis < 3U; ++axis)
        {
            monitor->baseline[axis] += raw[axis];
        }
        if (++monitor->baselineGroups == APP_CFG_DEVICE_MONITOR_BASELINE_GROUPS)
        {
            for (unsigned axis = 0; axis < 3U; ++axis)
            {
                monitor->baseline[axis] /= (int32_t)APP_CFG_DEVICE_MONITOR_BASELINE_GROUPS;
            }
            monitor->phase = MONITOR_ACK;
        }
        return false;
    }
    if (monitor->phase != MONITOR_ARMED)
    {
        return false;
    }
    if (monitor->discardBeforeArm)
    {
        if ((int32_t)(sampleUs - monitor->armedUs) < 0)
        {
            return false;
        }
        monitor->discardBeforeArm = false;
    }
    for (unsigned axis = 0; axis < 3U; ++axis)
    {
        int32_t difference = raw[axis] - monitor->baseline[axis];
        uint32_t magnitude = (uint32_t)(difference < 0 ? -difference : difference);
        if ((monitor->axes & (1U << axis)) && magnitude >= monitor->thresholdRaw)
        {
            if (++monitor->hits == monitor->requiredHits)
            {
                monitor->phase = MONITOR_TRIGGERED;
                return true;
            }
            return false;
        }
    }
    monitor->hits = 0U;
    return false;
}

/** @brief 有限问询始终限组数，定时监听仅从确认触发的样本开始扣减。 */
static bool captureIsLimited(const SensorCapture *capture)
{
    return capture->mode == SENSOR_MODE_QUERY ||
           (capture->mode == SENSOR_MODE_MONITOR && capture->monitor.phase == MONITOR_TRIGGERED &&
            capture->remaining != 0U);
}

/** @brief 解码一次非空 FIFO 结果，按时间顺序把 XYZ、缓存温度和时间戳交给组帧服务。
 * @details result 是驱动完成的 FIFO 事务，now 为本次处理的毫秒时刻。首批从 FIFO 数量
 *          快照对应的微秒时刻向前推算最老样本，之后按名义采样周期逐组递增。
 *          起始高通稳定期样本正常排出 FIFO，仅推进时间和采样存活检查，不计入上报组数。
 *          有限采集够数后补齐末帧。问询再请求待机，监听则保持测量并排空 FIFO。
 * @return DRV_API_OK 表示已处理或 FIFO 为空，负值表示对齐、容量或待机请求错误。
 */
static int acceptFifo(SensorCapture *capture, DrvAdxl355 *device,
                       const DrvAdxl355Result *result, uint32_t now)
{
    if (!result->size || capture->phase == SENSOR_CAPTURE_DRAINING)
    {
        return DRV_API_OK;
    }
    uint8_t count = 0U;
    int code = DRV_Adxl355_FifoDecode(result->data, result->size, capture->samples,
                                     APP_CFG_ACCEL_FIFO_FRAMES, &count);
    if (code != DRV_API_OK || !count)
    {
        return DRV_API_FIFO_ALIGN;
    }
    if (!capture->timeValid)
    {
        uint32_t stored = result->fifoEntries / 3U;
        capture->nextUs = result->fifoReadUs - (stored - 1U) * capture->periodUs;
        capture->timeValid = true;
    }
    uint8_t skipped = capture->warmupRemaining < count ? (uint8_t)capture->warmupRemaining : count;
    capture->warmupRemaining -= skipped;
    capture->nextUs += skipped * capture->periodUs;
    capture->sampleSince = now;
    uint8_t valid = count - skipped;
    if (capture->mode == SENSOR_MODE_QUERY && valid > capture->remaining)
    {
        return DRV_API_FIFO_ALIGN;
    }
    for (uint8_t i = 0; i < valid; ++i)
    {
        const DrvAccelSample *sample = &capture->samples[skipped + i];
        uint32_t sampleUs = capture->nextUs;
        capture->nextUs += capture->periodUs;
        if (capture->mode == SENSOR_MODE_MONITOR && !monitorSample(&capture->monitor, sample, sampleUs))
        {
            continue;
        }
        if (!SVC_AccelStream_Append(&capture->stream, sample, device->config.range,
                                    capture->temperature, sampleUs))
        {
            return DRV_API_CAPACITY;
        }
        if (captureIsLimited(capture) && --capture->remaining == 0U)
        {
            /* 忽略同批 FIFO 中多余的样本。监听保持测量，以便完成回包后继续判断。 */
            closeResetWindow(capture);
            if (!SVC_AccelStream_PadLast(&capture->stream))
            {
                return DRV_API_CAPACITY;
            }
            if (capture->mode == SENSOR_MODE_MONITOR)
            {
                capture->phase = SENSOR_CAPTURE_DRAINING;
                return DRV_API_OK;
            }
            capture->phase = SENSOR_CAPTURE_STOPPING;
            return DRV_Adxl355_SetPower(device, true, true, true);
        }
        /* 一批可能有 32 组，每组一帧时也要尽早利用 UART 槽。 */
        flushFrames(capture);
    }
    return DRV_API_OK;
}

/** @brief 按当前毫秒时刻安排下一笔异步 SPI 请求，驱动空闲时才登记。
 * @details 首次先取温度供波形填充。后续仅在 FIFO 未到请求时机时刷新温度，优先排走样本。
 *          有限采集按待丢弃组数和剩余有效组数限制 FIFO 读取量，以精确停止在请求总数。
 * @return DRV_API_OK 表示登记成功或无需登记，负值为驱动拒绝请求的原因。
 */
static int schedule(SensorCapture *capture, DrvAdxl355 *device, uint32_t now)
{
    if (device->api.op || device->pending)
    {
        return DRV_API_OK;
    }
    if (!capture->tempValid ||
        (now - capture->tempSince >= APP_CFG_STREAM_TEMP_PERIOD_MS &&
         now - capture->fifoSince < APP_CFG_STREAM_FIFO_PERIOD_MS))
    {
        capture->tempSince = now;
        return DRV_Adxl355_ReadTemperature(device);
    }
    if (now - capture->fifoSince >= APP_CFG_STREAM_FIFO_PERIOD_MS)
    {
        uint8_t count = APP_CFG_ACCEL_FIFO_FRAMES;
        if (captureIsLimited(capture) && capture->remaining < count &&
            capture->warmupRemaining < count - capture->remaining)
        {
            count = (uint8_t)(capture->remaining + capture->warmupRemaining);
        }
        capture->fifoSince = now;
        return DRV_Adxl355_ReadFifo(device, count);
    }
    return DRV_API_OK;
}

/** @brief 消费驱动的一次完成结果，用 result 作暂存区，now 为当前毫秒时刻。
 * @details 测量配置验证成功后允许读样，待机验证成功后允许排空。读样期间的温度结果
 *          四舍五入缓存为 0.1℃，FIFO 结果交给 acceptFifo()。
 * @return DRV_API_OK 表示处理成功，负值由主会话用于故障恢复。
 */
static int acceptResult(SensorCapture *capture, DrvAdxl355 *device,
                        DrvAdxl355Result *result, uint32_t now)
{
    if (!DRV_Adxl355_TakeResult(device, result))
    {
        return DRV_API_NOT_READY;
    }
    if (result->code != DRV_API_OK)
    {
        return result->code;
    }
    if (capture->phase == SENSOR_CAPTURE_STARTING)
    {
        capture->phase = SENSOR_CAPTURE_READING;
        capture->sampleSince = now;
        return DRV_API_OK;
    }
    if (capture->phase == SENSOR_CAPTURE_STOPPING)
    {
        capture->phase = SENSOR_CAPTURE_DRAINING;
        return DRV_API_OK;
    }
    if (result->operation == DRV_OP_TEMPERATURE)
    {
        uint16_t raw = (uint16_t)(((uint16_t)result->data[0] << 8) | result->data[1]);
        int32_t milliC = DRV_Adxl355_TemperatureMilliC(raw);
        capture->temperature = (int16_t)((milliC + (milliC < 0 ? -50 : 50)) / 100);
        capture->tempValid = true;
        return DRV_API_OK;
    }
    return acceptFifo(capture, device, result, now);
}

/** @brief 消费一次事件，推进驱动、样本组帧和发送收尾。
 * @param capture 本轮采集上下文，跨事件保存计数、时间锚点和发送进度。
 * @param device 本 AO 独占的 ADXL355 驱动实例。
 * @param result 可跨事件复用的驱动结果暂存区。
 * @param now 当前时刻，单位毫秒。
 * @return 0 继续，1 末帧已发完，负值中止并恢复。
 */
static int SensorCapture_Step(SensorCapture *capture, DrvAdxl355 *device, DrvAdxl355Result *result,
                              uint32_t now)
{
    int status = checkTx(capture, now);
    if (status < 0)
    {
        return status;
    }
    int step = DRV_Adxl355_Step(device, now);
    if (step < 0)
    {
        return DRV_API_IO;
    }
    if (device->api.done)
    {
        status = acceptResult(capture, device, result, now);
        if (status < 0)
        {
            return status;
        }
    }
    if (capture->phase == SENSOR_CAPTURE_READING)
    {
        if (capture->mode == SENSOR_MODE_MONITOR && capture->monitor.phase == MONITOR_ACK)
        {
            return 0;
        }
        if (now - capture->sampleSince >= APP_CFG_DEVICE_SAMPLE_TIMEOUT_MS)
        {
            return DRV_API_TIMEOUT;
        }
        status = schedule(capture, device, now);
        if (status < 0)
        {
            return status;
        }
    }
    if (capture->phase != SENSOR_CAPTURE_STOPPING)
    {
        flushFrames(capture);
    }
    if (capture->phase == SENSOR_CAPTURE_DRAINING)
    {
        if (!capture->stream.count)
        {
            /* 等 UART 最后一个停止位及在途 SPI 完成，再发送本轮完成状态。 */
            if (BSP_rs485Idle() && BSP_rs485WireIdle() && !device->api.op && !device->pending)
            {
                return 1;
            }
            BSP_rs485ReceiveAfterTx();
        }
        if (capture->mode == SENSOR_MODE_MONITOR)
        {
            /* 等串口发完期间继续排走 FIFO，避免高速采样覆盖。 */
            status = schedule(capture, device, now);
            if (status < 0)
            {
                return status;
            }
        }
    }
    if (device->api.op && !device->pending)
    {
        (void)DRV_Adxl355_Step(device, now);
    }
    return 0;
}

#elif APP_CFG_ACCEL_STREAM_ENABLE
#include "svc_accel_stream.h"
#include <string.h>

/* ---------- 旧模式：上电自动高速上报 ---------- */

/* 驱动就绪即自动请求温度和 FIFO。升级暂停由 Node 发事件，RS485 AO 负责排空已接手的帧。 */
typedef struct
{
    QActive super; /**< QP基类，首成员。 */
    QTimeEvt timer; /**< 10ms后备事件，硬件通知负责及时推进。 */
    DrvAdxl355 device; /**< Sensor独占的器件事务。 */
    DrvAdxl355Result result; /**< 避免将288字节结果及解码数组同时压入共享栈。 */
    DrvAccelSample samples[APP_CFG_ACCEL_FIFO_FRAMES]; /**< 每次至多32组，不取最新值覆盖历史。 */
    SvcAccelStream stream; /**< 完整帧背压缓存，由本AO独占。 */
    uint32_t fifoSince; /**< 最近FIFO请求起点，单位ms。 */
    uint32_t temperatureSince; /**< 最近温度请求起点，单位ms。 */
    uint32_t progressSince; /**< 最近收到非空FIFO的时间，用于停采检测。 */
    uint32_t reportSince; /**< 低频USART1统计节流起点。 */
    uint32_t failureSince; /**< 故障恢复等待起点。 */
    uint32_t nextSampleUs; /**< 从首批数量快照重建的下一名义采样时刻。 */
    uint32_t received; /**< 已接收的完整XYZ组数。 */
    uint32_t sent; /**< 已复制给UART队列的协议帧数。 */
    uint32_t fifoErrors; /**< FIFO覆盖/对齐/器件读取错误次数，不能推断精确丢样数。 */
    int16_t temperature; /**< 缓存温度，单位0.1℃，不伪装成逐加速度样本同步测温。 */
    bool temperatureValid; /**< 首次有效温度取得前不输出二进制样本。 */
    bool timelineValid; /**< 无覆盖/断流时名义时间连续，每组加500us。 */
    bool recovering; /**< 严重错误后有界等待，保留驱动影子基线再重初始化。 */
    bool paused; /**< 升级收尾期间不再采集或入队。 */
} SensorStream;

static SensorStream l_sensor;
QActive *const AO_Sensor = &l_sensor.super;

/** @brief 每次至多入队4帧；UART满时保留软件槽，不忙等、不把背压重试计为丢帧。 */
static void Sensor_flush(SensorStream *me)
{
    for (unsigned i = 0; i < APP_CFG_RS485_TX_SLOTS; ++i)
    {
        const uint8_t *packet = SVC_AccelStream_Peek(&me->stream);
        if (!packet || !BSP_rs485CanWrite())
        {
            break;
        }
        if (!BSP_rs485Write(packet, APP_CFG_STREAM_PACKET_BYTES))
        {
            break;
        }
        SVC_AccelStream_Pop(&me->stream);
        ++me->sent;
        Rs485_readySink();
    }
}

/** @brief 记录断流原因，丢弃未成帧样本并清除时间锚点。
 * @details reason 是本次 FIFO 或驱动错误码。驱动失去就绪状态时，从 now（毫秒）开始
 *          等待重试，恢复后重取温度。诊断经 USART1 输出，USART2 继续承载二进制帧。
 */
static void Sensor_break(SensorStream *me, uint32_t now, int reason)
{
    ++me->fifoErrors;
    me->timelineValid = false;
    SVC_AccelStream_Break(&me->stream);
    if (!me->device.ready)
    {
        me->recovering = true;
        me->failureSince = now;
        me->temperatureValid = false;
    }
    LOG_E("stream: discontinuity code=%d count=%lu", reason, (unsigned long)me->fifoErrors);
}

/** @brief 消费一次FIFO完整结果；异常段不输出，时间仅按已知完整样本顺序推算。 */
static void Sensor_acceptFifo(SensorStream *me, uint32_t now)
{
    DrvAdxl355Result *result = &me->result;
    if (result->code != DRV_API_OK)
    {
        Sensor_break(me, now, result->code);
        return;
    }
    if (!result->size)
    {
        return;
    }
    uint8_t count = 0;
    int code = DRV_Adxl355_FifoDecode(result->data, result->size, me->samples,
                                     APP_CFG_ACCEL_FIFO_FRAMES, &count);
    if (code != DRV_API_OK || !count || !me->temperatureValid)
    {
        Sensor_break(me, now, code != DRV_API_OK ? code : DRV_API_NOT_READY);
        return;
    }
    if (!me->timelineValid)
    {
        /* 芯片无硬件时间戳：以数量快照的主机时刻减去FIFO中旧样本间隔作首批锚点。
         * 后续按名义2000Hz递增；包含SPI/调度及器件内部振荡器误差，不冒充DRDY锁存。 */
        uint32_t stored = result->fifoEntries / 3U;
        me->nextSampleUs = result->fifoReadUs - (stored - 1U) * APP_CFG_STREAM_SAMPLE_PERIOD_US;
        me->timelineValid = true;
    }
    for (uint8_t i = 0; i < count; ++i)
    {
        (void)SVC_AccelStream_Append(&me->stream, &me->samples[i], me->device.config.range,
                                   me->temperature, me->nextSampleUs);
        me->nextSampleUs += APP_CFG_STREAM_SAMPLE_PERIOD_US;
        ++me->received;
    }
    me->progressSince = now;
}

/** @brief 处理温度/FIFO完成结果；温度按10Hz刷新，重复填入各样本字段。 */
static void Sensor_acceptResult(SensorStream *me, uint32_t now)
{
    if (!DRV_Adxl355_TakeResult(&me->device, &me->result))
    {
        return;
    }
    if (me->result.operation == DRV_OP_FIFO)
    {
        Sensor_acceptFifo(me, now);
    }
    else if (me->result.operation == DRV_OP_TEMPERATURE && me->result.code == DRV_API_OK)
    {
        uint16_t raw = (uint16_t)(((uint16_t)me->result.data[0] << 8) | me->result.data[1]);
        int32_t milliC = DRV_Adxl355_TemperatureMilliC(raw);
        me->temperature = (int16_t)((milliC + (milliC < 0 ? -50 : 50)) / 100);
        me->temperatureValid = true;
    }
    else if (me->result.code != DRV_API_OK)
    {
        Sensor_break(me, now, me->result.code);
    }
}

/** @brief 在没有在途请求时安排温度或FIFO；每次只接受一个请求，DMA由下一步推进。 */
static void Sensor_schedule(SensorStream *me, uint32_t now)
{
    if (!me->device.ready || me->device.api.op || me->device.pending || me->device.api.done)
    {
        return;
    }
    if (!me->temperatureValid ||
        (now - me->temperatureSince >= APP_CFG_STREAM_TEMP_PERIOD_MS &&
         now - me->fifoSince < APP_CFG_STREAM_FIFO_PERIOD_MS))
    {
        if (DRV_Adxl355_ReadTemperature(&me->device) == DRV_API_OK)
        {
            me->temperatureSince = now;
        }
    }
    else if (now - me->fifoSince >= APP_CFG_STREAM_FIFO_PERIOD_MS)
    {
        if (DRV_Adxl355_ReadFifo(&me->device, APP_CFG_ACCEL_FIFO_FRAMES) == DRV_API_OK)
        {
            me->fifoSince = now;
        }
    }
    /* 请求入口只登记参数；立即单步发起事务，不能等下个10ms tick才启动DMA。 */
    if (me->device.api.op)
    {
        (void)DRV_Adxl355_Step(&me->device, now);
    }
}

/** @brief 在一次事件中推进驱动、排队帧及周期统计。
 * @details 若长时间收不到非空 FIFO，取消在途 SPI 并安排重新初始化。先后两次尝试交帧，
 *          分别利用处理事件前已释放的发送槽和本事件新生成的帧。发送队列满时让出 CPU。
 */
static void Sensor_process(SensorStream *me)
{
    l_pending = false;
    if (me->paused)
    {
        return;
    }
    uint32_t now = BSP_uptimeMs();
    Sensor_flush(me);
    if (me->recovering)
    {
        if (now - me->failureSince < APP_CFG_ACCEL_RETRY_MS)
        {
            return;
        }
        me->recovering = false;
        DRV_Adxl355_Reinitialize(&me->device, now);
    }
    int result = DRV_Adxl355_Step(&me->device, now);
    if (result == 2)
    {
        me->progressSince = now;
        me->fifoSince = now;
        LOG_I("stream: ready odr=2000 hpf=1.24168Hz uart2=460800 packet=77");
    }
    else if (result == 3)
    {
        Sensor_acceptResult(me, now);
    }
    else if (result < 0)
    {
        Sensor_break(me, now, me->device.fault);
    }
    if (me->device.ready && now - me->progressSince >= APP_CFG_ACCEL_STALE_MS)
    {
        BSP_spiCancel();
        me->recovering = true;
        me->failureSince = now;
        me->temperatureValid = false;
        Sensor_break(me, now, DRV_ACCEL_STALE);
    }
    if (!me->recovering)
    {
        Sensor_schedule(me, now);
    }
    Sensor_flush(me);
    if (now - me->reportSince >= APP_CFG_STREAM_REPORT_MS)
    {
        me->reportSince = now;
        LOG_I("stream: samples=%lu packets=%lu fifoerr=%lu sampledrop=%lu queued=%u",
              (unsigned long)me->received, (unsigned long)me->sent,
              (unsigned long)me->fifoErrors, (unsigned long)me->stream.dropped,
              (unsigned)me->stream.count);
    }
}

/** @brief 高速运行态：10ms后备及硬件事件推进；升级暂停时取消采集并明确丢弃软件待发。 */
static QState Sensor_running(SensorStream *const me, QEvt const *const e)
{
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->timer, 1U, 1U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->timer);
        return Q_HANDLED();
    case SENSOR_PAUSE_SIG:
        me->paused = true;
        BSP_spiCancel();
        SVC_AccelStream_Clear(&me->stream);
        me->timelineValid = false;
        return Q_HANDLED();
    case SENSOR_RESUME_SIG:
        me->paused = false;
        me->recovering = false;
        me->temperatureValid = false;
        DRV_Adxl355_Reinitialize(&me->device, BSP_uptimeMs());
        return Q_HANDLED();
    case SENSOR_SPI_SIG:
    case SENSOR_TICK_SIG:
        Sensor_process(me);
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief 装配初始转换，进入事件驱动运行态，不在构造阶段等待传感器。 */
static QState Sensor_initial(SensorStream *const me, void const *const par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&Sensor_running);
}

/** @brief 构造唯一Sensor实例；只登记驱动初始化，优先级及队列仍由app.c直接装配。 */
void Sensor_ctor(void)
{
    /* 本机测试允许重复模拟复位；实际每次上电由C运行库清零静态实例。 */
    memset(&l_sensor, 0, sizeof(l_sensor));
    l_pending = false;
    QActive_ctor(AO_Sensor, Q_STATE_CAST(&Sensor_initial));
    QTimeEvt_ctorX(&l_sensor.timer, AO_Sensor, SENSOR_TICK_SIG, 0U);
    SVC_AccelStream_Init(&l_sensor.stream);
    DRV_Adxl355_Init(&l_sensor.device, BSP_uptimeMs());
    DRV_Adxl355_AutoRead(&l_sensor.device, false);
}

#else
#include "svc_accel_format.h"
#include <stdio.h>

/* ---------- 旧模式：低速 ASCII 验证 ---------- */

/* 驱动按 DRDY 更新最新 XYZ，打印窗口只输出期间取得的新值，供低速接线和量程验证。 */
typedef struct
{
    QActive super; /**< QP基类，必须为首成员。 */
    QTimeEvt timer; /**< 10ms驱动超时及丢通知后备事件。 */
    DrvAdxl355 device; /**< 仅Sensor拥有的ADXL355驱动实例。 */
    uint32_t sequence; /**< 已输出样本序号。 */
    uint32_t lastPrinted; /**< 上次输出时间，单位ms，独立于ODR。 */
    uint32_t txDrops; /**< USART2队列拥塞丢弃的整行数。 */
    bool paused; /**< 升级收尾期间停止发起传感器事务。 */
    bool hasFreshSample; /**< 打印周期内取得过新样本，禁止重复输出旧值。 */
} Sensor;
static Sensor l_sensor;
QActive *const AO_Sensor = &l_sensor.super;

/** @brief 把size字节完整ASCII行复制进USART2发送队列；队列满计数告警，不阻塞。 */
static void Sensor_sendLine(Sensor *me, const char *line, size_t size)
{
    if (!size)
    {
        return;
    }
    if (BSP_rs485Write((const uint8_t *)line, (uint16_t)size))
    {
        Rs485_readySink();
    }
    else
    {
        ++me->txDrops;
        LOG_W("adxl355: uart2 drop=%lu", (unsigned long)me->txDrops);
    }
}

/** @brief 按硬件通知或定时事件推进驱动，输出就绪、错误或最新样本的 ASCII 行。
 * @details 31.25 Hz 采样与 10 Hz 打印各自计时。驱动完成采样才置新样本标志，
 *          打印后清除，防止无新数据的窗口反复报告同一个值。
 */
static void Sensor_process(Sensor *me)
{
    l_pending = false;
    if (me->paused)
    {
        return;
    }
    uint32_t now = BSP_uptimeMs();
    int result = DRV_Adxl355_Step(&me->device, now);
    char line[APP_CFG_ACCEL_LINE_SIZE];
    int written;
    if (result == 2)
    {
        me->hasFreshSample = false;
        LOG_I("adxl355: ready id=AD,1D,ED rev=%u", (unsigned)me->device.ids[3]);
        written = snprintf(line, sizeof(line),
                           "ADXL355 READY id=AD,1D,ED rev=%u range=%ug odr_code=%u\r\n",
                           (unsigned)me->device.ids[3], 1U << me->device.config.range,
                           (unsigned)me->device.config.odr);
        if (written > 0 && (size_t)written < sizeof(line))
        {
            Sensor_sendLine(me, line, (size_t)written);
        }
    }
    else if (result < 0)
    {
        me->hasFreshSample = false;
        LOG_E("adxl355: error=%u id=%02X,%02X,%02X", (unsigned)me->device.fault, me->device.ids[0],
              me->device.ids[1], me->device.ids[2]);
        written = snprintf(line, sizeof(line), "ADXL355 ERROR code=%u id=%02X,%02X,%02X\r\n",
                           (unsigned)me->device.fault, me->device.ids[0], me->device.ids[1],
                           me->device.ids[2]);
        if (written > 0 && (size_t)written < sizeof(line))
        {
            Sensor_sendLine(me, line, (size_t)written);
        }
    }
    else if (result == 1)
    {
        me->hasFreshSample = true;
    }
    /* 打印时基独立于31.25Hz采样相位；只输出期间取得过的新样本。 */
    if (me->hasFreshSample && now - me->lastPrinted >= APP_CFG_ACCEL_PRINT_MS)
    {
        me->lastPrinted = now;
        ++me->sequence;
        me->hasFreshSample = false;
        Sensor_sendLine(me, line,
                        SVC_Accel_FormatRange(line, sizeof(line), &me->device.sample, me->sequence,
                                              me->device.config.range));
    }
}

/** @brief 采样运行态：事件推进DMA；暂停取消事务，恢复重新走器件初始化。 */
static QState Sensor_running(Sensor *const me, QEvt const *const e)
{
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->timer, 1U, 1U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->timer);
        return Q_HANDLED();
    case SENSOR_PAUSE_SIG:
        me->paused = true;
        me->hasFreshSample = false;
        BSP_spiCancel();
        return Q_HANDLED();
    case SENSOR_RESUME_SIG:
        me->hasFreshSample = false;
        me->paused = false;
        DRV_Adxl355_Init(&me->device, BSP_uptimeMs());
        return Q_HANDLED();
    case SENSOR_SPI_SIG:
    case SENSOR_TICK_SIG:
        Sensor_process(me);
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief 初始转换到采样运行态，由入口装载10ms后备事件。 */
static QState Sensor_initial(Sensor *const me, void const *const par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&Sensor_running);
}

/** @brief 构造Sensor及时间事件，建立驱动实例，等待后续事件推进初始化。 */
void Sensor_ctor(void)
{
    QActive_ctor(AO_Sensor, Q_STATE_CAST(&Sensor_initial));
    QTimeEvt_ctorX(&l_sensor.timer, AO_Sensor, SENSOR_TICK_SIG, 0U);
    l_sensor.txDrops = 0;
    l_sensor.lastPrinted = 0;
    l_sensor.sequence = 0;
    l_pending = false;
    l_sensor.hasFreshSample = false;
    l_sensor.paused = false;
    DRV_Adxl355_Init(&l_sensor.device, BSP_uptimeMs());
}

#endif /* Sensor 模式选择 */
#endif /* ADXL355 采样 */
