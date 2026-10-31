/* BSP层：STM32F103 STOP原子准入及RTC/PB15唤醒；QV，不包含应用头文件。 */
#include "bsp.h"
#include "qpc.h"
#include "stm32f1xx_hal.h"
#include "bsp_power_io.h"
static volatile bool l_prepared;
static bool l_disabled;
static uint32_t l_deadline, l_epoch, l_elapsed;
static volatile uint32_t l_wake;
static volatile bool l_notified;
static BspPowerWakeSink l_sink;

void BSP_powerSetSink(BspPowerWakeSink sink) { l_sink=sink; }
void BSP_powerPrepare(uint32_t epoch, uint32_t deadline) {
    BSP_rtcWakeCancel();
    l_epoch=epoch; l_deadline=deadline; l_prepared=true;
}
void BSP_powerCancel(void) { l_prepared=false; BSP_rtcWakeCancel(); }
uint32_t BSP_powerElapsedMs(void) { return l_elapsed; }
uint32_t BSP_powerTakeWake(void) {
    uint32_t mask=__get_PRIMASK(),wake;
    __disable_irq(); wake=l_wake; l_wake=0U; l_notified=false; __set_PRIMASK(mask); return wake;
}
void BSP_powerWakeIsr(uint32_t reason) {
    l_wake |= reason; l_prepared=false;
    if(l_sink && !l_notified) { l_notified=true; l_sink(); }
}
/** @brief 已准备的作业若无法STOP，唤回AO重建期限事件，防止永远无定时器。 */
static void fallback(uint32_t reason) {
    l_prepared=false; l_wake |= reason; BSP_rtcWakeCancel();
    QF_INT_ENABLE(); __enable_irq();
    if(l_sink && !l_notified) { l_notified=true; l_sink(); }
}
/** @brief 最后复核外设与待处理中断；应用业务许可不能代替真实硬件空闲。 */
static bool hardwareIdle(void) {
    bool links=true;
#if APP_CFG_BLE_ENABLE != 0U
    links=links && BSP_bleUartIdle();
#endif
#if APP_CFG_MODEM_ENABLE != 0U
    links=links && BSP_modemUartIdle();
#endif
    return links && !BSP_spiIsBusy() && !BSP_i2cIsBusy() && BSP_adcIdle() &&
        BSP_uartIdle() && !BSP_buttonIsPressed() &&
        (EXTI->PR&(EXTI_PR_PR15|EXTI_PR_PR17))==0U &&
        (RTC->CRL&RTC_CRL_ALRF)==0U &&
        (NVIC->ISPR[0]&NVIC->ISER[0])==0U && (NVIC->ISPR[1]&NVIC->ISER[1])==0U &&
        (SCB->ICSR&(SCB_ICSR_PENDSTSET_Msk|SCB_ICSR_PENDSVSET_Msk))==0U;
}
void BSP_powerIdle(void) {
    uint64_t before,after; uint32_t now,remaining,systick;
    bool clock_ok;
    (void)l_epoch;
    if(l_disabled && l_prepared) { fallback(BSP_WAKE_CLOCK); return; }
    if(APP_CFG_STOP_ENABLE==0U || !l_prepared || !QF_noTimeEvtsActiveX(0U)) {
        QV_CPU_SLEEP(); return;
    }
    now=BSP_uptimeMs(); remaining=l_deadline-now;
    if((int32_t)remaining<(int32_t)APP_CFG_STOP_MIN_MS || !BSP_rtcRelativeMs(&before)) {
        fallback(BSP_WAKE_FALLBACK); return;
    }
    if(!BSP_rtcWakeReady()) {
        if(!BSP_rtcWakeArm(remaining)) { fallback(BSP_WAKE_FALLBACK); return; }
        QV_CPU_SLEEP(); return; /* RTC写入完成由下一次空闲检查，不忙等。 */
    }
    __disable_irq(); QF_INT_ENABLE();
    if(!l_prepared || !hardwareIdle() || !BSP_rtcRelativeMs(&before)) {
        fallback(BSP_WAKE_FALLBACK); return;
    }
    if(!BSP_uartStop(true)) { fallback(BSP_WAKE_FALLBACK); return; }
    systick=SysTick->CTRL; SysTick->CTRL=0U; HAL_SuspendTick();
    if(!BSP_powerIoSuspend()) {
        HAL_ResumeTick(); SysTick->VAL=0U; SysTick->CTRL=systick;
        if(!BSP_uartStop(false)) { l_disabled=true; }
        fallback(l_disabled?BSP_WAKE_CLOCK:BSP_WAKE_FALLBACK); return;
    }
    /* PRIMASK保持关闭，挂起中断使WFI退出后先恢复时钟，再运行ISR。 */
    __DSB(); HAL_PWR_EnterSTOPMode(PWR_LOWPOWERREGULATOR_ON,PWR_STOPENTRY_WFI);
    BSP_powerIoResume();
    clock_ok=BSP_clockRestore();
    if(BSP_rtcRelativeMs(&after) && after>=before && after-before<=1800000ULL) {
        l_elapsed+=(uint32_t)(after-before);
    } else { clock_ok=false; }
    if((RTC->CRL&RTC_CRL_ALRF)!=0U) { l_wake |= BSP_WAKE_RTC; RTC->CRL &= ~RTC_CRL_ALRF; }
    if((EXTI->PR&EXTI_PR_PR15)!=0U) {
        l_wake |= BSP_buttonIsPressed()?BSP_WAKE_BUTTON:BSP_WAKE_RELEASE;
    }
    EXTI->PR=EXTI_PR_PR15|EXTI_PR_PR17;
    NVIC_ClearPendingIRQ(RTC_Alarm_IRQn); NVIC_ClearPendingIRQ(EXTI15_10_IRQn);
    BSP_rtcWakeCancel();
    if(!BSP_uartStop(false)) { clock_ok=false; }
    HAL_ResumeTick(); SysTick->VAL=0U; SysTick->CTRL=systick;
    if(!clock_ok) { l_disabled=true; l_wake |= BSP_WAKE_CLOCK; }
    fallback(l_wake?0U:BSP_WAKE_FALLBACK);
}
