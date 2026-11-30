/** @file sensor_scl3300.c
 * @brief SCL3300 协议会话：03 10/11/12/13/14、TIM2 采样、整机低通、RS485 收发。
 * @details 本模式下 USART2 归本 AO 独占（不构造 Rs485 AO）：
 *          接收走 SENSOR_RX_SIG + BSP_rs485Read，发送走 BSP_rs485Write + Poll。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE
#include "actors.h"
#include "app_signals.h"
#include "bsp.h"
#include "drv_scl3300.h"
#include "sensor_scl3300_config.h"
#include "sensor_scl3300_monitor.h"
#include "svc_device_protocol.h"
#include "svc_lp_filter.h"
#include "svc_log.h"
#include <string.h>

#define SENSOR_GROUP_MAX 13U /**< 每帧最多 13 组。 */

typedef struct
{
    QActive super; /**< QP 基类。 */
    QTimeEvt timer; /**< 10 ms 后备节拍。 */
    DrvScl3300 device; /**< 驱动实例。 */
    SclConfig settings; /**< 当前生效配置与持久化事务。 */
    SvcDeviceRequest request; /**< 在途采集请求。 */
    SvcLpFilter lp; /**< 整机低通。 */
    SclMonitor monitor; /**< 本次监听会话的基准和触发状态。 */
    SvcDeviceSample group[SENSOR_GROUP_MAX]; /**< 组帧缓冲。 */
    BspFrame frame; /**< 接收段副本。 */
    uint8_t tx[APP_CFG_SCL3300_TX_FRAME_SIZE]; /**< 发送组帧缓冲。 */
    uint8_t groupCount; /**< 当前组内样本数。 */
    uint8_t lastFault; /**< 上次报告的故障码。 */
    uint32_t sampleCount; /**< 本轮已采样本数。 */
    uint32_t frameSent; /**< 本轮已发帧数。 */
    uint32_t drops; /**< 发送入队失败次数。 */
    uint32_t misses; /**< 时基到达但驱动未接单的次数。 */
    uint32_t samplePostBase; /**< 本轮启动前 TIM2 投递失败累计值。 */
    uint32_t rateCount; /**< 本统计窗口样本数。 */
    uint32_t rateSince; /**< 统计窗口起点。 */
    uint32_t errorSince; /**< 错误限流。 */
    uint32_t monitorTxDrops; /**< 本轮监听上报起点的串口丢帧累计值。 */
    bool capturing; /**< 是否在采集。 */
    bool infoSent; /**< 上电信息帧是否已发。 */
    bool paused; /**< 升级排空。 */
    bool ready; /**< 初始化完成。 */
} Sensor;

static Sensor l_sensor;
static volatile uint32_t l_samplePostFailures;
QActive *const AO_Sensor = &l_sensor.super;

/** @brief SPI DMA 完成通知：只投事件。 */
void Sensor_spiSink(void)
{
    static const QEvt event = {(QSignal)SENSOR_SPI_SIG, 0U, 0U};
    (void)QACTIVE_POST_X(AO_Sensor, &event, 0U, (void *)0);
}

/** @brief TIM2 采样时基通知：投递事件并记录队列溢出。 */
void Sensor_sampleSink(void)
{
    static const QEvt event = {(QSignal)SENSOR_SAMPLE_SIG, 0U, 0U};
    if (!QACTIVE_POST_X(AO_Sensor, &event, 0U, (void *)0))
    {
        ++l_samplePostFailures;
    }
}

/** @brief RS485 收/发通知：只投事件。 */
void Sensor_rxSink(void)
{
    static const QEvt event = {(QSignal)SENSOR_RX_SIG, 0U, 0U};
    (void)QACTIVE_POST_X(AO_Sensor, &event, 0U, (void *)0);
}

/** @brief 把 int32 工程量压到 int16 上报范围。 */
static int16_t clampI16(int32_t value)
{
    if (value > 32767)
    {
        return 32767;
    }
    if (value < -32768)
    {
        return -32768;
    }
    return (int16_t)value;
}

