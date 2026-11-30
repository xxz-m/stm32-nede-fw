/* BSP层：STM32F103后备域与RTC计数器；LSI标称40 kHz，QV，无HAL阻塞等待。
 * RCC与RTC闹钟中断登记于.ioc；闹钟仅投递唤醒通知。
 * NOTE (RTC使用LSI)：主电源断开后需要重新联网校时。 */
#include "bsp_rtc.h"
#include "bsp_power.h"
#include "app_config.h"
#include "stm32f1xx_hal.h"
static uint8_t l_phase;
static bool l_setting;
static bool l_rawSetting, l_alarm;
void BSP_rtcInit(void) {
    uint32_t source;
    RCC->APB1ENR |= RCC_APB1ENR_PWREN|RCC_APB1ENR_BKPEN;
    PWR->CR |= PWR_CR_DBP;
    RCC->CSR |= RCC_CSR_LSION;
    source=RCC->BDCR&RCC_BDCR_RTCSEL;
    if(source!=0U && source!=RCC_BDCR_RTCSEL_LSI) {
        /* NOTE (旧固件迁移)：RTCSEL只能在复位后备域后改写，旧UTC和票随之失效。 */
        RCC->BDCR=RCC_BDCR_BDRST;
        RCC->BDCR=0U;
    } else {
        RCC->BDCR &= ~RCC_BDCR_LSEON;
    }
    l_phase=1U; l_setting=false; l_rawSetting=false; l_alarm=false;
    RTC->CRH &= ~RTC_CRH_ALRIE;
    HAL_NVIC_SetPriority(RTC_Alarm_IRQn,5U,0U);
    HAL_NVIC_EnableIRQ(RTC_Alarm_IRQn);
}
void BSP_rtcProcess(void) {
    if(l_phase==1U) {
        if((RCC->CSR&RCC_CSR_LSIRDY)==0U) { return; }
        RCC->BDCR |= RCC_BDCR_RTCSEL_LSI|RCC_BDCR_RTCEN;
        RTC->CRL &= ~RTC_CRL_RSF; l_phase=2U; return;
    }
    if(l_phase==2U) {
        if((RTC->CRL&(RTC_CRL_RSF|RTC_CRL_RTOFF))!=(RTC_CRL_RSF|RTC_CRL_RTOFF)) { return; }
        l_phase=3U;
        if(BKP->DR1!=APP_CFG_RTC_VALID_MAGIC) {
            /* NOTE (冷启动)：未校准UTC也先建立1Hz相对计数，不伪造时间有效标记。 */
            RTC->CRL |= RTC_CRL_CNF;
            RTC->PRLH=0U; RTC->PRLL=APP_CFG_RTC_PRESCALER;
            RTC->CRL &= ~RTC_CRL_CNF; l_rawSetting=true;
        }
    }
    if(l_rawSetting && (RTC->CRL&RTC_CRL_RTOFF)!=0U) { l_rawSetting=false; }
    if(l_setting && (RTC->CRL&RTC_CRL_RTOFF)!=0U) {
        /* 提交完成后才声明有效；配置途中复位不能继承半写计数器。 */
        BKP->DR1=APP_CFG_RTC_VALID_MAGIC; l_setting=false;
    }
}
bool BSP_rtcNowMs(uint64_t *out) {
    unsigned attempt;
    BSP_rtcProcess();
    if(!out || l_phase!=3U || l_setting || l_rawSetting || BKP->DR1!=APP_CFG_RTC_VALID_MAGIC || BKP->DR2>=1000U) { return false; }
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
    if(time<APP_CFG_TIME_MIN_MS || time>=APP_CFG_TIME_MAX_MS || l_phase!=3U || l_setting || l_rawSetting || (RTC->CRL&RTC_CRL_RTOFF)==0U) { return false; }
    BSP_rtcWakeCancel();
    seconds=(uint32_t)(time/1000U);
    BKP->DR1=0U; RTC->CRL |= RTC_CRL_CNF;
    RTC->PRLH=0U; RTC->PRLL=APP_CFG_RTC_PRESCALER;
    RTC->CNTH=seconds>>16U; RTC->CNTL=seconds&0xFFFFU; BKP->DR2=(uint32_t)(time%1000U);
    RTC->CRL &= ~RTC_CRL_CNF; l_setting=true; return true;
}

bool BSP_rtcRelativeMs(uint64_t *out) {
    unsigned i;
    if(!out || l_phase!=3U || l_setting || l_rawSetting ||
       (RCC->CSR&RCC_CSR_LSIRDY)==0U) { return false; }
    for(i=0U;i<3U;++i) {
        uint32_t h=RTC->CNTH,l=RTC->CNTL,d=(RTC->DIVH<<16U)|RTC->DIVL;
        if(h==RTC->CNTH && l==RTC->CNTL && d<=APP_CFG_RTC_PRESCALER) {
            *out=((uint64_t)(h<<16U|l))*1000U+
                ((APP_CFG_RTC_PRESCALER-d)*1000U)/(APP_CFG_RTC_PRESCALER+1U);
            return true;
        }
    }
    return false;
}
static bool armTarget(uint32_t target) {
    RTC->CRH &= ~RTC_CRH_ALRIE;
    RTC->CRL &= ~RTC_CRL_ALRF;
    EXTI->PR=EXTI_PR_PR17;
    EXTI->RTSR |= EXTI_RTSR_TR17; EXTI->FTSR &= ~EXTI_FTSR_TR17;
    EXTI->IMR |= EXTI_IMR_MR17;
    RTC->CRL |= RTC_CRL_CNF;
    RTC->ALRH=target>>16U; RTC->ALRL=target&0xFFFFU;
    RTC->CRL &= ~RTC_CRL_CNF;
    RTC->CRH |= RTC_CRH_ALRIE; l_alarm=true;
    return true;
}
bool BSP_rtcWakeArm(uint32_t delay) {
    uint64_t raw; uint32_t target;
    if(l_alarm) { return true; } /* 前一次闹钟写入尚在同步时等待下一次空闲。 */
    if(delay<APP_CFG_STOP_MIN_MS || !BSP_rtcRelativeMs(&raw) ||
       (RTC->CRL&RTC_CRL_RTOFF)==0U) { return false; }
    /* 秒闹钟提前1~2秒，最后不足2秒留给运行期时基，避免迟到采样。 */
    target=(uint32_t)(raw/1000U)+delay/1000U-1U;
    return armTarget(target);
}
bool BSP_rtcWakeArmAt(uint64_t deadline) {
    uint64_t raw;
    if(l_alarm) { return true; }
    if(!BSP_rtcRelativeMs(&raw) || raw>=deadline || deadline-raw>APP_CFG_RESET_SLEEP_MAX_MS ||
       (RTC->CRL&RTC_CRL_RTOFF)==0U) { return false; }
    return armTarget((uint32_t)((deadline+999U)/1000U));
}

bool BSP_rtcWakeReady(void) { return l_alarm && (RTC->CRL&RTC_CRL_RTOFF)!=0U; }
void BSP_rtcWakeCancel(void) { RTC->CRH &= ~RTC_CRH_ALRIE; l_alarm=false; }
/** @brief RTC闹钟仅记录唤醒原因；单次闹钟不在ISR重新装载。 */
void RTC_Alarm_IRQHandler(void) {
    if((RTC->CRL&RTC_CRL_ALRF)!=0U) {
        RTC->CRL &= ~RTC_CRL_ALRF; EXTI->PR=EXTI_PR_PR17;
        BSP_rtcWakeCancel(); BSP_powerWakeIsr(BSP_WAKE_RTC);
    }
}
