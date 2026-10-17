/* Service层：历史记录固定布局与完整性校验；纯C，无HAL/QP。 */
#include "svc_history_record.h"
#include <string.h>
/** @brief 所有整数显式小端，规避编译器填充与宿主端序。 */
void SVC_History_Put64(uint8_t *p, uint64_t v) { unsigned i; for(i=0;i<8U;++i) { p[i]=(uint8_t)v; v>>=8U; } }
uint64_t SVC_History_Get64(uint8_t const *p) { unsigned i; uint64_t v=0; for(i=8U;i>0U;--i) { v=(v<<8U)|p[i-1U]; } return v; }
static void put32(uint8_t *p,uint32_t v) { unsigned i; for(i=0;i<4U;++i) { p[i]=(uint8_t)v; v>>=8U; } }
static uint32_t get32(uint8_t const *p) { return (uint32_t)p[0]|(uint32_t)p[1]<<8U|(uint32_t)p[2]<<16U|(uint32_t)p[3]<<24U; }
static void put16(uint8_t *p,uint16_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8U); }
static uint16_t get16(uint8_t const *p) { return (uint16_t)((uint16_t)p[0]|(uint16_t)p[1]<<8U); }
bool SVC_History_Blank(uint8_t const *p,unsigned n) { while(n--) { if(*p++!=255U) { return false; } } return true; }
/** @brief CRC后保留2字节，末尾4字节为独立提交标记。 */
static void finish(uint8_t *p,unsigned n) { put16(p+n-8U,SVC_Frame_Crc16(p,n-8U)); }
static bool valid(uint8_t const *p,unsigned n,char const *magic) {
    return memcmp(p,magic,4U)==0 && p[4]==1U && p[5]==n && p[n-6U]==255U && p[n-5U]==255U && get32(p+n-4U)==0U &&
           get16(p+n-8U)==SVC_Frame_Crc16(p,n-8U);
}
void SVC_History_Metadata(uint8_t *p,unsigned n,char const *magic,uint64_t sequence) {
    memset(p,255,n); memcpy(p,magic,4U); p[4]=1U; p[5]=(uint8_t)n;
    SVC_History_Put64(p+8U,sequence); finish(p,n);
}
bool SVC_History_MetadataRead(uint8_t const *p,unsigned n,char const *magic,uint64_t *sequence) {
    if(!valid(p,n,magic)) { return false; } *sequence=SVC_History_Get64(p+8U); return *sequence!=0U;
}
bool SVC_HistoryRecord_Encode(SvcHistoryRecord const *r,uint8_t *p) {
    unsigned i; size_t length;
    if(!r || !p || r->sequence==0U || r->timestamp_ms<APP_CFG_TIME_MIN_MS || r->timestamp_ms>=APP_CFG_TIME_MAX_MS ||
       (r->flags&(HISTORY_VALID_SENSOR|HISTORY_VALID_TIME))!=(HISTORY_VALID_SENSOR|HISTORY_VALID_TIME) ||
       r->mode<1U || r->mode>4U || r->report_mask==0U || r->report_mask>15U) { return false; }
    for(length=0;length<sizeof(r->device_id) && r->device_id[length];++length) { }
    if(length==0U || length>=sizeof(r->device_id)) { return false; }
    for(i=0;i<length;++i) { char c=r->device_id[i]; if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.')) { return false; } }
    memset(p,255,128U); memcpy(p,"HREC",4U); p[4]=1U; p[5]=128U; p[6]=r->mode; p[7]=0U;
    SVC_History_Put64(p+8U,r->sequence); SVC_History_Put64(p+16U,r->timestamp_ms);
    for(i=0;i<3U;++i) { put32(p+24U+4U*i,(uint32_t)r->angle_cdeg[i]); put32(p+36U+4U*i,(uint32_t)r->acc_mg[i]); }
    put32(p+48U,(uint32_t)r->temperature_cC); put16(p+52U,r->battery_mV); put16(p+54U,r->flags);
    put32(p+56U,(uint32_t)r->signal); put32(p+60U,(uint32_t)r->longitude_e6); put32(p+64U,(uint32_t)r->latitude_e6);
    put32(p+68U,r->tac); put32(p+72U,r->cell); put16(p+76U,r->report_mask);
    memset(p+80U,0,24U); memcpy(p+80U,r->device_id,length); finish(p,128U); return true;
}
bool SVC_HistoryRecord_Decode(uint8_t const *p,SvcHistoryRecord *r) {
    unsigned i; uint8_t check[APP_CFG_HISTORY_RECORD_SIZE];
    if(!p || !r || !valid(p,128U,"HREC")) { return false; }
    memset(r,0,sizeof(*r)); r->mode=p[6]; r->sequence=SVC_History_Get64(p+8U); r->timestamp_ms=SVC_History_Get64(p+16U);
    for(i=0;i<3U;++i) { r->angle_cdeg[i]=(int32_t)get32(p+24U+4U*i); r->acc_mg[i]=(int32_t)get32(p+36U+4U*i); }
    r->temperature_cC=(int32_t)get32(p+48U); r->battery_mV=get16(p+52U); r->flags=get16(p+54U);
    r->signal=(int32_t)get32(p+56U); r->longitude_e6=(int32_t)get32(p+60U); r->latitude_e6=(int32_t)get32(p+64U);
    r->tac=get32(p+68U); r->cell=get32(p+72U); r->report_mask=get16(p+76U); memcpy(r->device_id,p+80U,24U);
    return SVC_HistoryRecord_Encode(r,check);
}
