/* App层：每秒有界收集健康票后喂狗，不以网络成功作为健康条件；STM32F103/QV。 */
#include "app_health.h"
#include "app_signals.h"
#include "app_config.h"
#include "app_power.h"
#include "node.h"
#include "sensor.h"
#include "store.h"
#include "ble.h"
#include "modem.h"
#include "system.h"
#include "bsp.h"
static struct { uint32_t epoch,started,last,received; bool checking,valid,failed; } l_health;
static QActive *owner(unsigned i) {
    switch(i) {
        case APP_POWER_NODE:return AO_Node; case APP_POWER_SENSOR:return AO_Sensor; case APP_POWER_STORE:return AO_Store;
#if APP_CFG_BLE_ENABLE != 0U
        case APP_POWER_BLE:return AO_Ble;
#endif
#if APP_CFG_MODEM_ENABLE != 0U
        case APP_POWER_MODEM:return AO_Modem;
#endif
        default:return (QActive *)0;
    }
}
static uint32_t expected(void) { unsigned i;uint32_t m=0U;for(i=0U;i<APP_POWER_COUNT;++i) { if(owner(i)) { m|=1UL<<i; } }return m; }
bool App_Health_Request(QEvt const *e,unsigned id,bool needed,uint32_t last) {
    AppHealthReply *r;
    if(e->sig!=SYS_HEALTH_REQUEST_SIG) { return false; }
    Q_NEW_X(r,AppHealthReply,1U,SYS_HEALTH_REPLY_SIG);
    if(r) {
        r->epoch=((AppHealthRequest const *)e)->epoch;r->owner=(uint8_t)id;r->needed=(uint8_t)needed;r->last=last;
        (void)QACTIVE_POST_X(AO_System,&r->super,0U,0U);
    }
    return true;
}
bool App_Health_CanSleep(void) {
    return APP_CFG_WATCHDOG_ENABLE==0U || (l_health.valid && !l_health.checking && !l_health.failed &&
        (uint32_t)(BSP_uptimeMs()-l_health.last)<APP_CFG_HEALTH_PERIOD_MS);
}
bool App_Health_System(QEvt const *e) {
    uint32_t now=BSP_uptimeMs(),mask=expected();unsigned i;
    if(APP_CFG_WATCHDOG_ENABLE==0U) { return e->sig==SYS_HEALTH_REPLY_SIG; }
    if(e->sig==SYS_HEALTH_REPLY_SIG) {
        AppHealthReply const *r=(AppHealthReply const *)e;
        if(l_health.checking && r->epoch==l_health.epoch && r->owner<APP_POWER_COUNT) {
            if(r->needed && (uint32_t)(now-r->last)>=APP_CFG_HEALTH_TIMEOUT_MS) {
                BSP_faultWatchdog(1UL<<r->owner);l_health.failed=true;return true;
            }
            l_health.received|=1UL<<r->owner;
            if(l_health.received==mask) {
                l_health.checking=false;l_health.valid=true;l_health.last=now;BSP_watchdogFeed();
                if(now>=APP_CFG_FAULT_HEALTHY_MS) { BSP_faultHealthy(); }
            }
        }
        return true;
    }
    if(e->sig!=SYSTEM_TICK_SIG || l_health.failed) { return false; }
    if(l_health.checking && (uint32_t)(now-l_health.started)>=APP_CFG_HEALTH_TIMEOUT_MS) {
        BSP_faultWatchdog(mask&~l_health.received);l_health.failed=true;return false;
    }
    if(!l_health.checking && (!l_health.valid || (uint32_t)(now-l_health.last)>=APP_CFG_HEALTH_PERIOD_MS)) {
        ++l_health.epoch;l_health.checking=true;l_health.started=now;l_health.received=0U;
    }
    if(l_health.checking) {
        for(i=0U;i<APP_POWER_COUNT;++i) {
            AppHealthRequest *r;
            if(!owner(i) || (l_health.received&(1UL<<i))) { continue; }
            /* 100ms重询可恢复一次丢回复；epoch防止迟到回复授权新轮次。 */
            Q_NEW_X(r,AppHealthRequest,1U,SYS_HEALTH_REQUEST_SIG);
            if(!r) { break; }r->epoch=l_health.epoch;
            (void)QACTIVE_POST_X(owner(i),&r->super,0U,0U);
        }
    }
    return false;
}
