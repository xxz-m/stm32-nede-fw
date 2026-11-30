/** @file bsp_boot.c
 * @brief BSP 复位请求与跳转交接；F103C8，裸机；沿用项目汇编交接实现。
 */
#include "bsp.h"
#include "app_config.h"
#include "stm32f1xx_hal.h"
extern UART_HandleTypeDef *g_bootUart;
int BSP_bootConsumeRequest(void)
{
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_RCC_BKP_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess();
    int stay = BKP->DR1 == IAP_BOOT_REQUEST;
    BKP->DR1 = 0;
    HAL_PWR_DisableBkUpAccess();
    return stay;
}
/* NOTE (MSP)：更换栈以后不能再访问原 C 栈，交接必须使用裸汇编。 */
__attribute__((naked, noreturn)) static void branch_app(uint32_t sp, uint32_t reset)
{
    __asm volatile (
        "msr msp, r0\n"
        "movs r2, #0\n"
        "msr control, r2\n"
        "msr basepri, r2\n"
        "msr faultmask, r2\n"
        "dsb\n"
        "isb\n"
        "cpsie i\n"
        "bx r1\n");
}

void BSP_bootJump(void)
{
    (void)HAL_UART_DeInit(g_bootUart);
    (void)HAL_RCC_DeInit();
    (void)HAL_DeInit();
    __disable_irq();
    /* NOTE (交接)：清理 Bootloader 的外设、中断与时基，再更换栈。 */
    /* F103 中容量无 AHB DMA 复位位，显式停止已配置通道。 */
    DMA1_Channel6->CCR = 0;
    DMA1_Channel7->CCR = 0;
    DMA1->IFCR = 0x0FFFFFFFUL;
    __HAL_RCC_DMA1_CLK_DISABLE();
    __HAL_RCC_USART2_FORCE_RESET();
    __HAL_RCC_USART2_RELEASE_RESET();
    SysTick->CTRL = 0;
    SysTick->LOAD = 0;
    SysTick->VAL = 0;
    for (uint32_t i = 0; i < 8U; ++i) {
        NVIC->ICER[i] = 0xFFFFFFFFUL;
        NVIC->ICPR[i] = 0xFFFFFFFFUL;
    }
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    SCB->VTOR = IAP_APP_BASE;
    __DSB();
    __ISB();
    branch_app(*(const uint32_t *)IAP_APP_BASE,
               *(const uint32_t *)(IAP_APP_BASE + 4U));
}
