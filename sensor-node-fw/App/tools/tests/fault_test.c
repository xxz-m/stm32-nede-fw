/* 主机验证：执行真实保留区/查询与健康协调，模拟事件投递与硬件喂狗。 */
#include "bsp.h"
#include "bsp_fault_internal.h"
#include "app_health.h"
#include "app_signals.h"
#include "app_power.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAULT FAIL %d: %s\n",__LINE__,#x);exit(1); } } while(0)
static QActive actors[6];
QActive *const AO_Node=&actors[0],*const AO_Sensor=&actors[1],*const AO_Store=&actors[2];
QActive *const AO_Ble=&actors[3],*const AO_Modem=&actors[4],*const AO_System=&actors[5];
static uint32_t now,missing,skip,needed,last;static unsigned feeds;static bool allocation=true,posting=true;
uint32_t BSP_uptimeMs(void) { return now; }
void BSP_watchdogFeed(void) { ++feeds; }
void BSP_faultHealthy(void) { BSP_faultRetained.state.streak=0U; }
void BSP_faultWatchdog(uint32_t m) { missing=m; }
void BSP_print(char const *s) { (void)s; }
void *testEventAllocate(size_t size,QSignal sig) {
    QEvt *e;if(!allocation) { return NULL; }e=calloc(1U,size);CHECK(e);e->sig=sig;return e;
}
bool testEventPost(QActive *ao,QEvt const *e) {
    bool ok=posting;
    if(ok && e->sig==SYS_HEALTH_REQUEST_SIG) {
        unsigned id=(unsigned)(ao-actors);
        if(!(skip&(1UL<<id))) { (void)App_Health_Request(e,id,(needed&(1UL<<id))!=0U,last); }
    } else if(ok && e->sig==SYS_HEALTH_REPLY_SIG) { (void)App_Health_System(e); }
    free((void *)e);return ok;
}
#include "../../app/app_health.c"
static void tick(uint32_t time) { QEvt e={SYSTEM_TICK_SIG,0U,0U};now=time;(void)App_Health_System(&e); }
static void resetHealth(void) { memset(&l_health,0,sizeof(l_health));feeds=0U;missing=skip=needed=last=0U;allocation=posting=true;now=0U; }
int main(void) {
    BspFaultRecord r,out;char line[192];unsigned i;uint32_t first;
    memset(&BSP_faultRetained,0xA5,sizeof(BSP_faultRetained));BSP_faultStoreBoot(true,false,0U);
    CHECK(!BSP_faultRead(&out,false));memset(&r,0,sizeof(r));r.reason=BSP_FAULT_HARD;r.pc=0x08001234U;
    BSP_faultStoreCommit(&r);first=r.sequence;CHECK(BSP_faultRead(&out,true) && out.pc==r.pc);
    BSP_faultReported(first);CHECK(!BSP_faultRead(&out,true) && !BSP_faultRead(&out,false));
    CHECK(BSP_faultQuery(0U,line,sizeof(line)) && strstr(line,"+FAULT:EMPTY"));
    BSP_faultStoreCommit(&r);CHECK(BSP_faultRead(&out,true) && out.sequence==r.sequence);
    BSP_faultStoreCommit(&r);CHECK(BSP_faultRetained.state.overwritten==0U);
    BSP_faultStoreCommit(&r);CHECK(BSP_faultRetained.state.overwritten==1U);
    for(i=0U;i<4U;++i) { CHECK(BSP_faultQuery(i,line,sizeof(line)) && strlen(line)<sizeof(line)); }
    CHECK(!BSP_faultQuery(4U,line,sizeof(line)));
    puts("PASS retained dual slots, success clears only the matched record, overwrite counter and bounded query pages");
    BSP_faultRetained.state.slots[r.sequence&1U].record.pc^=1U;
    CHECK(!BSP_faultRecordValid(&BSP_faultRetained.state.slots[r.sequence&1U].record));
    CHECK(BSP_faultRead(&out,false) && out.sequence!=r.sequence);
    BSP_faultRetained.state.slots[r.sequence&1U].record.magic=0U;
    CHECK(BSP_faultRead(&out,false));
    CHECK(BSP_faultFrameValid(0x20001000U,0xFFFFFFF9U,0U));
    CHECK(!BSP_faultFrameValid(0x20001001U,0xFFFFFFF9U,0U));
    CHECK(!BSP_faultFrameValid(0x2000BC00U,0xFFFFFFF9U,0U));
    CHECK(!BSP_faultFrameValid(0x20001000U,0xFFFFFFF9U,0x1000U));
    CHECK(!BSP_faultFrameValid(0x20001000U,0U,0U));
    puts("PASS corrupted/partial capture preserves other slot and invalid stack frames are rejected");
    BSP_faultRetained.state.live.stage=5U;BSP_faultRetained.state.live.uptime=1234U;
    strcpy(BSP_faultRetained.state.live_build,"previous-image");BSP_faultStoreBoot(false,true,99U);
    CHECK(BSP_faultRead(&out,false) && out.reason==BSP_FAULT_WATCHDOG && !out.flags && !out.pc && out.stage==5U && strcmp(out.build,"previous-image")==0);
    CHECK(BSP_faultRetained.state.streak==1U);
    BSP_faultRetained.state.fatal_pending=1U;BSP_faultStoreBoot(false,false,0U);CHECK(BSP_faultRetained.state.streak==2U);
    BSP_faultRetained.state.fatal_pending=1U;BSP_faultStoreBoot(false,false,0U);CHECK(BSP_faultRetained.state.streak==3U);
    BSP_faultRetained.state.fatal_pending=2U;BSP_faultStoreBoot(false,true,99U);
    CHECK(BSP_faultRead(&out,false) && out.flags==2U && !out.pc);
    BSP_faultStoreBoot(true,false,0U);CHECK(!BSP_faultRead(&out,false) && !BSP_faultRetained.state.streak);
    puts("PASS watchdog has no fabricated PC, original build preserved, reset streak and cold boot clearing");
    BSP_faultStoreCommit(&r);first=r.sequence;BSP_faultStoreCommit(&r);
    BSP_faultReported(first);CHECK(BSP_faultRead(&out,true) && out.sequence==r.sequence);
    BSP_faultReported(first);CHECK(BSP_faultRead(&out,true) && out.sequence==r.sequence);
    BSP_faultStoreCommit(&r);BSP_faultReported(first);CHECK(BSP_faultRead(&out,false) && out.sequence==r.sequence);
    /* 模拟旧固件已成功但继续保留，以及成功标记后/清理前复位。 */
    BSP_faultRetained.state.reported[r.sequence&1U]=r.sequence;BSP_faultStoreBoot(false,false,0U);
    CHECK(!BSP_faultRecordValid(&BSP_faultRetained.state.slots[r.sequence&1U].record));
    CHECK(BSP_faultRead(&out,true) && out.sequence!=r.sequence);
    BSP_faultReported(out.sequence);BSP_faultStoreBoot(false,false,0U);
    CHECK(!BSP_faultRead(&out,false));
    puts("PASS success/new-fault interleaving, stale/duplicate completion, warm-reset cleanup and legacy reported-slot migration");
    resetHealth();tick(0U);CHECK(feeds==1U && App_Health_CanSleep());tick(1000U);CHECK(feeds==2U);
    resetHealth();skip=1UL<<2U;tick(0U);CHECK(!feeds && !App_Health_CanSleep());tick(3000U);CHECK(missing==(1UL<<2U) && !feeds);
    puts("PASS all-owner health gate, missing reply deadline and no unconditional interrupt feeding");
    resetHealth();allocation=false;tick(0U);CHECK(!feeds);allocation=true;tick(100U);CHECK(feeds==1U);
    resetHealth();posting=false;tick(0U);posting=true;tick(100U);CHECK(feeds==1U);
    resetHealth();needed=1U<<1U;tick(4000U);CHECK(missing==(1U<<1U) && !feeds);
    resetHealth();tick(0xFFFFFF00U);last=0xFFFFFF00U;needed=1U;tick(800U);CHECK(feeds==2U && !missing);
    puts("PASS pool/queue failures retry, stale process cannot feed, and uptime wrap remains valid");
    return 0;
}
