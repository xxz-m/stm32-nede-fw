/* BSP层：STM32F103后备域与RTC计数器；LSE=32768Hz，QV，无HAL阻塞等待。
 * RCC时钟选择同步登记于.ioc；不改变SysTick/TIM1，不使能RTC中断。
 * NOTE (用户2026-10-17确认)：晶振已焊，VBAT只有主电源；断电后需平台重新校时。 */
#include "bsp_rtc.h"
#include "app_config.h"
#include "stm32f1xx_hal.h"
static uint8_t l_phase;
static bool l_setting;
void BSP_rtcInit(void) {
    RCC->APB1ENR |= RCC_APB1ENR_PWREN|RCC_APB1ENR_BKPEN;
    PWR->CR |= PWR_CR_DBP;
    RCC->BDCR |= RCC_BDCR_LSEON;
    l_phase=1U; l_setting=false;
}
void BSP_rtcProcess(void) {
    if(l_phase==1U) {
        if((RCC->BDCR&RCC_BDCR_LSERDY)==0U) { return; }
        if((RCC->BDCR&RCC_BDCR_RTCSEL)!=0U && (RCC->BDCR&RCC_BDCR_RTCSEL)!=RCC_BDCR_RTCSEL_LSE) { return; }
        RCC->BDCR |= RCC_BDCR_RTCSEL_LSE|RCC_BDCR_RTCEN;
        RTC->CRL &= ~RTC_CRL_RSF; l_phase=2U; return;
    }
    if(l_phase==2U) {
        if((RTC->CRL&(RTC_CRL_RSF|RTC_CRL_RTOFF))!=(RTC_CRL_RSF|RTC_CRL_RTOFF)) { return; }
        l_phase=3U;
    }
    if(l_setting && (RTC->CRL&RTC_CRL_RTOFF)!=0U) {
        /* 提交完成后才声明有效；配置途中复位不能继承半写计数器。 */
        BKP->DR1=APP_CFG_RTC_VALID_MAGIC; l_setting=false;
    }
}
bool BSP_rtcNowMs(uint64_t *out) {
    unsigned attempt;
    BSP_rtcProcess();
    if(!out || l_phase!=3U || l_setting || BKP->DR1!=APP_CFG_RTC_VALID_MAGIC || BKP->DR2>=1000U) { return false; }
    for(attempt=0;attempt<3U;++attempt) {
        uint32_t high=RTC->CNTH, low=RTC->CNTL;
        uint32_t div=(RTC->DIVH<<16U)|RTC->DIVL;
        uint32_t high2=RTC->CNTH, low2=RTC->CNTL;
        if(high==high2 && low==low2 && div<=APP_CFG_RTC_PRESCALER) {
            uint64_t time=((uint64_t)(high<<16U|low))*1000U+BKP->DR2+
                ((APP_CFG_RTC_PRESCALER-div)*1000U)/(APP_CFG_RTC_PRESCALER+1U);
            if(time<APP_CFG_TIME_MIN_MS || time>=APP_CFG_TIME_MAX_MS) { return false; }
            *out=time; return true;
        }
    }
    return false;
}
bool BSP_rtcSetMs(uint64_t time) {
    uint32_t seconds;
    BSP_rtcProcess();
    if(time<APP_CFG_TIME_MIN_MS || time>=APP_CFG_TIME_MAX_MS || l_phase!=3U || l_setting || (RTC->CRL&RTC_CRL_RTOFF)==0U) { return false; }
    seconds=(uint32_t)(time/1000U);
    BKP->DR1=0U; RTC->CRL |= RTC_CRL_CNF;
    RTC->PRLH=0U; RTC->PRLL=APP_CFG_RTC_PRESCALER;
    RTC->CNTH=seconds>>16U; RTC->CNTL=seconds&0xFFFFU; BKP->DR2=(uint32_t)(time%1000U);
    RTC->CRL &= ~RTC_CRL_CNF; l_setting=true; return true;
}
