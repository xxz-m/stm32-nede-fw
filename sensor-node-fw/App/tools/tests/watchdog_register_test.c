/* 主机验证真实IWDG源：时钟/同步等待有界，失败不喂狗，调试冻结不关闭STOP保护。 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define __STM32F1xx_HAL_H
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"IWDG FAIL %d\n",__LINE__);exit(1); } } while(0)
static struct { volatile uint32_t CSR; } rcc;
static struct { volatile uint32_t KR,PR,RLR,SR; } watchdog;
static struct { volatile uint32_t CR; } debug;
static unsigned failures;
static uint32_t checkpoint,failure_checkpoint;
static bool kernel_started,stuck;
static uint32_t seen_key,seen_pr,seen_rlr;
static unsigned start_order,unlock_order,reload_order,order,pending_ticks;
#define RCC (&rcc)
#define DBGMCU (&debug)
#define RCC_CSR_LSION 1U
#define RCC_CSR_LSIRDY 2U
#define DBGMCU_CR_DBG_IWDG_STOP 0x100U
#define IWDG_SR_PVU 1U
#define IWDG_SR_RVU 2U
/** @brief 寄存器变化在下一次访问时提交；只有运行的LSI内核能消退更新标志。 */
static void updateRegisters(void) {
    if(watchdog.KR!=seen_key) {
        seen_key=watchdog.KR;++order;
        if(seen_key==0xCCCCU) { kernel_started=true;start_order=order;CHECK(debug.CR&DBGMCU_CR_DBG_IWDG_STOP); }
        if(seen_key==0x5555U) { unlock_order=order; }
        if(seen_key==0xAAAAU) { reload_order=order; }
    }
    if(watchdog.PR!=seen_pr || watchdog.RLR!=seen_rlr) {
        seen_pr=watchdog.PR;seen_rlr=watchdog.RLR;watchdog.SR|=IWDG_SR_PVU|IWDG_SR_RVU;pending_ticks=4U;
    }
    if(kernel_started && (rcc.CSR&RCC_CSR_LSIRDY) && !stuck && pending_ticks && !--pending_ticks) { watchdog.SR=0U; }
}
static void *iwdgAccess(void) { updateRegisters();return &watchdog; }
/* 保留实际字段类型，宏每次访问先推进LSI内核替身。 */
typedef __typeof__(watchdog) IwdgRegisters;
#define IWDG ((IwdgRegisters *)iwdgAccess())
void BSP_faultHal(void) { ++failures;failure_checkpoint=checkpoint; }
#include "../../bsp/bsp_watchdog.c"
void BSP_faultCheckpoint(uint32_t owner,uint32_t sig,uint32_t stage,uint64_t sequence) {
    CHECK(owner==5U && !sig && !sequence);checkpoint=stage;
}
static void resetModel(void) {
    memset(&rcc,0,sizeof(rcc));memset(&watchdog,0,sizeof(watchdog));memset(&debug,0,sizeof(debug));
    l_running=l_failed=kernel_started=stuck=false;
    seen_key=seen_pr=seen_rlr=0U;start_order=unlock_order=reload_order=order=pending_ticks=0U;
    checkpoint=failure_checkpoint=0U;
}
int main(void) {
    /* 复现旧顺序：LSI已起振，但未启动IWDG，PVU/RVU始终不清零。 */
    resetModel();rcc.CSR=RCC_CSR_LSIRDY;watchdog.KR=0x5555U;watchdog.PR=6U;watchdog.RLR=4095U;
    for(unsigned i=0U;i<100U;++i) { updateRegisters(); }
    CHECK(watchdog.SR==3U && !kernel_started);
    resetModel();rcc.CSR=RCC_CSR_LSIRDY;BSP_watchdogStart();updateRegisters();
    CHECK(!failures && BSP_watchdogRunning() && BSP_watchdogHealthy() && !watchdog.SR && watchdog.PR==6U && watchdog.RLR==4095U && watchdog.KR==0xAAAAU);
    CHECK(start_order && start_order<unlock_order && unlock_order<reload_order);
    CHECK(checkpoint==BSP_FAULT_STAGE_BOOT);
    BSP_watchdogFeed();CHECK(watchdog.KR==0xAAAAU);BSP_watchdogFail();watchdog.KR=0U;BSP_watchdogFeed();CHECK(!watchdog.KR);
    resetModel();BSP_watchdogStart();CHECK(failures==1U && !l_running && failure_checkpoint==BSP_FAULT_STAGE_IWDG_LSI);
    resetModel();rcc.CSR=RCC_CSR_LSIRDY;stuck=true;BSP_watchdogStart();updateRegisters();
    CHECK(failures==2U && l_running && !BSP_watchdogHealthy() && !reload_order);
    CHECK(failure_checkpoint==BSP_FAULT_STAGE_IWDG_UPDATE);
    watchdog.KR=0U;BSP_watchdogFeed();CHECK(!watchdog.KR);
    puts("PASS real IWDG: old unstarted update stalls; start-before-unlock/config synchronizes and reloads; debug freeze precedes start");
    puts("PASS real IWDG: bounded LSI/update failures; active failed watchdog cannot be fed");return 0;
}
