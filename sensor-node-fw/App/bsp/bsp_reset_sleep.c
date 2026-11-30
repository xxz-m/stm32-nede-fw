/* BSP层：计划复位后最小STOP启动，不装配QP、不初始化UART/SPI/器件；STM32F103。 */
#include "bsp.h"
#include "bsp_reset_sleep_internal.h"
#include "stm32f1xx_hal.h"
#include <string.h>
static uint32_t l_reportDeadline,l_resumeDeadline;
static bool l_schedule,l_reportEnabled,l_resumed,l_resumeEnabled,l_button;
void BSP_resetSleepSchedule(uint32_t deadline,bool enabled) { l_schedule=true;l_reportDeadline=deadline;l_reportEnabled=enabled; }
bool BSP_resetSleepResume(uint32_t *deadline,bool *enabled) {
    if(!l_resumed || !deadline || !enabled) { return false; }
    *deadline=l_resumeDeadline;*enabled=l_resumeEnabled;return true;
}
bool BSP_resetSleepButton(void) { return l_button; }
bool BSP_resetSleepPrepare(uint32_t deadline) {
#if APP_CFG_RESET_SLEEP_ENABLE != 0U && APP_CFG_STOP_ENABLE != 0U
    BspResetSleepTicket t;BspPowerDiagnostic d;uint64_t raw;uint32_t now=BSP_uptimeMs(),remaining=deadline-now;
    if(!BSP_watchdogRunning() || !BSP_watchdogHealthy() || !BSP_resetSleepSoftwareWatchdog() ||
       (int32_t)remaining<(int32_t)APP_CFG_STOP_MIN_MS || remaining>APP_CFG_RESET_SLEEP_MAX_MS || !BSP_rtcRelativeMs(&raw)) { return false; }
    memset(&t,0,sizeof(t));t.flags=RESET_SLEEP_VERSION|(l_schedule?RESET_SLEEP_SCHEDULE:0U)|(l_reportEnabled?RESET_SLEEP_REPORT:0U);
    t.started=raw;t.deadline=raw+remaining;t.uptime=now;t.report_deadline=l_reportDeadline;
    BSP_powerDiagnostic(&d);t.slept=d.slept_ms;BSP_resetSleepSavePins(&t);BSP_resetTicketSeal(&t);
    if(!BSP_resetTicketValid(&t)) { return false; }
    BSP_resetTicketSave(&t);return true;
#else
    (void)deadline;return false;
#endif
}
#if APP_CFG_RESET_SLEEP_ENABLE != 0U && APP_CFG_STOP_ENABLE != 0U
/** @brief HSI早期启动没有HAL tick；RTC同步有固定循环上限，不能原地无限等待。 */
static bool rawReady(uint64_t *raw) {
    uint32_t guard=APP_CFG_RESET_SLEEP_BOOT_GUARD;
    while(guard--) { BSP_rtcProcess();if(BSP_rtcRelativeMs(raw)) { return true; } }
    return false;
}
static bool alarmReady(void) {
    uint32_t guard=APP_CFG_RESET_SLEEP_BOOT_GUARD;
    while(guard--) { if(BSP_rtcWakeReady()) { return true; } }
    return false;
}
#endif
void BSP_resetSleepBoot(void) {
#if APP_CFG_RESET_SLEEP_ENABLE != 0U && APP_CFG_STOP_ENABLE != 0U
    BspResetSleepTicket t;uint64_t raw;uint32_t mask,reset=RCC->CSR;bool completed=false;
    BSP_resetTicketLoad(&t);
    /* 标记先消费：外部/故障/看门狗复位或坏CRC都不能反复复用旧休眠票。 */
    BSP_resetTicketClear();
    if(!(reset&RCC_CSR_SFTRSTF) || (reset&(RCC_CSR_IWDGRSTF|RCC_CSR_WWDGRSTF|RCC_CSR_PORRSTF|RCC_CSR_LPWRRSTF)) ||
       !BSP_resetSleepSoftwareWatchdog() || !BSP_resetTicketValid(&t)) { return; }
    mask=__get_PRIMASK();__disable_irq();
    /* 软件复位已停止IWDG；这里只恢复RTC所用的LSI，给STOP闹钟供时。 */
    BSP_resetSleepRestorePins(&t);BSP_buttonInit();BSP_rtcInit();
    if(!rawReady(&raw) || !BSP_resetTicketTimeValid(&t,raw)) { goto finish; }
    for(;;) {
        if(BSP_buttonIsPressed() || (EXTI->PR&EXTI_PR_PR15)) { l_button=true;completed=true;break; }
        if(raw>=t.deadline) { completed=true;break; }
        /* 用向上取整的绝对秒闹钟，避免提前1～2秒醒来后忙等或初始化业务。 */
        if(!BSP_rtcWakeArmAt(t.deadline) || !alarmReady()) { break; }
        RCC->APB2ENR&=RCC_APB2ENR_AFIOEN|RCC_APB2ENR_IOPAEN|RCC_APB2ENR_IOPBEN;
        __DSB();HAL_PWR_EnterSTOPMode(PWR_LOWPOWERREGULATOR_ON,PWR_STOPENTRY_WFI);
        /* PRIMASK保持关闭，先读取唤醒原因，不让早期ISR进入尚未启动的QP。 */
        if(BSP_buttonIsPressed() || (EXTI->PR&EXTI_PR_PR15)) { l_button=true;completed=true; }
        RTC->CRL&=~RTC_CRL_ALRF;EXTI->PR=EXTI_PR_PR17;
        BSP_rtcInit();
        if(!rawReady(&raw)) { break; }
        if(completed) { break; }
    }
    if(completed && BSP_resetTicketTimeValid(&t,raw)) {
        uint32_t elapsed=(uint32_t)(raw-t.started);
        BSP_powerRestoreTime(t.uptime+elapsed,t.slept+elapsed);
        l_resumed=(t.flags&RESET_SLEEP_SCHEDULE)!=0U;l_resumeDeadline=t.report_deadline;
        l_resumeEnabled=(t.flags&RESET_SLEEP_REPORT)!=0U;
    }
finish:
    BSP_rtcWakeCancel();RTC->CRL&=~RTC_CRL_ALRF;EXTI->PR=EXTI_PR_PR15|EXTI_PR_PR17;
    HAL_NVIC_DisableIRQ(RTC_Alarm_IRQn);HAL_NVIC_DisableIRQ(EXTI15_10_IRQn);
    NVIC_ClearPendingIRQ(RTC_Alarm_IRQn);NVIC_ClearPendingIRQ(EXTI15_10_IRQn);
    __set_PRIMASK(mask);
#endif
}
