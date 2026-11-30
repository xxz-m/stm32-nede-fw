/* BSP层：F103 IWDG，独立于QP/HAL时基；LSI等待有界，STOP仍计数。 */
#include "bsp_fault.h"
#include "stm32f1xx_hal.h"
static bool l_running, l_failed;
void BSP_watchdogStart(void) {
#if APP_CFG_WATCHDOG_ENABLE != 0U
    uint32_t guard=APP_CFG_WATCHDOG_START_GUARD;
    /* NOTE (早期调试)：先设置暂停冻结，单步跨过启动指令也不会耗尽计数。 */
    DBGMCU->CR |= DBGMCU_CR_DBG_IWDG_STOP;
    BSP_faultCheckpoint(5U,0U,BSP_FAULT_STAGE_IWDG_LSI,0U);
    RCC->CSR |= RCC_CSR_LSION;
    while(!(RCC->CSR&RCC_CSR_LSIRDY) && guard) { --guard; }
    if(!guard) { BSP_faultHal(); return; }
    /* NOTE (与ST HAL顺序一致)：先启动内核，再解锁和配置；仅打开LSI不能代替IWDG启动。
     * 原先等待PVU/RVU清零后才写CCCC，可能让初始化同步超时并进入故障复位。 */
    IWDG->KR=0xCCCCU;l_running=true;
    BSP_faultCheckpoint(5U,0U,BSP_FAULT_STAGE_IWDG_UPDATE,0U);
    IWDG->KR=0x5555U; IWDG->PR=6U; IWDG->RLR=4095U;
    guard=APP_CFG_WATCHDOG_START_GUARD;
    while((IWDG->SR&(IWDG_SR_PVU|IWDG_SR_RVU)) && guard) { --guard; }
    if(!guard) { l_failed=true;BSP_faultHal(); return; }
    IWDG->KR=0xAAAAU;
    BSP_faultCheckpoint(5U,0U,BSP_FAULT_STAGE_BOOT,0U);
#endif
}
bool BSP_watchdogRunning(void) { return l_running; }
bool BSP_watchdogHealthy(void) { return !l_failed; }
void BSP_watchdogFeed(void) { if(l_running && !l_failed) { IWDG->KR=0xAAAAU; } }
void BSP_watchdogFail(void) { l_failed=true; }
