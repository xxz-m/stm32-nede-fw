/* 主机模型：执行真实复位休眠票、后备寄存器和最早启动路径；不替代实板电流验收。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsp.h"
#define BSP_H
#define __STM32F1xx_HAL_H
#include "bsp_reset_sleep_internal.h"
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"RESET SLEEP FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
typedef struct { uint32_t CSR,APB1ENR,APB2ENR; } RccModel;
typedef struct { uint32_t CR; } PwrModel;
typedef struct { uint32_t CRL; } RtcModel;
typedef struct { uint32_t PR; } ExtiModel;
typedef struct { uint32_t OBR; } FlashModel;
typedef struct { uint32_t CRL,CRH,ODR,BSRR; } GPIO_TypeDef;
static RccModel rcc;
static PwrModel pwr;
static RtcModel rtc;
static ExtiModel exti;
static FlashModel flash;
static GPIO_TypeDef gpio[4];
static uint32_t backup_regs[48];
#define RCC (&rcc)
#define PWR (&pwr)
#define RTC (&rtc)
#define EXTI (&exti)
#define FLASH (&flash)
#define GPIOA (&gpio[0])
#define GPIOB (&gpio[1])
#define GPIOC (&gpio[2])
#define GPIOD (&gpio[3])
#define BKP_BASE ((uintptr_t)backup_regs)
#define RCC_APB1ENR_PWREN (1UL<<28)
#define RCC_APB1ENR_BKPEN (1UL<<27)
#define PWR_CR_DBP (1UL<<8)
#define RCC_APB2ENR_AFIOEN 1U
#define RCC_APB2ENR_IOPAEN 4U
#define RCC_APB2ENR_IOPBEN 8U
#define RCC_APB2ENR_IOPCEN 16U
#define RCC_APB2ENR_IOPDEN 32U
#define RCC_CSR_LSION 1U
#define RCC_CSR_SFTRSTF (1UL<<28)
#define RCC_CSR_IWDGRSTF (1UL<<29)
#define RCC_CSR_WWDGRSTF (1UL<<30)
#define RCC_CSR_PORRSTF (1UL<<27)
#define RCC_CSR_LPWRRSTF (1UL<<31)
#define FLASH_OBR_IWDG_SW 4U
#define EXTI_PR_PR15 (1UL<<15)
#define EXTI_PR_PR17 (1UL<<17)
#define RTC_CRL_ALRF 2U
#define RTC_Alarm_IRQn 41U
#define EXTI15_10_IRQn 40U
#define PWR_LOWPOWERREGULATOR_ON 1U
#define PWR_STOPENTRY_WFI 1U
static unsigned primask,stops,button_inits,rtc_inits,raw_checks;
static bool pressed,sw_watchdog=true,healthy=true,raw_ready=true,alarm_ready=true,button_wake,spurious;
static uint64_t raw,alarm;
static uint32_t uptime,slept,restored_uptime,restored_slept;
static unsigned __get_PRIMASK(void) { return primask; }
static void __disable_irq(void) { primask=1U; }
static void __set_PRIMASK(unsigned m) { primask=m; }
static void __DSB(void) {}
static void HAL_NVIC_DisableIRQ(unsigned irq) { CHECK(irq==40U || irq==41U); }
static void NVIC_ClearPendingIRQ(unsigned irq) { CHECK(irq==40U || irq==41U); }
void BSP_buttonInit(void) { ++button_inits; }
bool BSP_buttonIsPressed(void) { return pressed; }
void BSP_rtcInit(void) { ++rtc_inits;rcc.CSR|=RCC_CSR_LSION; }
void BSP_rtcProcess(void) { ++raw_checks; }
bool BSP_rtcRelativeMs(uint64_t *out) { *out=raw;return raw_ready; }
bool BSP_rtcWakeArmAt(uint64_t deadline) { alarm=deadline;exti.PR=0U;return alarm_ready; }
bool BSP_rtcWakeReady(void) { return alarm_ready; }
void BSP_rtcWakeCancel(void) {}
bool BSP_watchdogRunning(void) { return sw_watchdog; }
bool BSP_watchdogHealthy(void) { return healthy; }
uint32_t BSP_uptimeMs(void) { return uptime; }
void BSP_powerDiagnostic(BspPowerDiagnostic *d) { memset(d,0,sizeof(*d));d->slept_ms=slept; }
void BSP_powerRestoreTime(uint32_t up,uint32_t sleep) { restored_uptime=up;restored_slept=sleep; }
static void HAL_PWR_EnterSTOPMode(unsigned regulator,unsigned entry) {
    CHECK(regulator==1U && entry==1U && primask==1U && ++stops<=3U);
    CHECK((rcc.CSR&RCC_CSR_LSION)!=0U);
    if(spurious) { spurious=false;raw+=1000U; }
    else if(button_wake) { raw+=2000U;pressed=true;exti.PR=EXTI_PR_PR15; }
    else { raw=alarm;rtc.CRL|=RTC_CRL_ALRF; }
}
#include "../../bsp/bsp_reset_sleep_ticket.c"
#include "../../bsp/bsp_reset_sleep_io.c"
#include "../../bsp/bsp_reset_sleep.c"
static void resetModel(void) {
    memset(&rcc,0,sizeof(rcc));memset(&exti,0,sizeof(exti));memset(gpio,0,sizeof(gpio));
    memset(backup_regs,0,sizeof(backup_regs));memset(&rtc,0,sizeof(rtc));
    flash.OBR=FLASH_OBR_IWDG_SW;rcc.CSR=RCC_CSR_SFTRSTF;
    gpio[1].CRL=0x20U;gpio[1].CRH=0x22U;gpio[1].ODR=1U<<8U;gpio[2].CRL=0x20U;
    raw=100000U;uptime=40000U;slept=10000U;restored_uptime=restored_slept=0U;
    primask=stops=button_inits=rtc_inits=raw_checks=0U;
    pressed=button_wake=spurious=false;sw_watchdog=healthy=raw_ready=alarm_ready=true;
    l_schedule=l_reportEnabled=l_resumed=l_resumeEnabled=l_button=false;
}
static BspResetSleepTicket prepare(void) {
    BspResetSleepTicket t;BSP_resetSleepSchedule(uptime+1200000U,true);
    CHECK(BSP_resetSleepPrepare(uptime+1200000U));BSP_resetTicketLoad(&t);CHECK(BSP_resetTicketValid(&t));return t;
}
int main(void) {
    BspResetSleepTicket t,bad;uint32_t deadline;bool enabled;unsigned i;
    resetModel();backup_regs[1]=0x55AAU;backup_regs[2]=987U;backup_regs[11]=0x1234U;
    t=prepare();CHECK(sizeof(t)==80U && backup_regs[1]==0x55AAU && backup_regs[2]==987U && backup_regs[11]==0x1234U);
    CHECK(BSP_resetTicketTimeValid(&t,t.started) && !BSP_resetTicketTimeValid(&t,t.started-1U));
    CHECK(!BSP_resetTicketTimeValid(&t,t.started+APP_CFG_RESET_SLEEP_MAX_MS+60001ULL));
    for(i=0U;i<sizeof(t);++i) { bad=t;((uint8_t *)&bad)[i]^=1U;CHECK(!BSP_resetTicketValid(&bad)); }
    bad=t;bad.odr[1]|=1U<<9U;BSP_resetTicketSeal(&bad);CHECK(!BSP_resetTicketValid(&bad));
    bad=t;bad.deadline=t.started-1U;BSP_resetTicketSeal(&bad);CHECK(!BSP_resetTicketValid(&bad));
    bad=t;bad.deadline=t.started+APP_CFG_RESET_SLEEP_MAX_MS+1U;BSP_resetTicketSeal(&bad);CHECK(!BSP_resetTicketValid(&bad));
    bad=t;bad.flags=(bad.flags&3U)|0x0100U;BSP_resetTicketSeal(&bad);CHECK(!BSP_resetTicketValid(&bad));
    BSP_resetTicketClear();BSP_resetTicketLoad(&bad);CHECK(!BSP_resetTicketValid(&bad));
    puts("PASS 80-byte CRC ticket: all-byte corruption, old LSE ticket, unsafe pins, limits, RTC reversal/staleness and DR1/2/control gaps");
    resetModel();t=prepare();memset(gpio,0,sizeof(gpio));rcc.APB2ENR=0U;spurious=true;BSP_resetSleepBoot();
    CHECK(stops==2U && button_inits==1U && raw==t.deadline && !primask && (rcc.CSR&RCC_CSR_LSION));
    CHECK(restored_uptime==1240000U && restored_slept==1210000U);
    CHECK(BSP_resetSleepResume(&deadline,&enabled) && deadline==1240000U && enabled && !BSP_resetSleepButton());
    CHECK(gpio[1].BSRR==((1UL<<8U)|((1UL<<1U|1UL<<9U)<<16U)) && gpio[2].BSRR==(1UL<<17U));
    BSP_resetTicketLoad(&bad);CHECK(!BSP_resetTicketValid(&bad));
    BSP_resetSleepBoot();CHECK(stops==2U && button_inits==1U);
    puts("PASS earliest boot: GPIO off latches before modes, LSI RTC-only STOP/re-sleep, original period/uptime and one-shot consumption");
    resetModel();t=prepare();button_wake=true;BSP_resetSleepBoot();
    CHECK(stops==1U && BSP_resetSleepButton() && restored_uptime==42000U);
    CHECK(BSP_resetSleepResume(&deadline,&enabled) && deadline==1240000U);
    resetModel();t=prepare();pressed=true;BSP_resetSleepBoot();CHECK(!stops && BSP_resetSleepButton());
    puts("PASS button pending/early wake preserves the original scheduled upload deadline");
    for(i=0U;i<5U;++i) {
        resetModel();t=prepare();
        if(i<4U) { rcc.CSR=i==0U?0U:RCC_CSR_SFTRSTF|(i==1U?RCC_CSR_IWDGRSTF:i==2U?RCC_CSR_PORRSTF:RCC_CSR_WWDGRSTF); }
        else { flash.OBR=0U; }
        BSP_resetSleepBoot();CHECK(!stops && !button_inits && !BSP_resetSleepResume(&deadline,&enabled));
        BSP_resetTicketLoad(&bad);CHECK(!BSP_resetTicketValid(&bad));
    }
    resetModel();t=prepare();raw_ready=false;BSP_resetSleepBoot();CHECK(!stops && raw_checks==APP_CFG_RESET_SLEEP_BOOT_GUARD && !primask);
    resetModel();t=prepare();alarm_ready=false;BSP_resetSleepBoot();CHECK(!stops && !primask);
    resetModel();healthy=false;CHECK(!BSP_resetSleepPrepare(uptime+1200000U));healthy=true;flash.OBR=0U;CHECK(!BSP_resetSleepPrepare(uptime+1200000U));
    puts("PASS fault/cold/ordinary reset and hardware-IWDG rejection; bounded RTC/alarm failures and unhealthy prepare rejection");
    puts("reset sleep tests: 4 groups passed");return 0;
}
