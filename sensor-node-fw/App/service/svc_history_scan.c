/* Service层：历史扇区索引、确认检查点及头尾增量恢复；不擦写，不等待。 */
#include "svc_history.h"
/** @brief 已提交正文损坏时保留介质并停用，不能跨过坏记录伪装成功。 */
static void corrupt(SvcHistory *h) { h->fault=true; SVC_History_Finish(h,SVC_ERR_CRC); }
void SVC_History_Scan(SvcHistory *h) {
    uint64_t value; unsigned i;
    uint32_t off=(uint32_t)h->sector*APP_CFG_FLASH_SECTOR_SIZE+(uint32_t)h->slot*128U;
    switch(h->phase) {
    case HIST_HEADERS:
        (void)SVC_History_Read(h,SVC_STORAGE_DATA,(uint32_t)h->scan*APP_CFG_FLASH_SECTOR_SIZE,128U,h->page,HIST_HEADERS_APPLY); break;
    case HIST_HEADERS_APPLY:
        if(SVC_History_MetadataRead(h->page,128U,"HSEC",&value)) {
            h->bases[h->scan]=value;
            if(h->newest==UINT16_MAX || value>h->bases[h->newest]) { h->newest=h->scan; }
        } else if(h->page[124]==0U && h->page[125]==0U && h->page[126]==0U && h->page[127]==0U) { h->bases[h->scan]=UINT64_MAX; }
        if(++h->scan<APP_CFG_HISTORY_SECTORS) { h->phase=HIST_HEADERS; }
        else { h->scan=0U; h->phase=HIST_ACK_SCAN; } break;
    case HIST_ACK_SCAN:
        (void)SVC_History_Read(h,SVC_STORAGE_CONFIG,APP_CFG_CONFIG_CHECKPOINT_OFFSET+(uint32_t)h->scan*64U,128U,h->page,HIST_ACK_APPLY); break;
    case HIST_ACK_APPLY:
        for(i=0;i<2U;++i) {
            uint8_t *p=h->page+i*64U;
            if(SVC_History_MetadataRead(p,64U,"HACK",&value) && SVC_History_Get64(p+16U)>h->checkpoint_generation) {
                h->acknowledged=value; h->ack_latest=(uint16_t)(h->scan+i);
                h->checkpoint_generation=SVC_History_Get64(p+16U);
                h->recovery_next=SVC_History_Get64(p+32U);
                h->recovery_erase=p[24]==1U?(uint32_t)p[26]|(uint32_t)p[27]<<8U:UINT32_MAX;
            }
        }
        h->scan=(uint16_t)(h->scan+2U);
        if(h->scan<APP_CFG_HISTORY_ACK_SLOTS) { h->phase=HIST_ACK_SCAN; }
        else {
            h->newest=UINT16_MAX;
            for(i=0;i<APP_CFG_HISTORY_SECTORS;++i) {
                if(i==h->recovery_erase && (h->bases[i]==UINT64_MAX || h->bases[i]<=h->acknowledged)) { h->bases[i]=0U; }
                if(h->bases[i]==UINT64_MAX) { corrupt(h); return; }
                if(h->bases[i]!=0U && (h->newest==UINT16_MAX || h->bases[i]>h->bases[h->newest])) { h->newest=(uint16_t)i; }
            }
            h->ack_slot=h->ack_latest==UINT16_MAX?0U:(uint16_t)((h->ack_latest+1U)%APP_CFG_HISTORY_ACK_SLOTS);
            if(h->newest==UINT16_MAX) { h->sector=0; h->slot=0; h->next_sequence=h->acknowledged+1U; if(h->next_sequence<h->recovery_next) { h->next_sequence=h->recovery_next; } h->search_after=0; h->phase=HIST_HEAD_SELECT; }
            else { h->sector=h->newest; h->slot=1U; h->tail_last=0U; h->phase=HIST_TAIL; }
        } break;
    case HIST_TAIL:
        (void)SVC_History_Read(h,SVC_STORAGE_DATA,off,128U,h->page,HIST_TAIL_APPLY); break;
    case HIST_TAIL_APPLY:
        if(!SVC_History_Blank(h->page,128U)) { h->tail_last=h->slot; }
        if(++h->slot<APP_CFG_HISTORY_SLOTS) { h->phase=HIST_TAIL; }
        else {
            h->slot=(uint16_t)(h->tail_last+1U);
            h->next_sequence=h->bases[h->newest]+h->tail_last;
            if(h->next_sequence<=h->acknowledged) { h->next_sequence=h->acknowledged+1U; }
            if(h->next_sequence<h->recovery_next) { h->next_sequence=h->recovery_next; }
            h->search_after=0; h->phase=HIST_HEAD_SELECT;
        } break;
    case HIST_HEAD_SELECT: {
        uint16_t found=UINT16_MAX; h->head_valid=false;
        for(i=0;i<APP_CFG_HISTORY_SECTORS;++i) {
            value=h->bases[i];
            if(value>h->search_after && value!=UINT64_MAX && value+APP_CFG_HISTORY_SLOTS-2U>h->acknowledged &&
               (found==UINT16_MAX || value<h->bases[found])) { found=(uint16_t)i; }
        }
        if(found==UINT16_MAX) { h->ready=true; SVC_History_Finish(h,SVC_OK); break; }
        h->head_sector=found; h->head_slot=1U; h->phase=HIST_HEAD_READ; break;
    }
    case HIST_HEAD_READ:
        if(h->bases[h->head_sector]+h->head_slot-1U<=h->acknowledged) {
            if(++h->head_slot>=APP_CFG_HISTORY_SLOTS) { h->search_after=h->bases[h->head_sector]; h->phase=HIST_HEAD_SELECT; }
            break;
        }
        (void)SVC_History_Read(h,SVC_STORAGE_DATA,(uint32_t)h->head_sector*APP_CFG_FLASH_SECTOR_SIZE+(uint32_t)h->head_slot*128U,128U,h->page,HIST_HEAD_APPLY); break;
    case HIST_HEAD_APPLY:
        if(SVC_HistoryRecord_Decode(h->page,&h->head)) {
            if(h->head.sequence!=h->bases[h->head_sector]+h->head_slot-1U) { corrupt(h); return; }
            if(h->head.sequence>h->acknowledged) { h->head_valid=true; h->ready=true; SVC_History_Finish(h,SVC_OK); break; }
        } else if(h->page[124]==0U && h->page[125]==0U && h->page[126]==0U && h->page[127]==0U) { corrupt(h); return; }
        if(++h->head_slot<APP_CFG_HISTORY_SLOTS) { h->phase=HIST_HEAD_READ; }
        else { h->search_after=h->bases[h->head_sector]; h->phase=HIST_HEAD_SELECT; } break;
    default: SVC_History_Finish(h,SVC_ERR_STATE); break;
    }
}
