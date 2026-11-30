/* BSP层：致命现场捕获，只做固定长度内存写与复位；STM32F103/QV。 */
#include "bsp_fault_internal.h"
#include "bsp.h"
#include "stm32f1xx_hal.h"
#include <string.h>
void BSP_watchdogStart(void);
void BSP_watchdogFail(void);
static uint32_t l_reset;
static bool l_cooldown;
#if defined(__has_include)
#if __has_include("../../MDK-ARM/Objects/fault_build_id.h")
#include "../../MDK-ARM/Objects/fault_build_id.h"
#endif
#endif
#ifndef BSP_FAULT_BUILD_ID
#define BSP_FAULT_BUILD_ID __DATE__ " " __TIME__
#endif
static char const l_build[]=BSP_FAULT_BUILD_ID;
void BSP_faultEarlyInit(void) {
    bool watchdog,cold;
    l_reset=RCC->CSR; watchdog=(l_reset&(RCC_CSR_IWDGRSTF|RCC_CSR_WWDGRSTF))!=0U;
    cold=!watchdog && !(l_reset&RCC_CSR_SFTRSTF) && (l_reset&RCC_CSR_PORRSTF);
    BSP_faultStoreBoot(cold,watchdog,l_reset);
    l_cooldown=BSP_faultRetained.state.streak>=3U;
    memset(BSP_faultRetained.state.live_build,0,32U);
    memcpy(BSP_faultRetained.state.live_build,l_build,sizeof(l_build)>32U?31U:sizeof(l_build));
    BSP_faultCheckpoint(5U,0U,BSP_FAULT_STAGE_BOOT,0U);
    BSP_watchdogStart();
}
void BSP_faultCheckpoint(uint32_t owner,uint32_t signal,uint32_t stage,uint64_t sequence) {
#if APP_CFG_FAULT_ENABLE != 0U
    BspFaultState *s=&BSP_faultRetained.state;
    s->live.owner=owner; s->live.signal=signal; s->live.stage=stage; s->live.uptime=BSP_uptimeMs();
    if(sequence) { s->live.sequence_lo=(uint32_t)sequence; s->live.sequence_hi=(uint32_t)(sequence>>32U); }
    if(stage!=BSP_FAULT_STAGE_EVENT) { s->trace[0]=s->live; }
#else
    (void)owner;(void)signal;(void)stage;(void)sequence;
#endif
}
void BSP_faultHealthy(void) { BSP_faultRetained.state.streak=0U; }
uint32_t BSP_faultCooldownMs(uint32_t period) { return l_cooldown?(period>APP_CFG_FAULT_COOLDOWN_MS?period:APP_CFG_FAULT_COOLDOWN_MS):0U; }
static void baseRecord(BspFaultRecord *r,uint32_t reason) {
    BspFaultContext const *c=&BSP_faultRetained.state.live;
    memset(r,0,sizeof(*r)); r->reason=reason; r->reset=l_reset;
    r->uptime=c->uptime; r->owner=c->owner; r->signal=c->signal; r->stage=c->stage;
    r->sequence_lo=c->sequence_lo; r->sequence_hi=c->sequence_hi;
    memcpy(r->build,l_build,sizeof(l_build)>sizeof(r->build)?sizeof(r->build)-1U:sizeof(l_build));
}
/** @brief 健康超时先留证据，再停止喂狗；中断仍能跑也不能续命。 */
void BSP_faultWatchdog(uint32_t missing) {
    BspFaultRecord r;
    if(!BSP_watchdogHealthy()) { return; }
    baseRecord(&r,BSP_FAULT_HEALTH); r.line=missing;
#if APP_CFG_FAULT_ENABLE != 0U
    BSP_faultStoreCommit(&r);
#endif
    BSP_faultRetained.state.fatal_pending=1U; BSP_watchdogFail();
}
/** @brief 异常栈已切换；越界/入栈失败时不解引用原栈。 */
__attribute__((noreturn)) void BSP_faultCapture(uint32_t *frame,uint32_t exc,uint32_t reason) {
    BspFaultRecord r; uintptr_t address=(uintptr_t)frame;
    __disable_irq();
    if(BSP_faultRetained.state.fatal_pending==2U) { NVIC_SystemReset(); }
    BSP_faultRetained.state.fatal_pending=2U;
    baseRecord(&r,reason); r.sp=(uint32_t)address; r.exc_return=exc;
    r.cfsr=SCB->CFSR; r.hfsr=SCB->HFSR; r.dfsr=SCB->DFSR; r.afsr=SCB->AFSR;
    r.mmfar=SCB->MMFAR; r.bfar=SCB->BFAR;
    if(BSP_faultFrameValid((uint32_t)address,exc,r.cfsr)) {
        unsigned i; for(i=0U;i<8U;++i) { r.registers[i]=frame[i]; }
        r.pc=frame[6]; r.lr=frame[5]; r.flags=1U;
    }
#if APP_CFG_FAULT_ENABLE != 0U
    BSP_faultStoreCommit(&r); BSP_faultRetained.state.fatal_pending=1U;
#endif
    __DSB(); NVIC_SystemReset(); for(;;) { }
}
/* NOTE (入口)：Core用户区只作B跳转，保留EXC_RETURN；独立异常栈顶为保留区末尾。 */
#define FAULT_ENTRY(name,kind) \
__attribute__((naked,noreturn)) void name(void) { \
    __asm volatile("cpsid i\n tst lr,#4\n ite eq\n mrseq r0,msp\n mrsne r0,psp\n mov r1,lr\n movs r2,%0\n ldr r3,=BSP_faultRetained+1024\n msr msp,r3\n b BSP_faultCapture"::"I"(kind)); }
