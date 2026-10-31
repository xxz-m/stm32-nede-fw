/* App层：模组UTC到STM32 RTC的非阻塞校准；STM32F103 / QV，状态归AO_Modem。 */
#include "modem_clock.h"
#include "bsp.h"
#include "svc_log.h"
#include <string.h>
/** @brief 失败只结束本次作业，首次上线校时保留退避重试。 */
static void failed(ModemClock *clock,uint32_t now) {
    clock->status=MODEM_CLOCK_FAILED; clock->have_time=false; clock->setting=false;
    clock->retry_at_ms=now+APP_CFG_MODEM_TIME_RETRY_MS;
    LOG_W("rtc: network calibration failed; previous time retained");
}
void App_ModemClock_Init(ModemClock *clock) {
    memset(clock,0,sizeof(*clock)); clock->automatic=APP_CFG_MODEM_TIME_AUTO_ENABLE!=0U;
}
bool App_ModemClock_Request(ModemClock *clock,ModemComponent *component) {
    if(clock->status==MODEM_CLOCK_PENDING || !Modem_Component_RequestTime(component)) { return false; }
    clock->status=MODEM_CLOCK_PENDING; clock->have_time=false; clock->setting=false;
    LOG_I("rtc: querying module UTC"); return true;
}
void App_ModemClock_Process(ModemClock *clock,ModemComponent *component,uint32_t now) {
    App_ModemClock_ProcessGated(clock,component,now,true);
}
void App_ModemClock_ProcessGated(ModemClock *clock,ModemComponent *component,uint32_t now,bool allow_request) {
    uint64_t utc=0U; bool success=false;
    if(Modem_Component_TakeTimeResult(component,&success,&utc)) {
        if(!success || utc<APP_CFG_TIME_MIN_MS || utc>=APP_CFG_TIME_MAX_MS) { failed(clock,now); }
        else {
            clock->utc_ms=utc; clock->received_ms=now; clock->have_time=true;
            clock->deadline_ms=now+APP_CFG_RTC_SET_TIMEOUT_MS;
        }
    }
    if(clock->status==MODEM_CLOCK_PENDING) {
        if(clock->setting) {
            if(BSP_rtcNowMs(&utc)) {
                clock->status=MODEM_CLOCK_SUCCESS; clock->automatic=false;
                clock->setting=false; clock->have_time=false;
                LOG_I("rtc: network calibrated utc_ms=%llu",(unsigned long long)utc);
            } else if((int32_t)(now-clock->deadline_ms)>=0) { failed(clock,now); }
        } else if(clock->have_time) {
            utc=clock->utc_ms+(uint32_t)(now-clock->received_ms);
            if(utc>=APP_CFG_TIME_MAX_MS) { failed(clock,now); }
            else if(BSP_rtcSetMs(utc)) { clock->setting=true; }
            else if((int32_t)(now-clock->deadline_ms)>=0) { failed(clock,now); }
        } else if(!Modem_Component_IsReady(component)) { failed(clock,now); }
        return;
    }
    if(allow_request && clock->automatic && Modem_Component_IsReady(component) && (int32_t)(now-clock->retry_at_ms)>=0) {
        if(!App_ModemClock_Request(clock,component)) { clock->retry_at_ms=now+APP_CFG_MODEM_TIME_RETRY_MS; }
    }
}
