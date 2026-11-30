/** @file bsp_uart.c
 * @brief BSP 串口访问；F103C8 USART2 / RS485，裸机；独立实现，无业务解析。
 */
#include "bsp.h"
#include "app_config.h"
#include "stm32f1xx_hal.h"
UART_HandleTypeDef *g_bootUart;
void BSP_bootInit(void *uart) { g_bootUart = (UART_HandleTypeDef *)uart; }
uint32_t BSP_millis(void) { return HAL_GetTick(); }
int BSP_uartRead(uint8_t *byte)
{
    return HAL_UART_Receive(g_bootUart, byte, 1, APP_CFG_UART_POLL_MS) == HAL_OK;
}
int BSP_uartWrite(const void *bytes, uint16_t size)
{
    return HAL_UART_Transmit(g_bootUart, (const uint8_t *)bytes, size,
                            APP_CFG_UART_TX_MS) == HAL_OK;
}
