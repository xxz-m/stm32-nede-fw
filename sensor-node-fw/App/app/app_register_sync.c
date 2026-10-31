/* App层：04～07 UTC毫秒、08～0B只读发送进度；高字在前，一组四字同帧。 */
#include "app_register_sync.h"
#include "bsp_rtc.h"
#include "modem.h"
#include "svc_log.h"
#include <string.h>
void App_RegisterSync_Init(AppRegisterSync *c,AppCommandSource source,AppRegisterSnapshot const *s) {
    memset(c,0,sizeof(*c)); c->snapshot=s; c->source=source;
    c->time_valid=BSP_rtcNowMs(&c->now); c->preflight=true;
    c->time_status=c->ack_status=SVC_REG_IC;
}
SvcRegisterStatus App_RegisterSync_Read(void *context,uint8_t address,uint16_t *out) {
    AppRegisterSync *c=context;
    if(address>=4U && address<=7U) {
        if(!c->time_valid) { return SVC_REG_XX; } *out=(uint16_t)(c->now>>((7U-address)*16U)); return SVC_REG_OK;
    }
    if(address>=8U && address<=11U) {
        if(!c->snapshot || !c->snapshot->history_ready) { return SVC_REG_XX; }
        *out=(uint16_t)(c->snapshot->history_acked>>((11U-address)*16U)); return SVC_REG_OK;
    }
    if(address==0x30U) { *out=c->time_valid?1U:0U; return SVC_REG_OK; }
    if(address==0x0DU) {
        if(c->source!=APP_COMMAND_SOURCE_MODEM || !c->snapshot || !c->snapshot->online_remaining) { return SVC_REG_XX; }
        *out=c->snapshot->online_remaining(c->snapshot->online_context); return SVC_REG_OK;
    }
    if(address==0x0CU) {
        if(c->source!=APP_COMMAND_SOURCE_MODEM || !c->snapshot) { return SVC_REG_XX; }
        *out=c->snapshot->time_sync_status; return SVC_REG_OK;
    }
    return App_Register_Read((void *)c->snapshot,address,out);
}
SvcRegisterStatus App_RegisterSync_Write(void *context,uint8_t address,uint16_t value) {
    AppRegisterSync *c=context;
    if(c->preflight) {
        ++c->count;
        if(address>=4U && address<=11U) {
            bool clock=address<=7U; uint8_t bit=(uint8_t)(1U<<(address-(clock?4U:8U)));
            uint8_t *seen=clock?&c->time_seen:&c->ack_seen;
            if((*seen&bit)!=0U) { c->duplicate=true; } *seen|=bit;
            if(clock) { c->time|=(uint64_t)value<<((7U-address)*16U); }
            else { c->ack|=(uint64_t)value<<((11U-address)*16U); }
        }
        return SVC_REG_OK;
    }
    if(address>=4U && address<=7U) { return c->time_status; }
    if(address>=8U && address<=11U) { return c->ack_status; }
    if(address==0x0DU) {
        if(c->source!=APP_COMMAND_SOURCE_MODEM) { return SVC_REG_NP; }
        return c->snapshot && c->snapshot->online_hold &&
            c->snapshot->online_hold(c->snapshot->online_context,value)?SVC_REG_OK:SVC_REG_SE;
    }
    if(address==0x0CU) {
        if(value!=1U) { return SVC_REG_OV; }
        if(c->source!=APP_COMMAND_SOURCE_MODEM) { return SVC_REG_NP; }
#if APP_CFG_MODEM_BACKEND == APP_CFG_MODEM_BACKEND_ML307C && APP_CFG_MODEM_ENABLE != 0U
        if(c->snapshot && c->snapshot->time_sync_status==1U) { return SVC_REG_SE; }
        return Modem_RequestTimeSync()?SVC_REG_OK:SVC_REG_SE;
#else
        return SVC_REG_NP;
#endif
    }
    if(address==0x30U) { return SVC_REG_RO; }
    return App_Register_Write((void *)c->snapshot,address,value);
}
void App_RegisterSync_Commit(AppRegisterSync *c,bool valid) {
    c->preflight=false;
    if(!valid || c->duplicate || c->count!=4U) { return; }
    if(c->time_seen==15U && c->ack_seen==0U) {
        if(c->time<APP_CFG_TIME_MIN_MS || c->time>=APP_CFG_TIME_MAX_MS) { c->time_status=SVC_REG_OV; }
        else {
            c->time_status=BSP_rtcSetMs(c->time)?SVC_REG_OK:SVC_REG_SE;
            if(c->time_status==SVC_REG_OK) { LOG_I("rtc: calibration accepted utc_ms=%llu",(unsigned long long)c->time); }
        }
    }
    if(c->ack_seen==15U && c->time_seen==0U) {
        /* 用户确认只管发：完成序号由模组发送结果自动推进，平台只允许查询。 */
        c->ack_status=SVC_REG_RO;
    }
}
