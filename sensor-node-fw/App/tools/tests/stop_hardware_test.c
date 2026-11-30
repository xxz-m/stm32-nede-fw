/* 主机验证层：执行真实BSP STOP/时钟恢复，寄存器读写模型不代替实板。 */
#include "bsp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"STOP HW FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
#define __STM32F1xx_HAL_H
#define __I2C_H__
#define BSP_H
#define __STM32F1XX_H
typedef struct { volatile uint32_t CR,CFGR,AHBENR,APB1ENR,APB2ENR,BDCR; } TestRcc;
typedef struct { volatile uint32_t CRL; } TestRtc;
typedef struct { volatile uint32_t PR; } TestExti;
typedef struct { volatile uint32_t ISPR[2],ISER[2]; } TestNvic;
typedef struct { volatile uint32_t ICSR; } TestScb;
typedef struct { volatile uint32_t CTRL,VAL; } TestSystick;
typedef struct { volatile uint32_t CYCCNT,CTRL; } TestDwt;
typedef struct { volatile uint32_t DEMCR; } TestDebug;
typedef struct { volatile uint32_t ACR; } TestFlash;
static TestRcc rcc; static TestRtc rtc; static TestExti exti; static TestNvic nvic;
static TestScb scb; static TestSystick mockTick; static TestDwt dwt; static TestDebug debug;
static TestFlash flash;
static bool fail_hse,fail_pll,fail_sync;
#define RCC_CR_HSION 1U
#define RCC_CR_HSIRDY 2U
#define RCC_CR_HSEON (1UL<<16)
#define RCC_CR_HSERDY (1UL<<17)
#define RCC_CR_PLLON (1UL<<24)
#define RCC_CR_PLLRDY (1UL<<25)
#define RCC_CFGR_SW 3U
#define RCC_CFGR_SW_HSI 0U
#define RCC_CFGR_SW_PLL 2U
#define RCC_CFGR_SWS 12U
#define RCC_CFGR_SWS_HSI 0U
#define RCC_CFGR_SWS_PLL 8U
#define RCC_CFGR_HPRE 0xF0U
#define RCC_CFGR_PPRE1 0x700U
#define RCC_CFGR_PPRE1_DIV2 0x400U
#define RCC_CFGR_PPRE2 0x3800U
#define RCC_CFGR_PLLSRC 0x10000U
#define RCC_CFGR_PLLXTPRE 0x20000U
#define RCC_CFGR_PLLMULL 0x3C0000U
#define RCC_CFGR_PLLMULL6 0x100000U
#define FLASH_ACR_LATENCY 7U
#define FLASH_ACR_LATENCY_1 1U
#define RTC_CRL_RSF 8U
#define RTC_CRL_ALRF 2U
#define EXTI_PR_PR15 (1UL<<15)
#define EXTI_PR_PR17 (1UL<<17)
#define SCB_ICSR_PENDSTSET_Msk (1UL<<26)
#define SCB_ICSR_PENDSVSET_Msk (1UL<<28)
#define CoreDebug_DEMCR_TRCENA_Msk (1UL<<24)
#define DWT_CTRL_CYCCNTENA_Msk 1U
#define RTC_Alarm_IRQn 41U
#define EXTI15_10_IRQn 40U
#define SysTick_IRQn 15U
#define PWR_LOWPOWERREGULATOR_ON 1U
#define PWR_STOPENTRY_WFI 1U
#define HAL_OK 0U
static TestRcc *rccAccess(void) {
    if(rcc.CR&RCC_CR_HSION) { rcc.CR |= RCC_CR_HSIRDY; }
    if((rcc.CR&RCC_CR_HSEON) && !fail_hse) { rcc.CR |= RCC_CR_HSERDY; } else { rcc.CR &= ~RCC_CR_HSERDY; }
    if((rcc.CR&RCC_CR_PLLON) && !fail_pll) { rcc.CR |= RCC_CR_PLLRDY; } else { rcc.CR &= ~RCC_CR_PLLRDY; }
    rcc.CFGR=(rcc.CFGR&~RCC_CFGR_SWS)|((rcc.CFGR&RCC_CFGR_SW)<<2);
    return &rcc;
}
static TestRtc *rtcAccess(void) { if(!fail_sync) { rtc.CRL|=RTC_CRL_RSF; } return &rtc; }
#define RCC rccAccess()
#define RTC rtcAccess()
#define EXTI (&exti)
#define NVIC (&nvic)
#define SCB (&scb)
#define SysTick (&mockTick)
#define DWT (&dwt)
#define CoreDebug (&debug)
#define FLASH (&flash)
#define MODIFY_REG(reg,clear,set) ((reg)=((reg)&~(clear))|(set))
#include "stop_io_test.c"
#ifdef TEST_WATCHDOG_MAINT
static bool watchdog_on,watchdog_ok=true;static unsigned watchdog_feeds;
bool BSP_watchdogRunning(void) { return watchdog_on; }
bool BSP_watchdogHealthy(void) { return watchdog_ok; }
void BSP_watchdogFeed(void) { ++watchdog_feeds; }
void BSP_faultHealthy(void) { }
#endif
static unsigned irq_mask,basepri,timer_init,uart_restore,i2c_restore,notices,stops,wfis;
#if APP_CFG_I2C_ENABLE != 0U
static unsigned hi2c1;
#endif
static uint32_t hal_ms=1234U,sleep_ms=60000U,wake_kind=BSP_WAKE_RTC,configured_mockTick;
static uint64_t raw_ms=100000U;
static bool spi_busy,i2c_busy,adc_idle=true,uart_idle=true,links_idle=true,pressed;
static bool timers,alarm,alarm_ok=true,raw_ok=true,uart_ok=true,skip_stop,tick_suspended;
uint32_t SystemCoreClock=48000000U;
static void SystemCoreClockUpdate(void) { SystemCoreClock=((RCC->CFGR&RCC_CFGR_SWS)==RCC_CFGR_SWS_PLL)?48000000U:8000000U; }
static unsigned HAL_InitTick(unsigned priority) { CHECK(priority>=3U); ++timer_init; return HAL_OK; }
static unsigned HAL_SYSTICK_Config(uint32_t reload) { configured_mockTick=reload; return 0U; }
static void HAL_NVIC_SetPriority(unsigned irq,unsigned p,unsigned sub) { (void)irq;(void)sub; CHECK(p>=3U); }
#if APP_CFG_I2C_ENABLE != 0U
static unsigned HAL_I2C_Init(unsigned *handle) { CHECK(handle==&hi2c1); ++i2c_restore; return HAL_OK; }
#endif
#define __get_PRIMASK() irq_mask
#define __disable_irq() ((void)(irq_mask=1U))
#define __enable_irq() ((void)(irq_mask=0U))
#define __set_PRIMASK(x) ((void)(irq_mask=(x)))
#define QF_INT_ENABLE() ((void)(basepri=0U))
#define QV_CPU_SLEEP() ((void)(++wfis),QF_INT_ENABLE(),__enable_irq())
#define __DSB() ((void)0)
static bool QF_noTimeEvtsActiveX(unsigned rate) { (void)rate; return !timers; }
static void NVIC_ClearPendingIRQ(unsigned irq) { (void)irq; exti.PR=0U; }
static void HAL_SuspendTick(void) { tick_suspended=true; }
static void HAL_ResumeTick(void) { tick_suspended=false; }
static void HAL_PWR_EnterSTOPMode(unsigned regulator,unsigned method) {
    CHECK(regulator==1U && method==1U && irq_mask==1U && !basepri && !mockTick.CTRL && tick_suspended);
#if APP_CFG_STOP_IO_ENABLE != 0U
    CHECK(!(rcc.APB2ENR&(RCC_APB2ENR_SPI1EN|RCC_APB2ENR_ADC1EN)));
    CHECK(!(rcc.APB1ENR&RCC_APB1ENR_I2C1EN) && !(rcc.AHBENR&RCC_AHBENR_DMA1EN));
    CHECK(!(spi1.CR1&SPI_CR1_SPE) && !(i2c1.CR1&I2C_CR1_PE));
#endif
    if(skip_stop) { ++stops; return; }
    ++stops; raw_ms+=sleep_ms;
    /* 模拟STOP退出自动切HSI，同时RTC/按键都可能挂起。 */
    rcc.CFGR &= ~(RCC_CFGR_SW|RCC_CFGR_SWS); rcc.CR &= ~RCC_CR_PLLON;
    if(wake_kind&BSP_WAKE_RTC) { rtc.CRL |= RTC_CRL_ALRF; }
    if(wake_kind&BSP_WAKE_BUTTON) { exti.PR |= EXTI_PR_PR15; pressed=true; }
}
bool BSP_spiIsBusy(void) { return spi_busy; }
bool BSP_i2cIsBusy(void) { return i2c_busy; }
bool BSP_adcIdle(void) { return adc_idle; }
bool BSP_uartIdle(void) { return uart_idle; }
bool BSP_bleUartIdle(void) { return links_idle; }
bool BSP_modemUartIdle(void) { return links_idle; }
bool BSP_buttonIsPressed(void) { return pressed; }
bool BSP_uartStop(bool suspend) { if(!suspend) { ++uart_restore; } return uart_ok; }
bool BSP_rtcRelativeMs(uint64_t *out) { if(!raw_ok) { return false; } *out=raw_ms; return true; }
bool BSP_rtcWakeArm(uint32_t delay) { CHECK(delay>=2000U); alarm=alarm_ok; return alarm_ok; }
bool BSP_rtcWakeReady(void) { return alarm; }
void BSP_rtcWakeCancel(void) { alarm=false; }
#ifdef TEST_RESET_SLEEP_PATH
#undef BSP_resetSleepPrepare
static bool reset_allowed;static unsigned resets;
bool BSP_resetSleepPrepare(uint32_t deadline) {
    CHECK(irq_mask==1U && tick_suspended && !mockTick.CTRL && (int32_t)(deadline-BSP_uptimeMs())>0);
    return reset_allowed;
}
void BSP_systemReset(void) { ++resets; }
#else
void BSP_systemReset(void) { CHECK(false); }
#endif
uint32_t BSP_uptimeMs(void) { return hal_ms+BSP_powerElapsedMs(); }
#include "../../bsp/bsp_clock.c"
#include "../../bsp/bsp_power.c"