FAULT_ENTRY(BSP_faultHardEntry,BSP_FAULT_HARD)
FAULT_ENTRY(BSP_faultMemoryEntry,BSP_FAULT_MEMORY)
FAULT_ENTRY(BSP_faultBusEntry,BSP_FAULT_BUS)
FAULT_ENTRY(BSP_faultUsageEntry,BSP_FAULT_USAGE)
FAULT_ENTRY(BSP_faultNmiEntry,BSP_FAULT_NMI)
/** @brief 断言保存固定长度模块名/行号；不格式化，不依赖UART排空。 */
__attribute__((noreturn)) void BSP_faultAssertCapture(char const *module,uint32_t line) {
    BspFaultRecord r; unsigned i; uintptr_t p=(uintptr_t)module;
    if(BSP_faultRetained.state.fatal_pending==2U) { NVIC_SystemReset(); }
    BSP_faultRetained.state.fatal_pending=2U;
    baseRecord(&r,BSP_FAULT_ASSERT); r.line=line;
    if(p>=0x08000000UL && p<0x08040000UL) {
        for(i=0U;i<sizeof(r.module)-1U && p+i<0x08040000UL && module[i];++i) { r.module[i]=module[i]; }
    }
#if APP_CFG_FAULT_ENABLE != 0U
    BSP_faultStoreCommit(&r); BSP_faultRetained.state.fatal_pending=1U;
#endif
    __DSB(); NVIC_SystemReset(); for(;;) { }
}
__attribute__((naked)) void BSP_faultAssert(char const *module,uint32_t line) {
    __asm volatile("cpsid i\n ldr r2,=BSP_faultRetained+1024\n msr msp,r2\n b BSP_faultAssertCapture");
}
__attribute__((naked)) void BSP_faultHal(void) {
    __asm volatile("cpsid i\n mrs r0,msp\n movs r1,#0\n movs r2,#7\n ldr r3,=BSP_faultRetained+1024\n msr msp,r3\n b BSP_faultCapture");
}
bool BSP_faultTest(char const *kind) {
#if APP_CFG_FAULT_TEST_ENABLE != 0U
    if(strcmp(kind,"HARDFAULT")==0) { __asm volatile("udf #0"); }
    if(strcmp(kind,"ASSERT")==0) { BSP_faultAssert("fault-test",1U); }
    if(strcmp(kind,"HANG")==0) {
        /* 只停QP节拍，TIM1/串口中断继续，验证不能靠中断无条件喂狗。 */
        SysTick->CTRL=0U; for(;;) { __NOP(); }
    }
#else
    (void)kind;
#endif
    return false;
}
