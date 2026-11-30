/* BSP层：故障保留区CRC和双槽提交，纯C，不访问HAL/QP；STM32F103。 */
#include "bsp_fault_internal.h"
#include <string.h>
#define FAULT_MAGIC 0x46544C31UL
#define STORE_MAGIC 0x46535431UL
bool BSP_faultFrameValid(uint32_t address,uint32_t exc,uint32_t cfsr) {
    return address>=0x20000000UL && address<=APP_CFG_FAULT_RAM_BASE-32U && !(address&3U) &&
        (exc==0xFFFFFFF1UL || exc==0xFFFFFFF9UL || exc==0xFFFFFFFDUL) && !(cfsr&0x00001818UL);
}
_Static_assert(sizeof(BspFaultRecord)<=192U,"fault slot overflow");
_Static_assert(sizeof(BspFaultState)<=512U,"fault stack overlap");
#if defined(BSP_FAULT_HOST_TEST)
BspFaultRetained BSP_faultRetained;
#else
__attribute__((section(".bss.fault_retained"),aligned(8),used)) BspFaultRetained BSP_faultRetained;
#endif
static uint32_t checksum(BspFaultRecord const *r) {
    uint8_t const *p=(uint8_t const *)r; uint32_t crc=0xFFFFFFFFUL; size_t i; unsigned b;
    for(i=0U;i<offsetof(BspFaultRecord,crc);++i) {
        crc^=p[i]; for(b=0U;b<8U;++b) { crc=(crc>>1U)^(0xEDB88320UL & (0U-(crc&1U))); }
    }
    return ~crc;
}
bool BSP_faultRecordValid(BspFaultRecord const *r) { return r->magic==FAULT_MAGIC && r->crc==checksum(r); }
/** @brief 只回收序号匹配的已成功诊断；先撤提交标记，复位后不会把半清槽认成现场。 */
static void discardReported(void) {
    BspFaultState *s=&BSP_faultRetained.state;unsigned i;
    for(i=0U;i<2U;++i) {
        BspFaultRecord *r=&s->slots[i].record;
        if(s->reported[i] && r->sequence==s->reported[i] && BSP_faultRecordValid(r)) {
            *(volatile uint32_t *)&r->magic=0U;
            memset(&s->slots[i],0,sizeof(s->slots[i]));
        }
    }
}
bool BSP_faultRead(BspFaultRecord *out,bool pending) {
    BspFaultState *s=&BSP_faultRetained.state; int selected=-1; unsigned i;
    if(!out || s->magic!=STORE_MAGIC) { return false; }
    for(i=0U;i<2U;++i) {
        BspFaultRecord const *r=&s->slots[i].record;
        if(!BSP_faultRecordValid(r) || s->reported[i]==r->sequence) { continue; }
        if(selected<0 || (pending? r->sequence<s->slots[selected].record.sequence:
            r->sequence>s->slots[selected].record.sequence)) { selected=(int)i; }
    }
    if(selected<0) { return false; } *out=s->slots[selected].record; return true;
}
void BSP_faultStoreCommit(BspFaultRecord *r) {
    BspFaultState *s=&BSP_faultRetained.state; uint32_t next=s->next_sequence?s->next_sequence:1U; unsigned i,slot;
    for(i=0U;i<2U;++i) { if(BSP_faultRecordValid(&s->slots[i].record) && s->slots[i].record.sequence>=next) { next=s->slots[i].record.sequence+1U; } }
    if(!next) { next=1U; }
    slot=next&1U;
    if(BSP_faultRecordValid(&s->slots[slot].record) && s->reported[slot]!=s->slots[slot].record.sequence) { ++s->overwritten; }
    r->magic=FAULT_MAGIC; r->sequence=next; r->crc=checksum(r);
    /* 先撤提交标记，固定字节复制后最后写magic；中途复位只会舍弃本槽。 */
    s->slots[slot].record.magic=0U;
    memcpy((uint8_t *)&s->slots[slot].record+4U,(uint8_t const *)r+4U,sizeof(*r)-4U);
    s->reported[slot]=0U;
    *(volatile uint32_t *)&s->slots[slot].record.magic=FAULT_MAGIC;
    s->next_sequence=next+1U;
}
void BSP_faultReported(uint32_t seq) {
    unsigned i; for(i=0U;i<2U;++i) { if(BSP_faultRetained.state.slots[i].record.sequence==seq && BSP_faultRecordValid(&BSP_faultRetained.state.slots[i].record)) { BSP_faultRetained.state.reported[i]=seq; } }
    /* 保留成功标记的旧布局；若清理途中复位，启动时仍可识别并完成回收。 */
    discardReported();
}
void BSP_faultClear(void) { memset(BSP_faultRetained.state.slots,0,sizeof(BSP_faultRetained.state.slots)); memset(BSP_faultRetained.state.reported,0,sizeof(BSP_faultRetained.state.reported)); }
void BSP_faultStoreBoot(bool cold,bool watchdog,uint32_t reset) {
    BspFaultState *s=&BSP_faultRetained.state;
    if(cold || s->magic!=STORE_MAGIC || s->version!=1U) { memset(s,0,sizeof(*s)); s->version=1U; s->magic=STORE_MAGIC; }
    discardReported();
    if((watchdog || s->fatal_pending==2U) && s->fatal_pending!=1U) {
        BspFaultRecord r; memset(&r,0,sizeof(r)); r.reason=watchdog?BSP_FAULT_WATCHDOG:BSP_FAULT_HARD; r.reset=reset;
        if(s->fatal_pending==2U) { r.flags=2U; }
        r.uptime=s->live.uptime; r.owner=s->live.owner; r.signal=s->live.signal; r.stage=s->live.stage;
        r.sequence_lo=s->live.sequence_lo; r.sequence_hi=s->live.sequence_hi;
        memcpy(r.build,s->live_build,sizeof(r.build));
        /* 看门狗无法获得复位前CPU寄存器，flags/PC保持无效，不能冒充精确指令。 */
#if APP_CFG_FAULT_ENABLE != 0U
        BSP_faultStoreCommit(&r);
#endif
    }
    if(watchdog || s->fatal_pending) { if(s->streak<255U) { ++s->streak; } }
    else { s->streak=0U; }
    s->fatal_pending=0U;
}
