/* App层：AO_System的STOP协调，不替代QV调度；STM32F103/RTC/PB15。 */
#include "system_power.h"
#if APP_CFG_STOP_ENABLE != 0U
#include "app_signals.h"
#include "system.h"
#include "node.h"
#include "sensor.h"
#include "store.h"
#include "ble.h"
#include "modem.h"
#include "bsp.h"
#include "svc_log.h"
#include <string.h>
#define SYSTEM_POWER_TICKS ((APP_CFG_SYSTEM_PROCESS_PERIOD_MS*BSP_TICKS_PER_SEC)/1000U)
static QActive *owner(unsigned i) {
    switch(i) {
        case APP_POWER_NODE: return AO_Node;
        case APP_POWER_SENSOR: return AO_Sensor;
        case APP_POWER_STORE: return AO_Store;
#if APP_CFG_BLE_ENABLE != 0U
        case APP_POWER_BLE: return AO_Ble;
#endif
#if APP_CFG_MODEM_ENABLE != 0U
        case APP_POWER_MODEM: return AO_Modem;
#endif
        default: return (QActive *)0;
    }
}
static uint32_t expected(void) {
    unsigned i; uint32_t mask=0U;
    for(i=0U;i<APP_POWER_COUNT;++i) { if(owner(i)) { mask |= 1UL<<i; } }
    return mask;
}
/** @brief 每个AO最多一份恢复在途；队列满保留待发，System节拍重试。 */
static void postResumes(SystemPower *p) {
    static QEvt const resume={(QSignal)SYS_POWER_RESUME_SIG,0U,0U};
    unsigned i;
    for(i=0U;i<APP_POWER_COUNT;++i) {
        uint32_t bit=1UL<<i;
        if((p->resume_pending&bit) && QACTIVE_POST_X(owner(i),&resume,0U,0U)) {
            p->resume_pending &= ~bit; p->resume_posted |= bit;
        }
    }
}
/** @brief 仅取消真实准备/许可或唤醒时恢复；普通清醒活动不能反复扇出。 */
static void cancel(SystemPower *p, QTimeEvt *tick, bool wakeup) {
    bool resume=wakeup || p->preparing || p->permitted;
    BSP_powerCancel();
    if(resume) {
        ++p->epoch; p->preparing=false; p->permitted=false; p->votes=0U;
        p->resume_pending |= expected() & ~p->resume_posted;
    }
    postResumes(p);
    App_Power_Timer(tick,true,SYSTEM_POWER_TICKS);
}
static void wakeSink(void) {
    static QEvt const e={(QSignal)SYS_POWER_WAKE_SIG,0U,0U};
    (void)QACTIVE_POST_X(AO_System,&e,0U,0U);
}
void App_SystemPower_Connect(void) { BSP_powerSetSink(wakeSink); }
void App_SystemPower_Init(SystemPower *p) {
    memset(p,0,sizeof(*p));
#if APP_CFG_STOP_DEBUG_WINDOW_ENABLE != 0U
    p->debug_until=BSP_uptimeMs()+APP_CFG_STOP_DEBUG_WINDOW_MS;
#endif
    LOG_I("power: STOP enabled, debug_window_ms=%lu io=%u",
        (unsigned long)(APP_CFG_STOP_DEBUG_WINDOW_ENABLE?APP_CFG_STOP_DEBUG_WINDOW_MS:0U),
        (unsigned)APP_CFG_STOP_IO_ENABLE);
}
bool App_SystemPower_Handle(SystemPower *p, QEvt const *e, QTimeEvt *tick, bool reboot) {
    uint32_t now=BSP_uptimeMs();
    if(e->sig==SYS_POWER_ACTIVITY_SIG || e->sig==SYS_REBOOT_REQUEST_SIG) {
        cancel(p,tick,false); return e->sig==SYS_POWER_ACTIVITY_SIG;
    }
    if(e->sig==SYS_POWER_WAKE_SIG) {
        uint32_t reason=BSP_powerTakeWake();
#if APP_CFG_STOP_DEBUG_WINDOW_ENABLE != 0U
        if(reason&BSP_WAKE_BUTTON) { p->debug_until=now+APP_CFG_STOP_DEBUG_WINDOW_MS; }
#endif
        if((reason&BSP_WAKE_CLOCK) && !p->fault) {
            p->fault=true; LOG_E("power: clock/RTC recovery failed, STOP disabled");
        }
        cancel(p,tick,reason!=0U); return true;
    }
    if(e->sig==SYS_POWER_RESUMED_SIG) {
        AppPowerOwnerEvt const *ack=(AppPowerOwnerEvt const *)e;
        if(ack->owner<APP_POWER_COUNT) { p->resume_posted &= ~(1UL<<ack->owner); }
        return true;
    }
    if(e->sig==SYS_POWER_VOTE_SIG) {
        AppPowerVoteEvt const *v=(AppPowerVoteEvt const *)e;
        if(!p->preparing || v->epoch!=p->epoch || v->owner>=APP_POWER_COUNT) { return true; }
        if(!v->ready) { cancel(p,tick,false); return true; }
        p->votes |= 1UL<<v->owner;
        if(v->timed && (int32_t)(v->deadline-now)<(int32_t)(p->deadline-now)) { p->deadline=v->deadline; }
        if(p->votes==expected()) {
            p->preparing=false; p->permitted=true;
            (void)QTimeEvt_disarm(tick);
            BSP_powerPrepare(p->epoch,p->deadline);
        }
        return true;
    }
    if(e->sig==SYSTEM_TICK_SIG && (p->resume_pending || p->resume_posted)) {
        /* 故障退回WFI或等待复位时，也必须继续送达原有业务的恢复事件。 */
        postResumes(p); return false;
    }
    if(e->sig==SYSTEM_TICK_SIG && !reboot && !p->fault && !p->permitted) {
        AppPowerRequestEvt *request; unsigned i;
#if APP_CFG_STOP_DEBUG_WINDOW_ENABLE != 0U
        if((int32_t)(now-p->debug_until)<0) { return false; }
#endif
        /* 丢失投票只会推迟睡眠；超时恢复各AO，不留下撤销后的长周期事件。 */
        if(p->preparing) {
            if(now-p->started>=APP_CFG_SYSTEM_PROCESS_PERIOD_MS) { cancel(p,tick,false); }
            return false;
        }
        ++p->epoch; p->preparing=true; p->votes=0U; p->started=now;
        /* 无业务期限时每20分钟复核一次；有业务取各AO的最近期限。 */
        p->deadline=now+1200000UL;
        /* 各收件人独立分配，POST_X失败由QP回收，不共享被回收的事件指针。 */
        for(i=0U;i<APP_POWER_COUNT;++i) {
            if(!owner(i)) { continue; }
            Q_NEW_X(request,AppPowerRequestEvt,1U,SYS_POWER_PREPARE_SIG);
            if(!request) { cancel(p,tick,false); break; }
            request->epoch=p->epoch;
            if(!QACTIVE_POST_X(owner(i),&request->super,0U,0U)) { cancel(p,tick,false); break; }
        }
    }
    return false;
}
#else
void App_SystemPower_Init(SystemPower *p) { (void)p; }
void App_SystemPower_Connect(void) {}
bool App_SystemPower_Handle(SystemPower *p,QEvt const *e,QTimeEvt *t,bool r) {
    (void)p;(void)e;(void)t;(void)r;return false;
}
#endif