static void notice(void) { CHECK(!irq_mask && !basepri); ++notices; }
static void prepare(void) {
    (void)BSP_powerTakeWake();
    pressed=false; exti.PR=rtc.CRL=0U; irq_mask=0U; basepri=0x3FU;
    BSP_powerPrepare(1U,BSP_uptimeMs()+60000U);
}
static void idle(void) { BSP_powerIdle(); CHECK(!irq_mask && !basepri); }
int main(void) {
    unsigned before; uint32_t time; BspPowerDiagnostic diag;
    ioTests(); BSP_powerSetSink(notice); mockTick.CTRL=7U;
    prepare(); timers=true; idle(); CHECK(!stops && wfis==1U); timers=false;
    prepare(); alarm_ok=false; idle(); CHECK(notices && !stops && (BSP_powerTakeWake()&BSP_WAKE_FALLBACK)); alarm_ok=true;
    prepare(); raw_ok=false; idle(); CHECK(!stops); raw_ok=true;
    puts("PASS active QP timer, unavailable raw RTC and alarm failure retain WFI/rebuild notification");
    prepare(); idle(); CHECK(alarm && !stops); spi_busy=true; idle(); CHECK(!stops); spi_busy=false;
    prepare(); alarm=true; i2c_busy=true; idle(); CHECK(!stops); i2c_busy=false;
    prepare(); alarm=true; adc_idle=false; idle(); CHECK(!stops); adc_idle=true;
    prepare(); alarm=true; uart_idle=false; idle(); CHECK(!stops); uart_idle=true;
    prepare(); alarm=true; links_idle=false; idle(); CHECK(!stops); links_idle=true;
    prepare(); alarm=true; exti.PR=EXTI_PR_PR15; idle(); CHECK(!stops);
    puts("PASS actual SPI/I2C/ADC/debug and business UART plus pending-edge final hardware veto");
#if APP_CFG_STOP_IO_ENABLE != 0U
    prepare(); alarm=true; before=uart_restore; i2c1.SR2=I2C_SR2_BUSY; idle(); i2c1.SR2=0U;
    CHECK(!stops && uart_restore==before+1U && !tick_suspended && mockTick.CTRL==7U);
    CHECK(rcc.APB1ENR&RCC_APB1ENR_I2C1EN);
    CHECK(BSP_powerTakeWake()&BSP_WAKE_FALLBACK);
    idle(); irq_mask=1U; BSP_powerDiagnostic(&diag);
    CHECK(diag.blocked==BSP_POWER_BLOCK_I2C_WIRE && !diag.attempts && irq_mask==1U); irq_mask=0U;
    puts("PASS late physical busy cancels after console suspension and restores UART plus both ticks");
#endif
    before=uart_restore;
    prepare(); alarm=true; wake_kind=BSP_WAKE_RTC|BSP_WAKE_BUTTON; time=BSP_uptimeMs(); idle();
    CHECK(stops==1U && BSP_uptimeMs()-time==sleep_ms && SystemCoreClock==48000000U);
    CHECK(configured_mockTick==480000U && mockTick.CTRL==7U && uart_restore==before+1U && !tick_suspended);
    CHECK(BSP_powerTakeWake()==(BSP_WAKE_RTC|BSP_WAKE_BUTTON));
    puts("PASS actual STOP masked restore, simultaneous RTC/button, elapsed compensation and 48MHz 100Hz tick");
    prepare(); alarm=true; skip_stop=true; time=BSP_uptimeMs(); idle(); skip_stop=false;
    CHECK(stops==2U && BSP_uptimeMs()==time && SystemCoreClock==48000000U);
    CHECK(rcc.APB2ENR&RCC_APB2ENR_SPI1EN);
    puts("PASS pending interrupt skips STOP but still restores IO and clock profile before interrupt delivery");
    prepare(); alarm=true; wake_kind=BSP_WAKE_RTC; fail_pll=true; before=i2c_restore; idle();
    CHECK(stops==3U && SystemCoreClock==8000000U && configured_mockTick==80000U && i2c_restore==before+(APP_CFG_I2C_ENABLE?1U:0U));
    CHECK((BSP_powerTakeWake()&BSP_WAKE_CLOCK)!=0U && l_disabled && timer_init==3U);
    BSP_powerDiagnostic(&diag); CHECK(diag.blocked==BSP_POWER_BLOCK_CLOCK && diag.attempts==3U && diag.slept_ms==120000U);
    CHECK(rcc.APB2ENR&RCC_APB2ENR_SPI1EN);
    prepare(); alarm=true; idle(); CHECK(stops==3U && (BSP_powerTakeWake()&BSP_WAKE_CLOCK));
    puts("PASS bounded PLL fault selects HSI/reconfigures clocks and I2C, disables further STOP without reset");
    fail_pll=false; fail_hse=true; CHECK(!BSP_clockRestore() && SystemCoreClock==8000000U);
    fail_hse=false; fail_sync=true; CHECK(!BSP_clockRestore()); fail_sync=false;
    /* 未实际进入STOP时仍是PLL时钟，恢复函数也必须先安全切HSI。 */
    CHECK(BSP_clockRestore() && SystemCoreClock==48000000U);
    puts("PASS HSE/RTC synchronization timeout and skipped-STOP PLL-safe restoration");
    (void)BSP_powerTakeWake(); before=notices;
    BSP_powerWakeIsr(BSP_WAKE_BUTTON); BSP_powerWakeIsr(BSP_WAKE_RELEASE); BSP_powerWakeIsr(BSP_WAKE_RTC);
    CHECK(notices==before+1U && BSP_powerTakeWake()==(BSP_WAKE_BUTTON|BSP_WAKE_RELEASE|BSP_WAKE_RTC));
    puts("PASS IRQ wake coalescing preserves causes without bouncing-event queue flood");
#ifdef TEST_WATCHDOG_MAINT
    l_disabled=false;watchdog_on=true;sleep_ms=9000U;wake_kind=BSP_WAKE_RTC;
    prepare();alarm=true;before=notices;time=BSP_uptimeMs();idle();
    CHECK(notices==before && watchdog_feeds==1U && l_prepared && BSP_uptimeMs()-time==9000U);
    idle();CHECK(alarm && notices==before);idle();CHECK(watchdog_feeds==2U && notices==before);
    wake_kind=BSP_WAKE_RTC|BSP_WAKE_BUTTON;alarm=true;idle();
    CHECK(notices==before+1U && watchdog_feeds==2U && !l_prepared);
    (void)BSP_powerTakeWake();
    prepare();alarm=true;wake_kind=BSP_WAKE_RTC;watchdog_ok=false;before=notices;idle();
    CHECK(notices==before+1U && watchdog_feeds==2U);
    watchdog_ok=true;prepare();alarm=true;fail_pll=true;idle();CHECK(watchdog_feeds==2U && l_disabled);fail_pll=false;
    puts("PASS watchdog maintenance: repeated segments keep original permit/deadline without AO fanout; button and clock/unhealthy veto return to normal wake");
#endif
#ifdef TEST_RESET_SLEEP_PATH
    l_disabled=false;reset_allowed=true;prepare();alarm=true;spi_busy=true;before=stops;idle();CHECK(!resets && stops==before);spi_busy=false;
    prepare();alarm=true;BSP_powerIdle();CHECK(resets==1U && stops==before && irq_mask && tick_suspended);
    puts("PASS planned reset runs only after votes, physical idle, UART drain, tick pause and GPIO suspension; busy SPI cannot reset");
#endif
    printf("STOP hardware tests: %u groups passed\n",APP_CFG_STOP_IO_ENABLE?(APP_CFG_I2C_ENABLE?11U:12U):8U); return 0;
}
