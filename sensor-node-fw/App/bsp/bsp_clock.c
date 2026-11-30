/* BSP层：STM32F103 STOP后48MHz恢复，QV；来源ST RM0008 RCC/FLASH章节。 */
#include "bsp.h"
#include "stm32f1xx_hal.h"
#include "i2c.h"

/** @brief DWT计周期提供独立于HAL tick的硬期限，附循环上限防DWT异常。 */
static bool waitBits(volatile uint32_t *reg, uint32_t mask, uint32_t value) {
    uint32_t start=DWT->CYCCNT;
    uint32_t cycles=(SystemCoreClock/1000U)*APP_CFG_STOP_CLOCK_TIMEOUT_MS;
    uint32_t guard=cycles;
    while((*reg&mask)!=value) {
        if((uint32_t)(DWT->CYCCNT-start)>=cycles || guard--==0U) { return false; }
    }
    return true;
}
bool BSP_clockRestore(void) {
    bool ok;
    /* STOP退出硬件选HSI；整个恢复期间PRIMASK保持关闭，ISR不使用错误时钟。 */
    SystemCoreClockUpdate();
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    /* WFI前恰有中断挂起时可能根本没进STOP；先切HSI，禁止关正在使用的PLL。 */
    RCC->CR |= RCC_CR_HSION;
    ok=waitBits(&RCC->CR,RCC_CR_HSIRDY,RCC_CR_HSIRDY);
    MODIFY_REG(RCC->CFGR,RCC_CFGR_SW,RCC_CFGR_SW_HSI);
    ok=ok && waitBits(&RCC->CFGR,RCC_CFGR_SWS,RCC_CFGR_SWS_HSI);
    SystemCoreClockUpdate();
    RCC->CR |= RCC_CR_HSEON;
    ok=ok && waitBits(&RCC->CR,RCC_CR_HSERDY,RCC_CR_HSERDY);
    if(ok) {
        RCC->CR &= ~RCC_CR_PLLON;
        ok=waitBits(&RCC->CR,RCC_CR_PLLRDY,0U);
    }
    if(ok) {
        /* HSE8MHz×6，AHB/1、APB1/2、APB2/1；ADC分频保留/4。 */
        MODIFY_REG(RCC->CFGR,RCC_CFGR_PLLSRC|RCC_CFGR_PLLXTPRE|RCC_CFGR_PLLMULL|
                   RCC_CFGR_HPRE|RCC_CFGR_PPRE1|RCC_CFGR_PPRE2,
                   RCC_CFGR_PLLSRC|RCC_CFGR_PLLMULL6|RCC_CFGR_PPRE1_DIV2);
        MODIFY_REG(FLASH->ACR,FLASH_ACR_LATENCY,FLASH_ACR_LATENCY_1);
        RCC->CR |= RCC_CR_PLLON;
        ok=waitBits(&RCC->CR,RCC_CR_PLLRDY,RCC_CR_PLLRDY);
    }
    if(ok) {
        MODIFY_REG(RCC->CFGR,RCC_CFGR_SW,RCC_CFGR_SW_PLL);
        ok=waitBits(&RCC->CFGR,RCC_CFGR_SWS,RCC_CFGR_SWS_PLL);
    }
    if(!ok) {
        /* 恢复失败不复位MCU、不假报48MHz：保持HSI并按实际时钟恢复通信。 */
        MODIFY_REG(RCC->CFGR,RCC_CFGR_SW,RCC_CFGR_SW_HSI);
        (void)waitBits(&RCC->CFGR,RCC_CFGR_SWS,RCC_CFGR_SWS_HSI);
        RCC->CR &= ~RCC_CR_PLLON;
    }
    SystemCoreClockUpdate();
#if APP_CFG_I2C_ENABLE != 0U
    if(!ok) {
        /* I2C的CCR/TRISE依赖APB频率；禁用配置不能因故障恢复而重新上电。 */
        (void)HAL_I2C_Init(&hi2c1);
    }
#endif
    /* STOP切断APB接口时钟，按RM0008要求重新同步RTC影子寄存器。 */
    RTC->CRL &= ~RTC_CRL_RSF;
    if(!waitBits(&RTC->CRL,RTC_CRL_RSF,RTC_CRL_RSF)) { ok=false; }
    if(HAL_InitTick(15U)!=HAL_OK) { ok=false; }
    if(HAL_SYSTICK_Config(SystemCoreClock/BSP_TICKS_PER_SEC)!=0U) { ok=false; }
    HAL_NVIC_SetPriority(SysTick_IRQn,15U,0U);
    return ok;
}
