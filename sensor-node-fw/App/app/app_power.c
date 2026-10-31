/* App层：睡眠事件接线与时间事件辅助，STM32F103/QV，不持有跨AO可变业务状态。 */
#include "app_power.h"
#if APP_CFG_STOP_ENABLE != 0U
#include "app_signals.h"
#include "system.h"
#include "bsp.h"
void App_Power_Activity(void) {
    static QEvt const event = {(QSignal)SYS_POWER_ACTIVITY_SIG,0U,0U};
    BSP_powerCancel();
    (void)QACTIVE_POST_X(AO_System,&event,0U,0U);
}
void App_Power_Resumed(AppPowerOwner owner) {
    static AppPowerOwnerEvt const events[APP_POWER_COUNT]={
        {{SYS_POWER_RESUMED_SIG,0U,0U},APP_POWER_NODE},
        {{SYS_POWER_RESUMED_SIG,0U,0U},APP_POWER_SENSOR},
        {{SYS_POWER_RESUMED_SIG,0U,0U},APP_POWER_STORE},
        {{SYS_POWER_RESUMED_SIG,0U,0U},APP_POWER_BLE},
        {{SYS_POWER_RESUMED_SIG,0U,0U},APP_POWER_MODEM}
    };
    if((unsigned)owner<APP_POWER_COUNT) { (void)QACTIVE_POST_X(AO_System,&events[owner].super,0U,0U); }
}
void App_Power_Vote(QEvt const *e, AppPowerOwner owner, bool ready, bool timed, uint32_t deadline) {
    AppPowerVoteEvt *v;
    Q_NEW_X(v,AppPowerVoteEvt,1U,SYS_POWER_VOTE_SIG);
    if (!v) { return; } /* 池满时不授权睡眠，System下轮重新询问。 */
    v->epoch=((AppPowerRequestEvt const *)e)->epoch;
    v->owner=(uint8_t)owner; v->ready=ready; v->timed=timed; v->deadline=deadline;
    (void)QACTIVE_POST_X(AO_System,&v->super,0U,0U);
}
void App_Power_Timer(QTimeEvt *timer, bool needed, uint32_t ticks) {
    if (!needed) { (void)QTimeEvt_disarm(timer); }
    else if (QTimeEvt_currCtr(timer)==0U) { QTimeEvt_armX(timer,ticks,ticks); }
}
void App_Power_Wait(QTimeEvt *timer, uint32_t remaining_ms) {
    uint32_t unit=1000U/BSP_TICKS_PER_SEC;
    uint32_t ticks=(remaining_ms+unit-1U)/unit;
    if (ticks==0U) { ticks=1U; } if (ticks>60000U) { ticks=60000U; }
    (void)QTimeEvt_rearm(timer,(QTimeEvtCtr)ticks);
}
#endif
