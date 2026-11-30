/* 主机验证层：执行真实System电源协调与事件辅助；STM32F103/QV的队列边界模型。 */
#include "qpc.h"
#include "app_power.h"
#include "system_power.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"STOP FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static QActive actors[6];
QActive * const AO_Node=&actors[0],*const AO_Sensor=&actors[1],*const AO_Store=&actors[2];
QActive * const AO_Ble=&actors[3],*const AO_Modem=&actors[4],*const AO_System=&actors[5];
static uint32_t now,wake,prepared_epoch,prepared_deadline;
static bool allowed;
static unsigned prepares,resumes,activities;
static BspPowerWakeSink sink;
static unsigned diag_lines;
static char diag_line[192];
typedef union { uint64_t align; unsigned char data[64]; } Block;
static Block blocks[64]; static unsigned allocated;
static AppPowerRequestEvt requests[5];
static AppPowerVoteEvt votes[5]; static unsigned vote_count;
void SVC_Log_Printf(svc_log_lvl_t level,char const *format,...) {
    (void)level;
    if(strstr(format,"power: wait")) {
        va_list args; va_start(args,format);
        (void)vsnprintf(diag_line,sizeof(diag_line),format,args); va_end(args); ++diag_lines;
    }
}
void *testEventAllocate(size_t size,QSignal sig) {
    QEvt *e; CHECK(allocated<64U && size<=64U); e=(QEvt *)blocks[allocated++].data;
    memset(e,0,size); e->sig=sig; return e;
}
bool testEventPost(QActive *ao,QEvt const *e) {
    unsigned i;
    if(ao==AO_System) {
        if(e->sig==SYS_POWER_VOTE_SIG) { CHECK(vote_count<5U); votes[vote_count++]=*(AppPowerVoteEvt const *)e; }
        if(e->sig==SYS_POWER_ACTIVITY_SIG) { ++activities; }
        return true;
    }
    for(i=0;i<5U;++i) { if(ao==&actors[i]) { break; } } CHECK(i<5U);
    if(e->sig==SYS_POWER_PREPARE_SIG) { requests[i]=*(AppPowerRequestEvt const *)e; }
    if(e->sig==SYS_POWER_RESUME_SIG) { ++resumes; }
    return true;
}
uint32_t BSP_uptimeMs(void) { return now; }
void BSP_powerPrepare(uint32_t epoch,uint32_t deadline) {
    allowed=true; prepared_epoch=epoch; prepared_deadline=deadline; ++prepares;
}
void BSP_powerCancel(void) { allowed=false; }
uint32_t BSP_powerTakeWake(void) { uint32_t r=wake; wake=0U; return r; }
void BSP_powerDiagnostic(BspPowerDiagnostic *out) {
    *out=(BspPowerDiagnostic){BSP_POWER_BLOCK_I2C_WIRE,7U,120000U};
}
void BSP_powerSetSink(BspPowerWakeSink s) { sink=s; }
static void send(SystemPower *p,QTimeEvt *t,unsigned sig) {
    QEvt e={(QSignal)sig,0U,0U}; (void)App_SystemPower_Handle(p,&e,t,false);
}
static void begin(SystemPower *p,QTimeEvt *t) {
    unsigned i;
    /* 本模型的收件人即刻消费恢复；有界排队及延迟确认另由stop_queue_test覆盖。 */
    for(i=0U;i<APP_POWER_COUNT;++i) {
        AppPowerOwnerEvt ack={{SYS_POWER_RESUMED_SIG,0U,0U},(uint8_t)i};
        (void)App_SystemPower_Handle(p,&ack.super,t,false);
    }
    allocated=vote_count=0U; send(p,t,SYSTEM_TICK_SIG); CHECK(p->preparing);
}
static void vote(SystemPower *p,QTimeEvt *t,unsigned i,bool ready,uint32_t deadline) {
    App_Power_Vote(&requests[i].super,(AppPowerOwner)i,ready,true,deadline);
    CHECK(vote_count); (void)App_SystemPower_Handle(p,&votes[--vote_count].super,t,false);
}
int main(void) {
    SystemPower p; QTimeEvt t={0}; unsigned i,n;
    QTimeEvt_ctorX(&t,AO_System,SYSTEM_TICK_SIG,0U);
    now=0U; App_SystemPower_Init(&p); App_SystemPower_Connect(); CHECK(sink);
#if APP_CFG_STOP_DEBUG_WINDOW_ENABLE != 0U
    send(&p,&t,SYSTEM_TICK_SIG); CHECK(!p.preparing);
    now=APP_CFG_STOP_DEBUG_WINDOW_MS-1U; send(&p,&t,SYSTEM_TICK_SIG); CHECK(!p.preparing);
    ++now;
#endif
    begin(&p,&t); n=prepares;
    for(i=0;i<4U;++i) { vote(&p,&t,i,true,now+60000U+i*1000U); } CHECK(!allowed);
    vote(&p,&t,4U,true,now+10000U); CHECK(allowed && prepares==n+1U && t.ctr==0U);
    CHECK(prepared_epoch==p.epoch && prepared_deadline==now+10000U);
    puts("PASS all-owner barrier, closest deadline, macro-controlled startup window and disarmed System tick");
    App_Power_Activity(); CHECK(!allowed && activities==1U); send(&p,&t,SYS_POWER_ACTIVITY_SIG);
    CHECK(!p.permitted && t.ctr && resumes>=5U);
    begin(&p,&t); { AppPowerVoteEvt late={0}; late.super.sig=SYS_POWER_VOTE_SIG;
        late.epoch=p.epoch-1U; late.owner=0U; late.ready=true;
        (void)App_SystemPower_Handle(&p,&late.super,&t,false); CHECK(p.votes==0U); }
    vote(&p,&t,0U,false,now+60000U); CHECK(!p.preparing && !allowed && t.ctr && p.last_busy==APP_POWER_NODE);
    begin(&p,&t); now+=APP_CFG_SYSTEM_PROCESS_PERIOD_MS; send(&p,&t,SYSTEM_TICK_SIG);
    CHECK(!p.preparing && !allowed); puts("PASS activity cancellation, late-epoch rejection, busy veto and lost-vote timeout restore");
    wake=BSP_WAKE_RTC|BSP_WAKE_BUTTON; send(&p,&t,SYS_POWER_WAKE_SIG);
    CHECK(t.ctr);
#if APP_CFG_STOP_DEBUG_WINDOW_ENABLE != 0U
    CHECK(p.debug_until==now+APP_CFG_STOP_DEBUG_WINDOW_MS);
    send(&p,&t,SYSTEM_TICK_SIG); CHECK(!p.preparing); now+=APP_CFG_STOP_DEBUG_WINDOW_MS;
#endif
    begin(&p,&t); send(&p,&t,SYS_REBOOT_REQUEST_SIG); CHECK(!allowed && !p.preparing);
    wake=BSP_WAKE_CLOCK; send(&p,&t,SYS_POWER_WAKE_SIG); CHECK(p.fault && t.ctr);
    send(&p,&t,SYSTEM_TICK_SIG); CHECK(!p.preparing);
    puts("PASS RTC/button respects debug macro, reboot guard and permanent fault WFI fallback");
    now=0xFFFFFF00U; App_SystemPower_Init(&p);
#if APP_CFG_STOP_DEBUG_WINDOW_ENABLE != 0U
    now+=APP_CFG_STOP_DEBUG_WINDOW_MS;
#endif
    begin(&p,&t);
    for(i=0;i<5U;++i) { vote(&p,&t,i,true,now+3000U+i*1000U); }
    CHECK(allowed && prepared_deadline==now+3000U);
    App_Power_Wait(&t,1200000U); CHECK(t.ctr==60000U); App_Power_Wait(&t,0U); CHECK(t.ctr==1U);
    App_Power_Timer(&t,false,2U); CHECK(!t.ctr); App_Power_Timer(&t,true,2U); CHECK(t.ctr==2U);
    puts("PASS millisecond wrap, 16-bit long-time-event chunk, zero deadline and demand timer restart");
    now=0U; App_SystemPower_Init(&p); p.fault=true; p.last_busy=APP_POWER_STORE; diag_lines=0U;
    i=t.ctr;
    for(now=0U;now<APP_CFG_STOP_DIAG_INTERVAL_MS;now+=APP_CFG_SYSTEM_PROCESS_PERIOD_MS) { send(&p,&t,SYSTEM_TICK_SIG); }
    CHECK(!diag_lines); send(&p,&t,SYSTEM_TICK_SIG); CHECK(t.ctr==i);
#if APP_CFG_STOP_DIAG_ENABLE != 0U
    CHECK(diag_lines==1U && strstr(diag_line,"owner=store") && strstr(diag_line,"bsp=00004000"));
    CHECK(strstr(diag_line,"attempts=7") && strstr(diag_line,"slept_ms=120000"));
#endif
    n=diag_lines; ++now; send(&p,&t,SYSTEM_TICK_SIG); CHECK(diag_lines==n);
    p.last_diag_ms=0xFFFFFF00U; now=p.last_diag_ms+APP_CFG_STOP_DIAG_INTERVAL_MS; send(&p,&t,SYSTEM_TICK_SIG);
#if APP_CFG_STOP_DIAG_ENABLE != 0U
    CHECK(diag_lines==n+1U);
#else
    CHECK(!diag_lines);
#endif
    puts("PASS existing-tick diagnostics: busy owner/hardware reason, bounded log rate, no rearm and uptime wrap");
    puts("STOP coordinator tests: 5 groups passed"); return 0;
}
