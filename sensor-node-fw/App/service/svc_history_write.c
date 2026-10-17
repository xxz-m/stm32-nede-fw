/* Service层：历史正文/提交与本地发送完成日志轮换；W25Q32，纯C，保持最后有效副本。 */
#include "svc_history.h"
#include <string.h>
static uint8_t const committed[4]={0U,0U,0U,0U};
/** @brief 回读必须与本次冻结的正文完全一致，失败保持原头尾。 */
static bool matches(SvcHistory *h,unsigned n) {
    if(memcmp(h->page,h->verify,n)!=0) { SVC_History_Finish(h,SVC_ERR_CRC); return false; } return true;
}
void SVC_History_Write(SvcHistory *h) {
    uint64_t value;
    uint32_t base=(uint32_t)h->sector*APP_CFG_FLASH_SECTOR_SIZE;
    uint32_t off=base+(uint32_t)h->slot*128U;
    uint32_t ackoff=APP_CFG_CONFIG_CHECKPOINT_OFFSET+(uint32_t)h->ack_slot*64U;
    switch(h->phase) {
    case HIST_PREPARE:
        if(h->slot>0U && h->slot<APP_CFG_HISTORY_SLOTS) { h->phase=HIST_RECORD_BODY; break; }
        h->target_sector=h->slot==0U?h->sector:(uint16_t)((h->sector+1U)%APP_CFG_HISTORY_SECTORS);
        value=h->bases[h->target_sector];
        if(value!=0U && value+APP_CFG_HISTORY_SLOTS-2U>h->acknowledged) { SVC_History_Finish(h,SVC_ERR_NOMEM); break; }
        if(value!=0U) {
            /* 先持久化擦除意图，掉电时才能区分已确认扇区的半擦除与未确认数据损坏。 */
            h->checkpoint_is_erase=true; h->ack_target=h->acknowledged; h->phase=HIST_ACK_FIND; h->attempts=0U;
        } else { h->phase=HIST_ERASE_TARGET; } break;
    case HIST_ERASE_TARGET:
        (void)SVC_History_Erase(h,SVC_STORAGE_DATA,(uint32_t)h->target_sector*APP_CFG_FLASH_SECTOR_SIZE,HIST_HEADER_BODY); break;
    case HIST_HEADER_BODY:
        SVC_History_Metadata(h->page,128U,"HSEC",h->next_sequence);
        (void)SVC_History_Program(h,SVC_STORAGE_DATA,(uint32_t)h->target_sector*APP_CFG_FLASH_SECTOR_SIZE,128U,h->page,HIST_HEADER_VERIFY); break;
    case HIST_HEADER_VERIFY:
        (void)SVC_History_Read(h,SVC_STORAGE_DATA,(uint32_t)h->target_sector*APP_CFG_FLASH_SECTOR_SIZE,128U,h->verify,HIST_HEADER_COMMIT); break;
    case HIST_HEADER_COMMIT:
        if(matches(h,128U)) { (void)SVC_History_Program(h,SVC_STORAGE_DATA,(uint32_t)h->target_sector*APP_CFG_FLASH_SECTOR_SIZE+124U,4U,committed,HIST_HEADER_FINAL); } break;
    case HIST_HEADER_FINAL:
        if(!h->waiting && h->target_slot!=1U) {
            if(SVC_History_Read(h,SVC_STORAGE_DATA,(uint32_t)h->target_sector*APP_CFG_FLASH_SECTOR_SIZE,128U,h->verify,HIST_HEADER_FINAL)) { h->target_slot=1U; } break;
        }
        h->target_slot=0U;
        if(!SVC_History_MetadataRead(h->verify,128U,"HSEC",&value) || value!=h->next_sequence) { SVC_History_Finish(h,SVC_ERR_CRC); break; }
        h->sector=h->target_sector; h->slot=1U; h->newest=h->sector; h->bases[h->sector]=value; h->phase=HIST_RECORD_BODY; break;
    case HIST_RECORD_BODY:
        if(!SVC_HistoryRecord_Encode(&h->pending,h->page)) { SVC_History_Finish(h,SVC_ERR_PARAM); break; }
        (void)SVC_History_Program(h,SVC_STORAGE_DATA,off,128U,h->page,HIST_RECORD_VERIFY); break;
    case HIST_RECORD_VERIFY:
        (void)SVC_History_Read(h,SVC_STORAGE_DATA,off,128U,h->verify,HIST_RECORD_COMMIT); break;
    case HIST_RECORD_COMMIT:
        if(matches(h,124U)) { (void)SVC_History_Program(h,SVC_STORAGE_DATA,off+124U,4U,committed,HIST_RECORD_FINAL); } break;
    case HIST_RECORD_FINAL:
        if(h->target_slot!=1U) {
            if(SVC_History_Read(h,SVC_STORAGE_DATA,off,128U,h->verify,HIST_RECORD_FINAL)) { h->target_slot=1U; } break;
        }
        h->target_slot=0U;
        { SvcHistoryRecord record;
          if(!SVC_HistoryRecord_Decode(h->verify,&record) || record.sequence!=h->pending.sequence) { SVC_History_Finish(h,SVC_ERR_CRC); break; }
          if(!h->head_valid) { h->head=record; h->head_valid=true; h->head_sector=h->sector; h->head_slot=h->slot; }
        }
        ++h->next_sequence; ++h->slot; SVC_History_Finish(h,SVC_OK); break;
    case HIST_ACK_FIND:
        if(++h->attempts>APP_CFG_HISTORY_ACK_SLOTS+1U) { SVC_History_Finish(h,SVC_ERR_NOMEM); break; }
        if(h->ack_slot%(APP_CFG_FLASH_SECTOR_SIZE/64U)==0U &&
           (h->ack_latest==UINT16_MAX || h->ack_slot/(APP_CFG_FLASH_SECTOR_SIZE/64U)!=h->ack_latest/(APP_CFG_FLASH_SECTOR_SIZE/64U))) {
            (void)SVC_History_Erase(h,SVC_STORAGE_CONFIG,ackoff,HIST_ACK_BODY);
        } else { (void)SVC_History_Read(h,SVC_STORAGE_CONFIG,ackoff,64U,h->verify,HIST_ACK_FIND_APPLY); } break;
    case HIST_ACK_FIND_APPLY:
        if(SVC_History_Blank(h->verify,64U)) { h->phase=HIST_ACK_BODY; }
        else { h->ack_slot=(uint16_t)((h->ack_slot+1U)%APP_CFG_HISTORY_ACK_SLOTS); h->phase=HIST_ACK_FIND; } break;
    case HIST_ACK_BODY:
        SVC_History_Metadata(h->page,64U,"HACK",h->ack_target);
        SVC_History_Put64(h->page+16U,h->checkpoint_generation+1U);
        h->page[24]=h->checkpoint_is_erase?1U:0U;
        h->page[26]=(uint8_t)h->target_sector; h->page[27]=(uint8_t)(h->target_sector>>8U);
        SVC_History_Put64(h->page+32U,h->next_sequence);
        { uint16_t crc=SVC_Frame_Crc16(h->page,56U); h->page[56]=(uint8_t)crc; h->page[57]=(uint8_t)(crc>>8U); }
        (void)SVC_History_Program(h,SVC_STORAGE_CONFIG,ackoff,64U,h->page,HIST_ACK_VERIFY); break;
    case HIST_ACK_VERIFY:
        (void)SVC_History_Read(h,SVC_STORAGE_CONFIG,ackoff,64U,h->verify,HIST_ACK_COMMIT); break;
    case HIST_ACK_COMMIT:
        if(matches(h,60U)) { (void)SVC_History_Program(h,SVC_STORAGE_CONFIG,ackoff+60U,4U,committed,HIST_ACK_FINAL); } break;
    case HIST_ACK_FINAL:
        if(h->target_slot!=1U) {
            if(SVC_History_Read(h,SVC_STORAGE_CONFIG,ackoff,64U,h->verify,HIST_ACK_FINAL)) { h->target_slot=1U; } break;
        }
        h->target_slot=0U;
        if(!SVC_History_MetadataRead(h->verify,64U,"HACK",&value) || value!=h->ack_target) { SVC_History_Finish(h,SVC_ERR_CRC); break; }
        h->acknowledged=h->ack_target; h->ack_latest=h->ack_slot;
        ++h->checkpoint_generation;
        h->ack_slot=(uint16_t)((h->ack_slot+1U)%APP_CFG_HISTORY_ACK_SLOTS);
        if(h->checkpoint_is_erase) { h->checkpoint_is_erase=false; h->phase=HIST_ERASE_TARGET; }
        else { h->search_after=0U; h->phase=HIST_HEAD_SELECT; } break;
    default: SVC_History_Finish(h,SVC_ERR_STATE); break;
    }
}
