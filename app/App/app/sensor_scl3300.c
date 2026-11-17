/** @file sensor_scl3300.c
 * @brief App 层 SCL3300 采样与 RS485 文本输出，STM32F103C8T6 / QP/C QV。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE
#include "actors.h"
#include "app_signals.h"
#include "bsp.h"
#include "drv_scl3300.h"
#include "svc_log.h"
#include <stdio.h>

typedef struct
{
    QActive super; /**< QP 基类。 */
    QTimeEvt timer; /**< 用于初始化等待、帧间隔和采样调度。 */
    uint32_t sampleSince; /**< 上一次发起完整采样的时刻。 */
    uint32_t errorSince; /**< 上一次报告驱动错误的时刻。 */
    uint32_t sequence; /**< 已取得的有效样本数。 */
    bool ready; /**< 本轮初始化已报告就绪。 */
    bool paused; /**< 升级排空期间停止提交 SPI 和串口发送。 */
} Sensor;

static Sensor l_sensor;
QActive *const AO_Sensor = &l_sensor.super;

/** @brief SPI DMA 中断只投递完成提示；队列满时由 10 ms 时间事件收回结果。 */
void Sensor_spiSink(void)
{
    static const QEvt event = {(QSignal)SENSOR_SPI_SIG, 0U, 0U};
    (void)QACTIVE_POST_X(AO_Sensor, &event, 0U, (void *)0);
}

/** @brief 复制完整 ASCII 行到 USART2 异步队列，由 RS485 AO 推进发送。 */
static void sendLine(const char *line, int length)
{
    if (length <= 0 || (unsigned)length >= APP_CFG_SCL3300_LINE_SIZE)
    {
        return;
    }
    if (BSP_rs485Write((const uint8_t *)line, (uint16_t)length))
    {
        Rs485_readySink();
    }
    else
    {
        LOG_W("scl3300: uart2 busy");
    }
}

/** @brief 打印已经过 SPI 校验的完整快照，使用定点单位避免格式化浮点。 */
static void printSample(const DrvSensorSample *sample, uint32_t sequence)
{
    char line[APP_CFG_SCL3300_LINE_SIZE];
    int length = snprintf(line, sizeof(line),
                          "SCL3300 seq=%lu acc_mg=%ld,%ld,%ld angle_cdeg=%ld,%ld,%ld temp_cC=%ld\r\n",
                          (unsigned long)sequence,
                          (long)sample->acc_mg[0], (long)sample->acc_mg[1], (long)sample->acc_mg[2],
                          (long)sample->angle_cdeg[0], (long)sample->angle_cdeg[1],
                          (long)sample->angle_cdeg[2], (long)sample->temp_cC);
    sendLine(line, length);
}

/** @brief 初始化异常和采样异常共用节流，让 RS485 在 SPI 故障时仍可观察。 */
static void reportError(Sensor *me, uint32_t now, drv_status_t error)
{
    if (error != DRV_OK && now - me->errorSince >= APP_CFG_SCL3300_RECOVERY_DELAY_MS)
    {
        char line[APP_CFG_SCL3300_LINE_SIZE];
        me->errorSince = now;
        int length = snprintf(line, sizeof(line), "SCL3300 ERROR code=%u\r\n", (unsigned)error);
        sendLine(line, length);
    }
}

/** @brief 每次事件推进一个驱动步骤，消费完成结果，并按周期发起新采样。 */
static void process(Sensor *me)
{
    if (me->paused)
    {
        return;
    }
    uint32_t now = BSP_uptimeMs();
    DRV_Sensor_Process();
    if (DRV_Sensor_IsDone())
    {
        DrvSensorSample sample;
        drv_status_t result = DRV_Sensor_GetSample(&sample);
        if (result == DRV_OK)
        {
            printSample(&sample, ++me->sequence);
        }
        else
        {
            reportError(me, now, result);
        }
    }
    if (!DRV_Sensor_IsReady())
    {
        me->ready = false;
        reportError(me, now, DRV_Sensor_LastError());
        return;
    }
    if (!me->ready)
    {
        char line[APP_CFG_SCL3300_LINE_SIZE];
        int length = snprintf(line, sizeof(line), "SCL3300 READY mode=%u\r\n",
                              (unsigned)DRV_Sensor_Mode());
        sendLine(line, length);
        me->ready = true;
        me->sampleSince = now - APP_CFG_SCL3300_SAMPLE_MS;
    }
    if (now - me->sampleSince >= APP_CFG_SCL3300_SAMPLE_MS && DRV_Sensor_StartSample() == DRV_OK)
    {
        me->sampleSince = now;
        DRV_Sensor_Process();
    }
}

/** @brief 响应 SPI 通知和后备时钟；暂停时释放片选，恢复时重新自检。 */
static QState running(Sensor *const me, QEvt const *const event)
{
    switch (event->sig)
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
        return Q_HANDLED();
    case SENSOR_RESUME_SIG:
        (void)DRV_Sensor_Init();
        me->ready = false;
        me->paused = false;
        return Q_HANDLED();
    case SENSOR_TICK_SIG:
    case SENSOR_SPI_SIG:
        process(me);
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief 让 Sensor 在首个时间事件到来后开始初始化。 */
static QState initial(Sensor *const me, void const *const parameter)
{
    (void)me;
    (void)parameter;
    return Q_TRAN(&running);
}

/** @brief 构造 SCL3300 模式的 Sensor AO 并初始化纯软件驱动状态。 */
void Sensor_ctor(void)
{
    l_sensor.sequence = 0U;
    l_sensor.sampleSince = 0U;
    l_sensor.errorSince = BSP_uptimeMs() - APP_CFG_SCL3300_RECOVERY_DELAY_MS;
    l_sensor.ready = false;
    l_sensor.paused = false;
    (void)DRV_Sensor_Init();
    QActive_ctor(AO_Sensor, Q_STATE_CAST(&initial));
    QTimeEvt_ctorX(&l_sensor.timer, AO_Sensor, SENSOR_TICK_SIG, 0U);
}
#endif /* APP_CFG_SCL3300_ACTIVE */