/** @brief 写入一段并立即推进发送；入队失败计数。 */
static bool sendBytes(Sensor *me, const uint8_t *data, uint16_t size)
{
    if (size == 0U)
    {
        return false;
    }
    bool queued = BSP_rs485Write(data, size);
    if (!queued)
    {
        ++me->drops;
    }
    BSP_rs485Poll();
    return queued;
}

/** @brief 发 03 12 错误帧。 */
static void sendError(Sensor *me, uint8_t code, uint16_t limit)
{
    uint16_t size = SVC_Device_BuildError(me->tx, me->settings.current.address, code, limit);
    sendBytes(me, me->tx, size);
}

/** @brief 发 03 13 状态帧。 */
static bool sendStatus(Sensor *me, uint8_t status)
{
    uint16_t size = SVC_Device_BuildStatus(me->tx, me->settings.current.address, status);
    return sendBytes(me, me->tx, size);
}

/** @brief 只报告故障码变化，走 USART1 日志，不占 RS485 总线。 */
static void reportFault(Sensor *me, uint32_t now, int code)
{
    uint8_t magnitude = (uint8_t)((code < 0) ? -code : 0);
    if ((magnitude == 0U) || (magnitude == me->lastFault) ||
        ((uint32_t)(now - me->errorSince) < APP_CFG_SCL3300_RECOVERY_DELAY_MS))
    {
        return;
    }
    me->lastFault = magnitude;
    me->errorSince = now;
    LOG_W("scl3300: fault=%d", code);
}

/** @brief 停止采集：停时基、丢弃未成帧样本。 */
static void stopCapture(Sensor *me)
{
    BSP_sampleTimerStop();
    BSP_rs485SetStopWindows(false);
    me->capturing = false;
    me->groupCount = 0U;
}

/** @brief 取消本轮待发数据，保留在途帧，发完结束状态后再开放接收。 */
static void endCapture(Sensor *me, uint8_t status)
{
    stopCapture(me);
    BSP_rs485BlockCommands(true);
    BSP_rs485DiscardQueuedTx();
    (void)sendStatus(me, status);
    BSP_rs485ReceiveAfterTx();
}

/** @brief 把当前组打成 03 11 发出。 */
static bool sendGroup(Sensor *me, uint8_t count)
{
    uint16_t size = SVC_Device_BuildData(me->tx, &me->settings.current, &me->request, me->group, count);
    if (size == 0U)
    {
        ++me->drops;
        return false;
    }
    if (sendBytes(me, me->tx, size))
    {
        ++me->frameSent;
        return true;
    }
    return false;
}

/** @brief 一组样本到达：低通、组帧、按需发送与收尾。 */
static void onSample(Sensor *me, const DrvScl3300Sample *sample)
{
    int16_t angle[3];

    SVC_Lp_Apply(&me->lp, sample->angleCdeg, angle);
    SvcDeviceSample *out = &me->group[me->groupCount];
    out->angle[0] = angle[0];
    out->angle[1] = angle[1];
    out->angle[2] = angle[2];
    /* NOTE (单位)：驱动按 mg 输出，协议要求 0.1 mg，必须乘 10；否则静态 1 g 只报 994。 */
    out->acc[0] = clampI16(sample->accMg[0] * 10);
    out->acc[1] = clampI16(sample->accMg[1] * 10);
    out->acc[2] = clampI16(sample->accMg[2] * 10);
    out->temp = clampI16(sample->tempCc);
    out->us = sample->us;
    ++me->rateCount;

    bool monitoring = (me->request.mode == 2U);
    if (monitoring)
    {
        SclMonitorAction action = SensorSclMonitor_sample(&me->monitor, &me->request, out);
        if (action == SCL_MONITOR_NOTIFY_ARMED && !sendStatus(me, 0U))
        {
            endCapture(me, 3U);
            return;
        }
        if (action != SCL_MONITOR_EMIT)
        {
            return;
        }
        if (me->sampleCount == 0U)
        {
            BspRs485Stats stats;
            BSP_rs485Stats(&stats);
            me->monitorTxDrops = stats.txDrops;
        }
    }
    ++me->groupCount;
    ++me->sampleCount;

    bool full = (me->groupCount >= me->request.groups);
    bool done = (me->request.total != 0U) && (me->sampleCount >= me->request.total);
    if (done)
    {
        if (!monitoring)
        {
            /* 问询回待命前，屏蔽提前到达的命令。监听仍处于会话中。 */
            BSP_rs485BlockCommands(true);
        }
        if (!full)
        {
            /* 每帧组数固定。补零占用发送槽位，实测样本计数已经在上面完成。 */
            size_t padding = (me->request.groups - me->groupCount) * sizeof(me->group[0]);
            (void)memset(&me->group[me->groupCount], 0, padding);
            me->groupCount = me->request.groups;
        }
    }
    if (full || done)
    {
        bool queued = sendGroup(me, me->groupCount);
        me->groupCount = 0U;
        if (!queued)
        {
            endCapture(me, 3U);
            return;
        }
    }
    if (done)
    {
        if (monitoring)
        {
            me->monitor.phase = SCL_MONITOR_DRAINING;
        }
        else
        {
            /* 问询采满后停 TIM2，末帧 TC 再接收命令。 */
            stopCapture(me);
            BSP_rs485ReceiveAfterTx();
        }
    }
}

