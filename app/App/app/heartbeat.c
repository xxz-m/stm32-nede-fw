/** @file heartbeat.c
 * @brief App 心跳 AO；F103C8/QV，按源 Heartbeat 的时间事件/日志方式移植。
 */
#include "actors.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_log.h"
typedef struct
{
    QActive super; /**< QP活动对象基类，必须是首成员。 */
    QTimeEvt timer; /**< 周期事件，进入running装载，退出时撤销。 */
    uint32_t sequence; /**< 已处理的心跳周期数，从构造后累计。 */
    uint32_t faults; /**< 上次报告的错误/丢弃总数，仅在变化时告警。 */
} Heartbeat;
static Heartbeat l_heartbeat;
QActive *const AO_Heartbeat = &l_heartbeat.super;
/** @brief 运行状态：周期事件中检查通信统计并输出心跳；暂停时退出并撤销定时器。 */
static QState Heartbeat_running(Heartbeat *const me, QEvt const *const e);
/** @brief 暂停状态：不装载心跳定时器；仅收到RESUME事件才返回running。 */
static QState Heartbeat_paused(Heartbeat *const me, QEvt const *const e)
{
    if (e->sig == HEARTBEAT_RESUME_SIG)
    {
        return Q_TRAN(&Heartbeat_running);
    }
    return Q_SUPER(&QHsm_top);
}

/** @brief 运行状态：周期事件中检查通信统计并输出心跳；暂停时退出并撤销定时器。 */
static QState Heartbeat_running(Heartbeat *const me, QEvt const *const e)
{
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        /* 周期装载：首次到期和后续间隔相同，单位为QP tick。 */
        QTimeEvt_armX(&me->timer, APP_CFG_HEARTBEAT_PERIOD_S * BSP_TICKS_PER_SEC,
                      APP_CFG_HEARTBEAT_PERIOD_S * BSP_TICKS_PER_SEC);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        /* 暂停状态不继续产生心跳；已排队的旧tick交由父状态忽略。 */
        (void)QTimeEvt_disarm(&me->timer);
        return Q_HANDLED();
    case HEARTBEAT_PAUSE_SIG:
        return Q_TRAN(&Heartbeat_paused);
    case HEARTBEAT_TICK_SIG:
    {
        BspRs485Stats stats;
        BSP_rs485Stats(&stats);
        ++me->sequence;
        uint32_t faults = stats.errors + stats.rxDrops + stats.txDrops + BSP_logDropped();
        /* 只在累计错误/丢弃数发生变化时告警，避免每个心跳重复刷屏。 */
        if (faults != me->faults)
        {
            LOG_W("uart: errors=%lu rxdrop=%lu txdrop=%lu logdrop=%lu", (unsigned long)stats.errors,
                  (unsigned long)stats.rxDrops, (unsigned long)stats.txDrops,
                  (unsigned long)BSP_logDropped());
            me->faults = faults;
        }
#if APP_CFG_HEARTBEAT_ENABLE
        /* 关闭心跳文本时仍检查通信故障；总日志开关继续由LOG宏控制。 */
        LOG_I("heartbeat: seq=%lu ms=%lu rx=%lu tx=%lu err=%lu drop=%lu logdrop=%lu",
              (unsigned long)me->sequence, (unsigned long)BSP_uptimeMs(),
              (unsigned long)stats.rxFrames, (unsigned long)stats.txFrames,
              (unsigned long)stats.errors, (unsigned long)(stats.rxDrops + stats.txDrops),
              (unsigned long)BSP_logDropped());
#endif
        return Q_HANDLED();
    }
    default:
        return Q_SUPER(&QHsm_top);
    }
}

/** @brief QP初始转换；构造完成后进入running，由入口动作启动周期事件。 */
static QState Heartbeat_initial(Heartbeat *const me, void const *const par)
{
    (void)me;
    (void)par;
    return Q_TRAN(&Heartbeat_running);
}

/** @brief 在装配阶段构造AO和时间事件，清零心跳序号/上次故障总数；尚不启动队列。 */
void Heartbeat_ctor(void)
{
    QActive_ctor(&l_heartbeat.super, Q_STATE_CAST(&Heartbeat_initial));
    QTimeEvt_ctorX(&l_heartbeat.timer, &l_heartbeat.super, HEARTBEAT_TICK_SIG, 0);
    l_heartbeat.faults = 0;
    l_heartbeat.sequence = 0;
}

