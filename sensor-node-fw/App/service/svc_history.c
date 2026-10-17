/* Service层：历史作业与异步IO接线；纯C，Store AO串行调度，保护参数区/APP区。 */
#include "svc_history.h"
#include <string.h>
typedef char historyGeometryCheck[(APP_CFG_HISTORY_RECORD_SIZE==128U && APP_CFG_HISTORY_CHECKPOINT_SIZE==64U &&
    APP_CFG_HISTORY_SECTORS>=2U && APP_CFG_HISTORY_SECTORS<=APP_CFG_STORAGE_DATA_SIZE/APP_CFG_FLASH_SECTOR_SIZE &&
    APP_CFG_HISTORY_SLOTS==32U && APP_CFG_HISTORY_ACK_SLOTS%2U==0U)?1:-1];
void SVC_History_Init(SvcHistory *h) { memset(h,0,sizeof(*h)); h->next_sequence=1U; h->newest=UINT16_MAX; h->ack_latest=UINT16_MAX; h->recovery_erase=UINT32_MAX; }
void SVC_History_Finish(SvcHistory *h,svc_status_t st) { h->result=st; h->busy=false; h->waiting=false; }
static bool launched(SvcHistory *h,svc_status_t st,uint8_t next) {
    if(st==SVC_OK) { h->waiting=true; h->phase=next; return true; }
    if(st!=SVC_ERR_BUSY) { SVC_History_Finish(h,st); } return false;
}
bool SVC_History_Read(SvcHistory *h,SvcStoragePartition p,uint32_t off,unsigned n,uint8_t *out,uint8_t next) {
    return launched(h,SVC_Storage_ReadStart(p,off,out,n),next);
}
bool SVC_History_Program(SvcHistory *h,SvcStoragePartition p,uint32_t off,unsigned n,uint8_t const *in,uint8_t next) {
    return launched(h,SVC_Storage_ProgramStart(p,off,in,n),next);
}
bool SVC_History_Erase(SvcHistory *h,SvcStoragePartition p,uint32_t off,uint8_t next) {
    return launched(h,SVC_Storage_EraseStart(p,off,APP_CFG_FLASH_SECTOR_SIZE),next);
}
svc_status_t SVC_History_Load(SvcHistory *h) {
    if(h->busy) { return SVC_ERR_BUSY; }
    if(!SVC_Storage_LayoutValid()) { return SVC_ERR_STATE; }
    h->busy=true; h->phase=HIST_HEADERS; h->operation=1U; h->scan=0U; h->ready=false; return SVC_OK;
}
svc_status_t SVC_History_Append(SvcHistory *h,SvcHistoryRecord const *r) {
    if(!h->ready || h->fault) { return SVC_ERR_STATE; }
    if(h->busy) { return SVC_ERR_BUSY; }
    if(h->next_sequence>UINT64_MAX-APP_CFG_HISTORY_SLOTS) { return SVC_ERR_RANGE; }
    h->pending=*r; h->pending.sequence=h->next_sequence;
    if(!SVC_HistoryRecord_Encode(&h->pending,h->page)) { return SVC_ERR_PARAM; }
    h->busy=true; h->phase=HIST_PREPARE; h->operation=2U; h->attempts=0; h->target_slot=0U; return SVC_OK;
}
svc_status_t SVC_History_Ack(SvcHistory *h,uint64_t sequence) {
    if(!h->ready || h->fault || sequence==0U) { return SVC_ERR_STATE; }
    if(h->busy) { return SVC_ERR_BUSY; }
    if(sequence<=h->acknowledged) { return SVC_OK; }
    if(!h->head_valid || sequence!=h->head.sequence) { return SVC_ERR_PARAM; }
    h->ack_target=sequence; h->busy=true; h->operation=3U; h->phase=HIST_ACK_FIND; h->checkpoint_is_erase=false;
    h->attempts=0U; h->target_slot=0U; return SVC_OK;
}
void SVC_History_Process(SvcHistory *h) {
    if(!h->busy) { return; }
    if(h->waiting) {
        DRV_Storage_Process();
        if(DRV_Storage_State()==DRV_STORAGE_BUSY) { return; }
        h->waiting=false;
        if(DRV_Storage_Result()!=DRV_OK) { SVC_History_Finish(h,SVC_ERR_STATE); return; }
    }
    if(h->phase<HIST_PREPARE) { SVC_History_Scan(h); } else { SVC_History_Write(h); }
}