/** @brief 监听末帧发完才回 01，保留基准并等信号回到阈值以下。 */
static void finishMonitorReport(Sensor *me)
{
    if (!me->capturing || (me->request.mode != 2U) ||
        (me->monitor.phase != SCL_MONITOR_DRAINING) || !BSP_rs485Idle())
    {
        return;
    }
    BspRs485Stats stats;
    BSP_rs485Stats(&stats);
    if ((stats.txDrops != me->monitorTxDrops) || !sendStatus(me, 1U))
    {
        endCapture(me, 3U);
        return;
    }
    me->sampleCount = 0U;
    me->monitor.phase = SCL_MONITOR_RELEASE;
}

/** @brief 受理一次采集请求：配低通、起时基。返回 0 或错误码。 */
static uint8_t beginCapture(Sensor *me, const SvcDeviceRequest *request)
{
    if (!SVC_Lp_Configure(&me->lp, me->settings.current.lpCode, me->settings.current.modeCode,
                          request->hz))
    {
        return 4U;
    }
    me->request = *request;
    if (request->mode == 2U)
    {
        SensorSclMonitor_reset(&me->monitor);
    }
    me->groupCount = 0U;
    me->sampleCount = 0U;
    me->frameSent = 0U;
    me->drops = 0U;
    me->misses = 0U;
    me->samplePostBase = l_samplePostFailures;
    me->rateCount = 0U;
    me->rateSince = BSP_uptimeMs();
    me->capturing = true;
    if (!BSP_sampleTimerStart(request->hz))
    {
        me->capturing = false;
        return 3U;
    }
    BSP_rs485SetStopWindows(true);
    return 0U;
}

/** @brief 处理 03 10。 */
static void handleStart(Sensor *me, const SvcDeviceRequest *request)
{
    uint16_t limit = 0U;
    uint8_t error;

    if (me->capturing)
    {
        return; /* 采集中只认停止命令。 */
    }
    error = SVC_Device_Check(request, me->settings.current.baudCode,
                            me->settings.current.lpCode, &limit);
    if (error == 0U)
    {
        error = DRV_Scl3300_Ready(&me->device) ? beginCapture(me, request) : 3U;
    }
    if (error != 0U)
    {
        sendError(me, error, limit);
    }
}

/** @brief 处理 03 14：停止并回状态 02。 */
static void handleStop(Sensor *me)
{
    if (me->capturing)
    {
        endCapture(me, 2U);
    }
    else
    {
        (void)sendStatus(me, 2U);
    }
}

