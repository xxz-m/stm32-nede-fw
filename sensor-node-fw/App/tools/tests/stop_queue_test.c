/* 主机验证层：System实际电源逻辑，QV最高优先级与有界队列模型；非硬件测试。 */
#include "qpc.h"
#include "system_power.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_log.h"
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"QUEUE FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static QActive actors[6];
QActive * const AO_Node=&actors[0],*const AO_Sensor=&actors[1],*const AO_Store=&actors[2];
QActive * const AO_Ble=&actors[3],*const AO_Modem=&actors[4],*const AO_System=&actors[5];
typedef union { QEvt event; AppPowerRequestEvt request; AppPowerVoteEvt vote; AppPowerOwnerEvt ack; uint64_t align[8]; } Item;
typedef struct { Item items[33]; unsigned read,count,high,capacity,priority; } Queue;
static Queue queues[6];
static unsigned const caps[]={11,9,9,13,13,33},priorities[]={1,2,6,4,5,7};
static SystemPower power;
static QTimeEvt tick;
static uint32_t now,wake;
static bool permitted;
static unsigned resumes[5],failures;
static Item allocation;
static size_t eventSize(QEvt const *e) {
    if(e->sig==SYS_POWER_PREPARE_SIG) { return sizeof(AppPowerRequestEvt); }
    if(e->sig==SYS_POWER_VOTE_SIG) { return sizeof(AppPowerVoteEvt); }
    if(e->sig==SYS_POWER_RESUMED_SIG) { return sizeof(AppPowerOwnerEvt); }
    return sizeof(QEvt);
}
void *testEventAllocate(size_t size,QSignal sig) { CHECK(size<=sizeof(allocation)); memset(&allocation,0,sizeof(allocation)); allocation.event.sig=sig; return &allocation; }
bool testEventPostMargin(QActive *ao,QEvt const *e,unsigned margin) {
    unsigned i; Queue *q;
    for(i=0;i<6U && ao!=&actors[i];++i) {} CHECK(i<6U); q=&queues[i];
    if(q->count>=q->capacity) {
        ++failures;
        if(margin==65535U) { fprintf(stderr,"TEST QP ASSERT qf_actq 110: actor=%u sig=%u count=%u\n",i,e->sig,q->count); exit(110); }
        return false;
    }
    memcpy(&q->items[(q->read+q->count)%33U],e,eventSize(e));
    ++q->count; if(q->count>q->high) { q->high=q->count; } return true;
}
bool testEventPost(QActive *ao,QEvt const *e) { return testEventPostMargin(ao,e,0U); }
void SVC_Log_Printf(svc_log_lvl_t l,char const *s,...) { (void)l;(void)s; }
uint32_t BSP_uptimeMs(void) { return now; }
void BSP_powerCancel(void) { permitted=false; }
void BSP_powerPrepare(uint32_t e,uint32_t d) { (void)e;(void)d; permitted=true; }
void BSP_powerSetSink(BspPowerWakeSink s) { (void)s; }
uint32_t BSP_powerTakeWake(void) { uint32_t r=wake; wake=0U;return r; }
void BSP_powerDiagnostic(BspPowerDiagnostic *out) { *out=(BspPowerDiagnostic){0}; }
static void boot(void) {
    unsigned i; memset(queues,0,sizeof(queues)); memset(resumes,0,sizeof(resumes));
    for(i=0;i<6U;++i) { queues[i].capacity=caps[i]; queues[i].priority=priorities[i]; }
    now=0U; wake=0U; permitted=false; failures=0U;
    QTimeEvt_ctorX(&tick,AO_System,SYSTEM_TICK_SIG,0U); App_SystemPower_Init(&power);
}
/** @brief 按QV数值最大的就绪优先级执行一件事，不让高优先级私自清空低队列。 */
static bool step(unsigned minimumPriority) {
    unsigned i,best=6U; Item item; Queue *q;
    for(i=0;i<6U;++i) {
        if(queues[i].count && queues[i].priority>=minimumPriority &&
           (best==6U || queues[i].priority>queues[best].priority)) { best=i; }
    }
    if(best==6U) { return false; }
    q=&queues[best]; item=q->items[q->read]; q->read=(q->read+1U)%33U; --q->count;
    if(best==5U) { (void)App_SystemPower_Handle(&power,&item.event,&tick,false); }
    else if(item.event.sig==SYS_POWER_RESUME_SIG) { ++resumes[best]; App_Power_Resumed((AppPowerOwner)best); }
    else if(item.event.sig==SYS_POWER_PREPARE_SIG) { App_Power_Vote(&item.event,(AppPowerOwner)best,true,true,now+60000U); }
    else { App_Power_Activity(); }
    return true;
}
static void drain(void) {
    unsigned budget=10000U; while(step(0U)) { CHECK(budget--); }
}
static void systemEvent(unsigned sig) {
    QEvt e={(QSignal)sig,0U,0U}; CHECK(testEventPost(AO_System,&e));
    while(step(7U)) {}
}
int main(void) {
    unsigned i,j;
    boot();
    /* 高频Store/Modem活动可先于低优先级AO排空，不能每次都扇出恢复广播。 */
    for(i=0;i<100U;++i) {
        QEvt e={STORE_BUS_SIG,0U,0U}; CHECK(testEventPost(AO_Store,&e));
        while(step(6U)) {} /* 刻意让高优先级生产者先运行，低优先级保留真实积压。 */
    }
    for(j=0;j<5U;++j) { CHECK(queues[j].count==0U); }
    CHECK(!failures); puts("PASS 100 awake activities do not amplify into owner resume queues");
    now=120000U; systemEvent(SYSTEM_TICK_SIG); drain(); CHECK(permitted);
    App_Power_Activity(); drain(); CHECK(!permitted && !power.resume_pending && !power.resume_posted);
    for(i=0;i<5U;++i) { CHECK(resumes[i]==1U); }
    puts("PASS actual prepare/vote barrier then activity cancellation delivers one acknowledged resume per owner");
    boot();
    for(i=0;i<100U;++i) { wake=BSP_WAKE_BUTTON|BSP_WAKE_RELEASE; systemEvent(SYS_POWER_WAKE_SIG); }
    for(i=0;i<5U;++i) { CHECK(queues[i].count==1U); } drain();
    for(i=0;i<5U;++i) { CHECK(resumes[i]==1U); }
    CHECK(!failures && !power.resume_pending && !power.resume_posted);
    puts("PASS 100 wake notifications coalesce to one in-flight resume per low-priority owner");
    boot();
    { QEvt work={SENSOR_PROCESS_SIG,0U,0U};
      for(i=0;i<caps[1];++i) { CHECK(testEventPost(AO_Sensor,&work)); } }
    wake=BSP_WAKE_BUTTON; systemEvent(SYS_POWER_WAKE_SIG);
    CHECK(failures==1U && (power.resume_pending&(1UL<<APP_POWER_SENSOR)) && !permitted);
    drain(); now+=100U; systemEvent(SYSTEM_TICK_SIG); drain();
    CHECK(!power.resume_pending && !power.resume_posted && resumes[1]==1U);
    puts("PASS full Sensor queue preserves pending resume, normal work drains, next tick retries without assertion");
    boot(); now=120000U;
    { QEvt work={SENSOR_PROCESS_SIG,0U,0U};
      for(i=0;i<caps[1];++i) { CHECK(testEventPost(AO_Sensor,&work)); } }
    systemEvent(SYSTEM_TICK_SIG); CHECK(!power.preparing && !permitted && failures>=1U);
    drain(); now+=100U; systemEvent(SYSTEM_TICK_SIG); drain();
    now+=100U; systemEvent(SYSTEM_TICK_SIG); drain(); CHECK(permitted);
    puts("PASS full queue during partial prepare cancels safely, delayed requests/old votes cannot grant STOP, later round succeeds");
    boot();
    { QEvt work={SENSOR_PROCESS_SIG,0U,0U};
      for(i=0;i<caps[1];++i) { CHECK(testEventPost(AO_Sensor,&work)); } }
    wake=BSP_WAKE_CLOCK; systemEvent(SYS_POWER_WAKE_SIG); CHECK(power.fault);
    drain(); now+=100U; systemEvent(SYSTEM_TICK_SIG); drain();
    CHECK(!power.resume_pending && !power.resume_posted && resumes[1]==1U && !permitted);
    puts("PASS clock-fault WFI fallback still retries full-queue resume delivery");
    puts("STOP bounded queue tests: 6 groups passed"); return 0;
}
