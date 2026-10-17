/* 主机测试：真实Store AO+历史服务，静态事件池/队列模型；不模拟中断或QV调度。 */
#define main storageRegressionMain
#include "storage_test.c"
#undef main
#include "history.h"
#include "modem.h"
static QActive modem_actor;
QActive * const AO_Modem=&modem_actor;
static union { uint64_t align; uint8_t bytes[256]; } pool[16];
static bool used[16],reject_next;
static QEvt const *events[16];
static unsigned event_read,event_count;
static HistoryHeadEvt latest;
/** @brief 模拟框架分配；有限静态池，不使用宿主动态内存。 */
void *testEventAllocate(size_t size,QSignal signal) {
    unsigned i; CHECK(size<=sizeof(pool[0].bytes));
    for(i=0;i<16U;++i) { if(!used[i]) { QEvt *e=(QEvt *)pool[i].bytes; used[i]=true; memset(e,0,size); e->sig=signal; e->poolId_=1U; return e; } }
    return NULL;
}
static void release(QEvt const *event) {
    unsigned i;
    if(!event->poolId_) { return; }
    for(i=0;i<16U;++i) { if((void *)event==(void *)pool[i].bytes) { CHECK(used[i]); used[i]=false; return; } }
    CHECK(false);
}
/** @brief POST_X失败由框架回收，模拟QP/C 6.9.1而非让调用者二次释放。 */
bool testEventPost(QActive *ao,QEvt const *e) {
    if(reject_next) { reject_next=false; release(e); return false; }
    if(ao==AO_Modem) { CHECK(e->sig==SYS_HISTORY_HEAD_SIG); latest=*(HistoryHeadEvt const *)e; release(e); return true; }
    CHECK(ao==AO_Store);
    if(event_count==16U) { release(e); return false; }
    events[(event_read+event_count)%16U]=e; ++event_count; return true;
}
static void tick(void) {
    if(event_count) { QEvt const *e=events[event_read]; event_read=(event_read+1U)%16U; --event_count; (void)AO_Store->handler(AO_Store,e); release(e); }
    actorTick();
}
static void boot(void) {
    unsigned i; memset(&latest,0,sizeof(latest)); reboot(); Store_ctor(); Store_start();
    for(i=0;i<10000U && !(latest.ready && App_Store_IsIdle() && event_count==0U);++i) { tick(); }
    CHECK(latest.ready && App_Store_IsIdle());
}
int main(void) {
    SvcHistoryRecord r={0}; void *reserved[16]; unsigned i;
    memset(media,255,sizeof(media)); boot(); CHECK(!latest.available);
    r.sequence=42U; r.timestamp_ms=1791865200123ULL; r.mode=3U; r.report_mask=12U;
    r.flags=HISTORY_VALID_SENSOR|HISTORY_VALID_TIME; r.angle_cdeg[0]=-3; strcpy(r.device_id,"NODE0001");
    for(i=0;i<16U;++i) { reserved[i]=testEventAllocate(sizeof(HistoryAppendEvt),SYS_HISTORY_APPEND_SIG); CHECK(reserved[i]); }
    CHECK(!App_History_Append(&r)); for(i=0;i<16U;++i) { release(reserved[i]); }
    reject_next=true; CHECK(!App_History_Append(&r)); for(i=0;i<16U;++i) { CHECK(!used[i]); }
    CHECK(App_History_Append(&r)); CHECK(App_Store_SetName("transintvl","2")==SVC_OK);
    for(i=0;i<10000U && !(latest.saved_token==42U && App_Store_IsIdle() && event_count==0U);++i) { tick(); }
    CHECK(latest.available && latest.saved_token==42U && latest.record.sequence==1U && latest.record.timestamp_ms==r.timestamp_ms);
    CHECK(latest.record.report_mask==12U && App_Store_IsIdle());
    boot(); CHECK(latest.available && latest.record.sequence==1U && strcmp(App_Store_Value(SVC_PARAM_TRANSINTVL),"2")==0);
    CHECK(App_History_Acknowledge(1U));
    for(i=0;i<10000U && !(latest.acknowledged==1U && !latest.available && App_Store_IsIdle());++i) { tick(); }
    CHECK(latest.acknowledged==1U && !latest.available); boot(); CHECK(!latest.available && latest.acknowledged==1U);
    for(i=0;i<16U;++i) { CHECK(!used[i]); }
    puts("PASS actual Store/history event routing, pool/post backpressure, parameter serialization, durable notification and ACK restart");
    puts("history actor tests: 1 group passed"); return 0;
}