/** @brief 将 RS485 接收段按单条请求解析，根据采集状态分发给对应处理函数。 */
static void handleFrame(Sensor *me)
{
    if (me->settings.phase != SCL_CONFIG_IDLE)
    {
        return;
    }
    SvcDeviceRequest request;
    uint16_t reg = 0U;
    uint16_t value = 0U;
    uint8_t newAddress = 0U;

    /* 解析器校验 CRC 并识别命令，只填入该命令对应的输出参数。 */
    (void)memset(&request, 0, sizeof(request));
    SvcDeviceCommand command = SVC_Device_Parse(me->frame.data, me->frame.size,
                                                me->settings.current.address, &request, &reg, &value,
                                                &newAddress);
    /* 按手册 5.5，采集会话期间只接受停止请求，其他请求直接忽略。 */
    if (me->capturing && (command != SVC_CMD_STOP))
    {
        return;
    }
    switch (command)
    {
    case SVC_CMD_DISCOVER:
        /* 主机尚未知设备地址，将本机地址写入发现回复的偏移 4。 */
        sendBytes(me, me->tx, SVC_Device_BuildDiscovery(me->tx, me->settings.current.address));
        break;
    case SVC_CMD_INFO:
        /* 回复 43 信息帧，报告当前地址、波特率、测量模式和低通档位。 */
        sendBytes(me, me->tx, SVC_Device_BuildInfo(me->tx, &me->settings.current));
        break;
    case SVC_CMD_SET_ADDRESS:
        SensorSclConfig_request(&me->settings, &me->device, command, 0U, newAddress,
                                me->frame.data, BSP_uptimeMs());
        break;
    case SVC_CMD_WRITE:
        SensorSclConfig_request(&me->settings, &me->device, command, reg, value,
                                me->frame.data, BSP_uptimeMs());
        break;
    case SVC_CMD_START:
        /* 03 10 解出的参数还需通过会话、带宽及低通检查，之后才启动 TIM2。 */
        handleStart(me, &request);
        break;
    case SVC_CMD_BAD_START:
        /* 本机地址与 CRC 正确，待命时回报采集请求长度错误。 */
        sendError(me, 2U, 0U);
        break;
    case SVC_CMD_STOP:
        /* 03 14 停止采样，清除未成帧的样本并回复 03 13 状态 02。 */
        handleStop(me);
        break;
    default:
        /* 无法识别或校验失败的请求静默丢弃。 */
        break;
    }
}

/** @brief 每次最多读 4 个完整段，避免长时间占用 AO。 */
static void readFrames(Sensor *me)
{
    /* TC 通知和新收到的命令可能同时到达，先结束已发完的配置事务。 */
    SensorSclConfig_step(&me->settings, &me->device, BSP_uptimeMs());
    uint8_t budget = 4U;
    while ((budget-- > 0U) && BSP_rs485Read(&me->frame))
    {
        handleFrame(me);
    }
    BSP_rs485Poll();
    finishMonitorReport(me);
}

/** @brief 推进 SPI 状态机并消费结果。 */
static void driveSensor(Sensor *me, uint32_t now)
{
    if (me->paused)
    {
        return;
    }
    int step = DRV_Scl3300_Step(&me->device, now);
    if (step == 3)
    {
        DrvScl3300Result result;
        if (DRV_Scl3300_TakeResult(&me->device, &result))
        {
            if (result.operation == DRV_SCL_OP_SAMPLE)
            {
                if ((result.code == DRV_SCL_OK) && me->capturing)
                {
                    onSample(me, &result.sample);
                }
                else if (result.code != DRV_SCL_OK)
                {
                    reportFault(me, now, result.code);
                    if (me->capturing)
                    {
                        endCapture(me, 3U);
                    }
                }
            }
            else if (result.operation == DRV_SCL_OP_MODE)
            {
                SensorSclConfig_modeResult(&me->settings, &me->device, &result, now);
            }
        }
    }
    else if (step == 2)
    {
        me->ready = true;
        LOG_I("scl3300: ready mode=%u lp=%u gap=%uus max=%uHz",
              (unsigned)me->settings.current.modeCode, (unsigned)me->settings.current.lpCode,
              (unsigned)APP_CFG_SCL3300_FRAME_GAP_US,
              (unsigned)APP_CFG_SCL3300_MAX_HZ);
        if (!me->infoSent)
        {
            sendBytes(me, me->tx, SVC_Device_BuildInfo(me->tx, &me->settings.current));
            me->infoSent = true;
        }
    }

    if (!DRV_Scl3300_Ready(&me->device))
    {
        if (me->capturing)
        {
            endCapture(me, 3U);
        }
        int fault = DRV_Scl3300_Fault(&me->device);
        if (fault != DRV_SCL_OK)
        {
            reportFault(me, now, fault);
        }
    }
}

