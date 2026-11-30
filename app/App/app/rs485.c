/** @file rs485.c
 * @brief App RS485 AO；F103C8/QV，完整段回发及有界 HEX 日志。
 */
#include "actors.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_log.h"
#if !APP_CFG_SCL3300_PROTOCOL
typedef struct
{
    QActive super; /**< QP基类，必须为首成员。 */
    QTimeEvt timer; /**< 10ms收发/通知丢失后备事件。 */
    BspFrame frame; /**< 当前处理段副本，发送入队后可复用。 */
    bool stopping; /**< 已暂停新接收，等待旧TX排空。 */
    bool notified; /**< 本次收尾是否已成功向Node发出确认。 */
} Rs485;
static Rs485 l_rs485;
QActive *const AO_Rs485 = &l_rs485.super;
static volatile bool l_pending;
/** @brief 合并通信就绪通知并投递给RS485 AO；队列满时由周期事件兜底。 */
void Rs485_readySink(void)
{
    static const QEvt ready = {(QSignal)RS485_READY_SIG, 0U, 0U};
    if (!l_pending)
    {
        l_pending = true;
        if (!QACTIVE_POST_X(AO_Rs485, &ready, 0U, (void *)0))
        {
            l_pending = false;
        }
    }
}

#if APP_CFG_RS485_ECHO_ENABLE
/** @brief 把一个二进制段按配置字节数分行转为HEX日志；日志拥塞不等待。 */
static void Rs485_logFrame(const BspFrame *frame)
{
    static const char hex[] = "0123456789ABCDEF";
    LOG_I("rs485: rx len=%u", (unsigned)frame->size);
    for (uint16_t start = 0; start < frame->size; start += APP_CFG_DUMP_BYTES_PER_LINE)
    {
        char line[APP_CFG_DUMP_BYTES_PER_LINE * 3U + 1U];
        unsigned used = 0;
        for (uint16_t i = start; i < frame->size && i < start + APP_CFG_DUMP_BYTES_PER_LINE; ++i)
        {
            uint8_t byte = frame->data[i];
            line[used++] = hex[byte >> 4];
            line[used++] = hex[byte & 15];
            line[used++] = ' ';
        }
        line[used] = 0;
        LOG_I("rs485: %s", line);
    }
}

#endif

/** @brief 每次最多读取/回发一个完整段；暂停阶段等待既有发送排空，再事件通知Node。 */
static void Rs485_process(Rs485 *me)
{
    l_pending = false;
    BSP_rs485Poll();
    if (me->stopping)
    {
        static const QEvt idle = {(QSignal)NODE_COMM_IDLE_SIG, 0U, 0U};
        if (!me->notified && BSP_rs485Idle())
        {
            me->notified = QACTIVE_POST_X(AO_Node, &idle, 0U, (void *)0);
        }
        return;
    }
    /* 每次最多取一个512B段；先安排回发，调试队列满不能阻塞通信。 */
    if (BSP_rs485Read(&me->frame))
    {
#if APP_CFG_RS485_ECHO_ENABLE
        (void)BSP_rs485Write(me->frame.data, me->frame.size);
        BSP_rs485Poll();
        Rs485_logFrame(&me->frame);
#endif
        Rs485_readySink();
    }
}

/** @brief 通信运行态：事件/定时推进收发，QUIESCE暂停接收并排空，RESUME恢复通信。 */
static QState Rs485_running(Rs485 *const me, QEvt const *const e)
{
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->timer, 1U, 1U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->timer);
        return Q_HANDLED();
    case RS485_READY_SIG:
    case RS485_TICK_SIG:
        Rs485_process(me);
        return Q_HANDLED();
    case RS485_QUIESCE_SIG:
        me->stopping = true;
        me->notified = false;
        BSP_rs485Quiesce();
        Rs485_process(me);
        return Q_HANDLED();
    case RS485_RESUME_SIG:
        me->stopping = false;
        me->notified = false;
        BSP_rs485Resume();
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief 初始转换到通信运行态，由入口启动10ms后备事件。 */
static QState Rs485_initial(Rs485 *const me, void const *const par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&Rs485_running);
}

/** @brief 构造通信AO和时间事件，复位暂停/通知合并状态。 */
void Rs485_ctor(void)
{
    QActive_ctor(AO_Rs485, Q_STATE_CAST(&Rs485_initial));
    QTimeEvt_ctorX(&l_rs485.timer, AO_Rs485, RS485_TICK_SIG, 0U);
    l_pending = false;
    l_rs485.notified = false;
    l_rs485.stopping = false;
}

#endif /* !APP_CFG_SCL3300_PROTOCOL */
