/** @file node.c
 * @brief App 调试控制 AO；F103C8/QV，接收解析和升级有界收尾。
 */
#include "actors.h"
#include "app.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_at.h"
#include "svc_log.h"
#include <stdio.h>
typedef struct
{
    QActive super; /**< QP基类，必须为首成员。 */
    QTimeEvt timer; /**< 10ms后备事件，兜底接收通知和升级收尾。 */
    char line[APP_CFG_NODE_LINE_SIZE]; /**< 当前命令行缓冲，仅Node修改。 */
    uint16_t used; /**< 命令行已用字节数，不含结尾NUL。 */
    bool overflow; /**< 当前命令过长/非法，丢弃到换行后重置。 */
    bool boot; /**< 已接受升级请求，正在收尾。 */
    bool commIdle; /**< 已收到RS485排空确认事件。 */
    bool reply; /**< BOOTING回复已成功入日志队列。 */
    uint32_t since; /**< 升级收尾起点，单位ms，用于超时恢复。 */
} Node;
static Node l_node;
QActive *const AO_Node = &l_node.super;
static volatile bool l_pending;
/** @brief 串口接收通知入口：合并重复事件，投递失败时释放标志，10ms事件继续兜底读取。 */
void Node_rxSink(void)
{
    static const QEvt ready = {(QSignal)NODE_RX_SIG, 0U, 0U};
    if (!l_pending)
    {
        l_pending = true;
        if (!QACTIVE_POST_X(AO_Node, &ready, 0U, (void *)0))
        {
            l_pending = false;
        }
    }
}

/** @brief 在Node上下文执行一条完整命令；升级请求通过事件协调停采、停心跳及通信排空。 */
static void Node_executeCommand(Node *me)
{
#if APP_CFG_IAP_ENABLE
    static const QEvt stopComm = {(QSignal)RS485_QUIESCE_SIG, 0U, 0U};
    static const QEvt stopHeart = {(QSignal)HEARTBEAT_PAUSE_SIG, 0U, 0U};
#endif
    if (me->boot)
    {
        return;
    }
    SvcCommand cmd = me->overflow ? SVC_CMD_UNKNOWN : SVC_At_Parse(me->line);
    if (cmd == SVC_CMD_AT)
    {
        (void)SVC_Log_TryWrite("OK\r\n");
    }
    else if (cmd == SVC_CMD_VERSION)
    {
        char reply[48];
        (void)snprintf(reply, sizeof(reply), "APP VERSION %lu\r\n",
                       (unsigned long)App_firmwareVersion);
        (void)SVC_Log_TryWrite(reply);
    }
    else if (cmd == SVC_CMD_BOOT)
    {
#if APP_CFG_IAP_ENABLE
        if (!QACTIVE_POST_X(AO_Rs485, &stopComm, 0U, (void *)0))
        {
            (void)SVC_Log_TryWrite("IAP ERROR 3\r\n");
            return;
        }
        QACTIVE_POST(AO_Heartbeat, &stopHeart, (void *)0);
#if APP_CFG_ACCEL_ENABLE
        static const QEvt stopSensor = {(QSignal)SENSOR_PAUSE_SIG, 0U, 0U};
        /* Sensor优先级高于RS485，先停采样，再处理通信排空确认。 */
        QACTIVE_POST(AO_Sensor, &stopSensor, (void *)0);
#endif
        me->boot = true;
        me->reply = false;
        me->commIdle = false;
        me->since = BSP_uptimeMs();
#else
        (void)SVC_Log_TryWrite("IAP ERROR 3\r\n");
#endif
    }
    else
    {
        (void)SVC_Log_TryWrite("ERROR\r\n");
    }
}

/** @brief 每次有界消费调试字节并组行；升级收尾时检查超时、通信确认及回复TC完成。 */
static void Node_process(Node *me)
{
    l_pending = false;
    for (unsigned i = 0; i < APP_CFG_NODE_READ_BUDGET; ++i)
    {
        uint8_t byte;
        if (!BSP_uartRead(&byte))
        {
            break;
        }
        if (byte == '\r')
        {
            continue;
        }
        if (byte == '\n')
        {
            me->line[me->used] = 0;
            if (me->used || me->overflow)
            {
                Node_executeCommand(me);
            }
            me->used = 0;
            me->overflow = false;
        }
        else if (byte >= 32U && byte <= 126U && !me->overflow)
        {
            if (me->used + 1U < sizeof(me->line))
            {
                me->line[me->used++] = (char)byte;
            }
            else
            {
                me->overflow = true;
            }
        }
        else
        {
            me->overflow = true;
        }
    }
    if (!me->boot)
    {
        return;
    }
    if (BSP_uptimeMs() - me->since >= APP_CFG_BOOT_TIMEOUT_MS)
    {
#if !APP_CFG_SCL3300_PROTOCOL
        static const QEvt resumeComm = {(QSignal)RS485_RESUME_SIG, 0U, 0U};
#endif
        static const QEvt resumeHeart = {(QSignal)HEARTBEAT_RESUME_SIG, 0U, 0U};
#if !APP_CFG_SCL3300_PROTOCOL
        QACTIVE_POST(AO_Rs485, &resumeComm, (void *)0);
#endif
        QACTIVE_POST(AO_Heartbeat, &resumeHeart, (void *)0);
#if APP_CFG_ACCEL_ENABLE
        static const QEvt resumeSensor = {(QSignal)SENSOR_RESUME_SIG, 0U, 0U};
        QACTIVE_POST(AO_Sensor, &resumeSensor, (void *)0);
#endif
        me->boot = false;
        (void)SVC_Log_TryWrite("IAP ERROR 3\r\n");
        return;
    }
    if (me->commIdle && !me->reply)
    {
        me->reply = SVC_Log_TryWrite("IAP BOOTING\r\n");
    }
    if (me->reply && BSP_debugIdle())
    {
        BSP_bootRequestUpgrade();
    }
}

/** @brief Node运行态：接收通知/周期事件推进命令，通信空闲事件推进升级收尾。 */
static QState Node_running(Node *const me, QEvt const *const e)
{
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->timer, 1U, 1U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->timer);
        return Q_HANDLED();
    case NODE_COMM_IDLE_SIG:
        me->commIdle = true;
        Node_process(me);
        return Q_HANDLED();
    case NODE_RX_SIG:
    case NODE_TICK_SIG:
        Node_process(me);
        return Q_HANDLED();
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief 初始转换到运行态，入口装载10ms后备时间事件。 */
static QState Node_initial(Node *const me, void const *const par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&Node_running);
}

/** @brief 构造调试控制AO及时间事件，清空组行/升级收尾标志。 */
void Node_ctor(void)
{
    QActive_ctor(AO_Node, Q_STATE_CAST(&Node_initial));
    QTimeEvt_ctorX(&l_node.timer, AO_Node, NODE_TICK_SIG, 0U);
    l_node.used = 0;
    l_pending = false;
    l_node.reply = false;
    l_node.commIdle = false;
    l_node.boot = false;
    l_node.overflow = false;
}