/** @brief TIM2 到期后在 AO 内启动第一帧 SPI，驱动未接单计丢样。 */
static void startSample(Sensor *me)
{
    if (!me->capturing || me->paused)
    {
        return;
    }
    BSP_rs485PollStopWindow();
    if (DRV_Scl3300_ReadSample(&me->device) != DRV_SCL_OK)
    {
        ++me->misses;
        return;
    }
    /* NOTE (首帧)：驱动受理只记录请求，立即推进才会产生后续 DMA 通知。 */
    driveSensor(me, BSP_uptimeMs());
}

/** @brief 10 ms 后备推进、处理复位与每秒速率日志。 */
static void processTick(Sensor *me)
{
    if (me->paused)
    {
        return;
    }
    uint32_t now = BSP_uptimeMs();
    driveSensor(me, now);
    /* RX 通知漏投时，节拍仍会消费已封段命令并恢复发送。 */
    readFrames(me);

    if ((uint32_t)(now - me->rateSince) >= 1000U)
    {
        LOG_I_FIELDS("scl3300:", {"rate", (me->rateCount * 1000U) / (now - me->rateSince)},
                     {"frames", me->frameSent}, {"drop", me->drops},
                     {"miss", me->misses + (l_samplePostFailures - me->samplePostBase)});
        me->rateCount = 0U;
        me->rateSince = now;
    }
}

/** @brief 事件处理：接收、采样时基、SPI 推进、升级暂停/恢复。 */
static QState running(Sensor *const me, QEvt const *const event)
{
    switch (event->sig)
    {
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->timer, 1U, 1U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->timer);
        stopCapture(me);
        return Q_HANDLED();
    case SENSOR_PAUSE_SIG:
        me->paused = true;
        stopCapture(me);
        BSP_spiCancel();
        return Q_HANDLED();
    case SENSOR_RESUME_SIG:
        stopCapture(me);
        DRV_Scl3300_Reinitialize(&me->device, BSP_uptimeMs());
        me->ready = false;
        me->paused = false;
        return Q_HANDLED();
    case SENSOR_RX_SIG:
        readFrames(me);
        return Q_HANDLED();
    case SENSOR_SAMPLE_SIG:
        startSample(me);
        return Q_HANDLED();
    case SENSOR_TICK_SIG:
        processTick(me);
        return Q_HANDLED();
    case SENSOR_SPI_SIG:
        driveSensor(me, BSP_uptimeMs());
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief 初始转换到运行态。 */
static QState initial(Sensor *const me, void const *const parameter)
{
    (void)me;
    (void)parameter;
    return Q_TRAN(&running);
}

/** @brief 构造协议会话 AO，读取 Flash 后按已保存的参数初始化串口和驱动。 */
void Sensor_ctor(void)
{
    (void)memset(&l_sensor, 0, sizeof(l_sensor));
    l_sensor.lastFault = 0U;
    l_sensor.rateSince = BSP_uptimeMs();
    SensorSclConfig_init(&l_sensor.settings, &l_sensor.device, l_sensor.rateSince);
    QActive_ctor(AO_Sensor, Q_STATE_CAST(&initial));
    QTimeEvt_ctorX(&l_sensor.timer, AO_Sensor, SENSOR_TICK_SIG, 0U);
}
#endif /* APP_CFG_SCL3300_ACTIVE */
