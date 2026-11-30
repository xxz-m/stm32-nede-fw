/* App层：采样先存后发，失败/断网保留，MQTT恢复按10秒FIFO补传；STM32F103/QV。 */
#include "modem_history.h"
#include "svc_log.h"
#include "bsp.h"
#include <string.h>
#include <stdio.h>
void App_ModemHistory_Init(ModemHistory *h) { memset(h,0,sizeof(*h)); }
void App_ModemHistory_Head(ModemHistory *h,HistoryHeadEvt const *e,uint32_t now) {
    bool changed=e->available && (!h->available || h->head.sequence!=e->record.sequence);
    bool draining=changed && h->available;
    h->ready=e->ready; h->acknowledged=e->acknowledged;
    if(h->complete_sequence && e->acknowledged>=h->complete_sequence) {
        h->complete_sequence=0U; h->completion_posted=false; h->inflight_sequence=0U;
    }
    if(h->save_pending && e->saved_token==h->pending.sequence) { h->save_pending=false; h->append_sent=false; }
    if(e->backlog || draining) { h->backlog=true; }
    h->available=e->available;
    if(e->available) { h->head=e->record; }
    else { h->backlog=false; }
    /* 首条随队首就绪立即发送；持久确认换头不能重新推迟或绕过后续10秒间隔。 */
    if(changed && !h->paced) { h->next_send=now; }
}
/** @brief 小区字段只收完整32位十六进制，未知或超范围不冒充0。 */
static bool readHex(char const *p,uint32_t *out) {
    unsigned count=0; uint32_t value=0;
    while(*p) {
        unsigned c=(unsigned char)*p++,digit;
        if(c>='0'&&c<='9') { digit=c-'0'; } else if(c>='a'&&c<='f') { digit=c-'a'+10U; }
        else if(c>='A'&&c<='F') { digit=c-'A'+10U; } else { return false; }
        if(++count>8U) { return false; } value=(value<<4U)|digit;
    }
    if(!count) { return false; } *out=value; return true;
}
bool App_ModemHistory_Capture(ModemHistory *h,ModemMeasurementEvt const *e,ModemComponent const *c,uint16_t mask) {
    SvcHistoryRecord *r=&h->pending;
    if(h->save_pending || !e->valid || !e->time_valid || strlen(c->config->device_id)>=sizeof(r->device_id)) { return false; }
    memset(r,0,sizeof(*r)); r->sequence=++h->token; if(h->token==0U) { r->sequence=++h->token; }
    r->timestamp_ms=e->timestamp_ms; r->angle_cdeg[0]=e->angle_x_cdeg; r->angle_cdeg[1]=e->angle_y_cdeg; r->angle_cdeg[2]=e->angle_z_cdeg;
    memcpy(r->acc_mg,e->acc_mg,sizeof(r->acc_mg)); r->temperature_cC=e->temperature_cC;
    r->battery_mV=e->battery_mV; r->flags=HISTORY_VALID_SENSOR|HISTORY_VALID_TIME;
    if(e->battery_valid) { r->flags|=HISTORY_VALID_BATTERY; }
    r->mode=e->mode; r->report_mask=mask; r->signal=c->data.signal_quality;
    r->longitude_e6=c->data.lon_e6; r->latitude_e6=c->data.lat_e6;
    if(c->data.location_valid) { r->flags|=HISTORY_VALID_LOCATION; }
    if(readHex(c->data.tac,&r->tac)) { r->flags|=HISTORY_VALID_TAC; }
    if(readHex(c->data.cell_id,&r->cell)) { r->flags|=HISTORY_VALID_CELL; }
    (void)snprintf(r->device_id,sizeof(r->device_id),"%s",c->config->device_id);
    h->save_pending=true; h->append_sent=false; return true;
}
/** @brief 只对冻结的新报文注入历史快照，不能让当前CSQ或当前选择覆盖历史。 */
static bool prepare(ModemHistory *h,ModemComponent *c) {
    SvcHistoryRecord const *r=&h->head;
    ModemMeasurements live=c->data; uint16_t mask=c->report_mask; bool accepted;
    if(strcmp(r->device_id,c->config->device_id)!=0) { return false; }
    c->data.timestamp_ms=r->timestamp_ms; c->data.record_id=r->sequence;
    c->data.angle_x_cdeg=r->angle_cdeg[0]; c->data.angle_y_cdeg=r->angle_cdeg[1]; c->data.angle_z_cdeg=r->angle_cdeg[2];
    memcpy(c->data.acc_mg,r->acc_mg,sizeof(r->acc_mg)); c->data.temperature_cC=r->temperature_cC;
    c->data.battery_mV=r->battery_mV; c->data.battery_valid=(r->flags&HISTORY_VALID_BATTERY)!=0U;
    c->data.signal_quality=r->signal; c->data.lon_e6=r->longitude_e6; c->data.lat_e6=r->latitude_e6;
    c->data.location_valid=(r->flags&HISTORY_VALID_LOCATION)!=0U;
    c->data.tac[0]=c->data.cell_id[0]='\0';
    if((r->flags&HISTORY_VALID_TAC)!=0U) { (void)snprintf(c->data.tac,sizeof(c->data.tac),"%lx",(unsigned long)r->tac); }
    if((r->flags&HISTORY_VALID_CELL)!=0U) { (void)snprintf(c->data.cell_id,sizeof(c->data.cell_id),"%lx",(unsigned long)r->cell); }
    (void)Modem_Component_SetReportMask(c,r->report_mask);
    BSP_faultCheckpoint(4U,0U,BSP_FAULT_STAGE_SUBMIT,r->sequence);
    accepted=Modem_Component_RequestStoredReport(c);
    c->data=live; (void)Modem_Component_SetReportMask(c,mask);
    return accepted;
}
void App_ModemHistory_Process(ModemHistory *h,ModemComponent *c,uint32_t now) {
    App_ModemHistory_ProcessGated(h,c,now,true);
}
void App_ModemHistory_ProcessGated(ModemHistory *h,ModemComponent *c,uint32_t now,bool allow_send) {
    bool online=Modem_Component_IsReady(c);
    if(!online) {
        if(h->available || h->save_pending) { h->backlog=true; }
        h->online=false; h->paced=false;
    } else if(!h->online) { h->online=true; h->paced=false; }
    if(!h->paced) { h->next_send=now; }
    if(h->save_pending && !h->append_sent && h->ready) { h->append_sent=App_History_Append(&h->pending); }
    /* 本地完成事件必须可靠排队；Flash推进未落盘前不能重发旧头或越过它。 */
    if(h->complete_sequence) {
        if(!h->completion_posted) { h->completion_posted=App_History_Acknowledge(h->complete_sequence); }
        return;
    }
    if(!online) { return; }
    if(!allow_send || !h->ready || !h->available || !c->report_enabled || c->report_requested || c->runtime_op==MODEM_RUNTIME_REPORT ||
       (int32_t)(now-h->next_send)<0) { return; }
    h->paced=true;
    BSP_faultCheckpoint(4U,0U,BSP_FAULT_STAGE_PREPARE,h->head.sequence);
    if(prepare(h,c)) { h->inflight_sequence=h->head.sequence; h->next_send=now+APP_CFG_HISTORY_REPLAY_MS; }
    else { h->next_send=now+APP_CFG_HISTORY_REPLAY_MS; LOG_E("history: report rejected; record retained"); }
}
void App_ModemHistory_Published(ModemHistory *h,bool success,uint32_t now) {
    h->paced=true;
    h->next_send=now+APP_CFG_HISTORY_REPLAY_MS;
    if(success && h->inflight_sequence && !h->complete_sequence) {
        h->complete_sequence=h->inflight_sequence; h->completion_posted=false;
    }
}
