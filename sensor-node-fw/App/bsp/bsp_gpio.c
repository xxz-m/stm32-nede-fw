/*============================================================================
 * bsp_gpio.c —— BSP 层：PB15 外部上拉按键的 GPIO 封装
 * 目标硬件：STM32F103RCT6；所属内核：QV，仅由 AO_Modem 调用。
 * GPIO与EXTI操作集中于本层；中断只记录原因，不向上层泄漏HAL类型。
 *===========================================================================*/
#include "bsp.h"
#include "main.h"

void BSP_buttonInit(void) {
    GPIO_InitTypeDef gpio = {0};
    __HAL_RCC_GPIOB_CLK_ENABLE();
    gpio.Pin = GPIO_PIN_15;
    gpio.Mode = GPIO_MODE_IT_RISING_FALLING;
    gpio.Pull = GPIO_NOPULL; /* 外部已有上拉，不叠加内部上拉或下拉。 */
    HAL_GPIO_Init(GPIOB, &gpio);
    HAL_NVIC_SetPriority(EXTI15_10_IRQn,5U,0U);
    HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);
}

bool BSP_buttonIsPressed(void) {
    return HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_15) == GPIO_PIN_RESET;
}

/** @brief PB15双边沿唤醒，消抖和业务仍在App/Driver主上下文。 */
void EXTI15_10_IRQHandler(void) {
    if ((EXTI->PR&GPIO_PIN_15)!=0U) {
        EXTI->PR=GPIO_PIN_15;
        BSP_powerWakeIsr(BSP_buttonIsPressed()?BSP_WAKE_BUTTON:BSP_WAKE_RELEASE);
    }
}
