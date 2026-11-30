/* App层：4G有限联网、历史清空后的10秒窗口及临时在线租期；STM32F103 / QV。 */
#include "modem_power.h"
#include "app_config.h"
#include <string.h>
void App_ModemPower_Init(ModemPower *p,uint32_t tick) {
    memset(p,0,sizeof(*p)); p->last_tick=tick;
}
void App_ModemPower_Drain(ModemPower *p) {
    if(p->state==MODEM_POWER_OFF || p->state==MODEM_POWER_DRAIN) { return; }
    p->state=MODEM_POWER_DRAIN; p->hold_until=0U;
    p->drain_until=p->now+APP_CFG_MODEM_DRAIN_MS;
}
void App_ModemPower_Tick(ModemPower *p,uint32_t tick) {
    uint64_t until;
    p->now+=(uint32_t)(tick-p->last_tick); p->last_tick=tick;
    if(p->state==MODEM_POWER_OFF || p->state==MODEM_POWER_DRAIN) { return; }
    until=p->hold_until?p->hold_until:p->normal_until;
    if((!p->work_pending && until && p->now>=until) ||
       (p->work_pending && p->published && p->now>=p->progress_until) ||
       ((!p->published || p->recovering) && p->now>=p->budget)) { App_ModemPower_Drain(p); }
}
void App_ModemPower_Work(ModemPower *p,bool pending) { p->work_pending=pending; }
bool App_ModemPower_Wake(ModemPower *p) {
    if(p->state!=MODEM_POWER_OFF) { return false; }
    p->state=MODEM_POWER_STARTING; p->published=false; p->recovering=false;
    p->normal_until=p->hold_until=p->progress_until=0U;
    p->budget=p->now+APP_CFG_MODEM_ROUND_BUDGET_MS;
    return true;
}
void App_ModemPower_Published(ModemPower *p) {
    if(p->state==MODEM_POWER_OFF || p->state==MODEM_POWER_DRAIN) { return; }
    p->published=true; p->normal_until=p->now+APP_CFG_MODEM_ONLINE_MS;
    p->progress_until=p->now+APP_CFG_HISTORY_PROGRESS_TIMEOUT_MS;
    p->state=MODEM_POWER_ONLINE;
}
void App_ModemPower_Link(ModemPower *p,bool ready) {
    if(ready) { p->recovering=false; }
    else if(p->published && !p->recovering) {
        p->recovering=true; p->budget=p->now+APP_CFG_MODEM_ROUND_BUDGET_MS;
    }
}
bool App_ModemPower_Hold(void *context,uint16_t minutes) {
    ModemPower *p=context;
    if(!p || p->state==MODEM_POWER_OFF) { return false; }
    /* NOTE (宽度)：65535分钟超过有符号32位毫秒，必须先提升再乘。 */
    p->hold_until=minutes?p->now+(uint64_t)minutes*60000U:0U;
    if(minutes && p->state==MODEM_POWER_DRAIN) { p->state=p->published?MODEM_POWER_ONLINE:MODEM_POWER_STARTING; }
    App_ModemPower_Tick(p,p->last_tick);
    return true;
}
uint16_t App_ModemPower_Remaining(void *context) {
    ModemPower *p=context;
    if(!p || p->state==MODEM_POWER_OFF || p->state==MODEM_POWER_DRAIN || p->now>=p->hold_until) { return 0U; }
    return (uint16_t)((p->hold_until-p->now+59999U)/60000U);
}
void App_ModemPower_Off(ModemPower *p) {
    p->state=MODEM_POWER_OFF; p->hold_until=p->normal_until=p->progress_until=0U;
    p->recovering=false; p->published=false; p->work_pending=false;
}
