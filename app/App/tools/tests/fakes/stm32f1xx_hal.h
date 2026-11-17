/** @file stm32f1xx_hal.h
 * @brief 仅测试的 UART/DMA/CMSIS 端口；不替换生产缓冲、驱动、服务或 AO。
 */
#ifndef HOST_HAL_H
#define HOST_HAL_H
#include <stdint.h>
typedef struct { uint32_t CR1, CR3, SR; } USART_TypeDef;
typedef struct { uint32_t counter, flags; } DMA_HandleTypeDef;
typedef struct { USART_TypeDef *Instance; } UART_HandleTypeDef;
typedef enum { HAL_OK, HAL_ERROR, HAL_BUSY, HAL_TIMEOUT } HAL_StatusTypeDef;
typedef struct { volatile uint32_t CCR,CNDTR; volatile uintptr_t CPAR,CMAR; } DMA_Channel_TypeDef;
typedef struct { volatile uint32_t ISR,IFCR; } DMA_TypeDef;
extern DMA_Channel_TypeDef host_dma_ch2,host_dma_ch3;
extern DMA_TypeDef host_dma1;
#define DMA1 (&host_dma1)
#define DMA1_Channel2 (&host_dma_ch2)
#define DMA1_Channel3 (&host_dma_ch3)
#define DMA_CCR_EN 1U
#define DMA_CCR_TCIE 2U
#define DMA_CCR_TEIE 8U
#define DMA_CCR_DIR 16U
#define DMA_CCR_MINC 128U
#define DMA_CCR_PL_0 4096U
#define DMA_CCR_PL_1 8192U
#define DMA_ISR_TCIF2 32U
#define DMA_ISR_HTIF2 64U
#define DMA_ISR_TEIF2 128U
#define DMA_ISR_TCIF3 512U
#define DMA_ISR_HTIF3 1024U
#define DMA_ISR_TEIF3 2048U
#define DMA_IFCR_CGIF2 0xF0U
#define DMA_IFCR_CGIF3 0xF00U
#define SPI_CR2_RXDMAEN 1U
#define SPI_CR2_TXDMAEN 2U
#define GPIO_PIN_1 2U
#define GPIO_PIN_10 1024U
static inline void __DMB(void) { }

#define __IO volatile
typedef struct { volatile uint32_t CR1,CR2,SR,DR; } SPI_TypeDef;
typedef struct { SPI_TypeDef *Instance; } SPI_HandleTypeDef;
typedef struct { int index; } GPIO_TypeDef;
typedef enum { GPIO_PIN_RESET,GPIO_PIN_SET } GPIO_PinState;
extern GPIO_TypeDef host_gpio_a,host_gpio_b;
#define GPIOA (&host_gpio_a)
#define GPIOB (&host_gpio_b)
#define GPIO_PIN_0 1U
#define GPIO_PIN_4 16U
#define SPI_CR2_RXNEIE 64U
#define SPI_CR2_TXEIE 128U
#define SPI_CR2_ERRIE 32U
#define SPI_SR_RXNE 1U
#define SPI_SR_TXE 2U
#define SPI_SR_CRCERR 16U
#define SPI_SR_MODF 32U
#define SPI_SR_OVR 64U
#define SPI_SR_BSY 128U
#define __HAL_SPI_ENABLE(h) ((h)->Instance->CR1 |= 64U)
#define __HAL_SPI_DISABLE(h) ((h)->Instance->CR1 &= ~64U)
HAL_StatusTypeDef HAL_SPI_Init(SPI_HandleTypeDef *spi);
void HAL_GPIO_WritePin(GPIO_TypeDef *gpio,uint16_t pin,GPIO_PinState state);
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *gpio,uint16_t pin);
#define USART_CR1_RE 4U
#define UART_FLAG_ORE 0x08U
#define UART_FLAG_FE 0x02U
#define UART_FLAG_NE 0x04U
#define UART_FLAG_PE 0x01U
#define UART_FLAG_TC 64U
#define UART_FLAG_IDLE 16U
#define UART_FLAG_RXNE 32U
#define UART_IT_IDLE 16U
#define DMA_FLAG_HT6 0x40U
#define DMA_FLAG_TC6 0x20U
#define SET_BIT(x,b) ((x) |= (b))
#define CLEAR_BIT(x,b) ((x) &= ~(b))
#define __HAL_DMA_GET_COUNTER(h) ((h)->counter)
#define __HAL_DMA_GET_FLAG(h,f) ((h)->flags & (f))
#define __HAL_UART_GET_FLAG(h,f) ((h)->Instance->SR & (f))
#define __HAL_UART_GET_IT_SOURCE(h,f) ((h)->Instance->CR3 & (f))
#define __HAL_UART_ENABLE_IT(h,f) ((h)->Instance->CR3 |= (f))
#define __HAL_UART_DISABLE_IT(h,f) ((h)->Instance->CR3 &= ~(f))
#define __HAL_UART_CLEAR_OREFLAG(h) ((h)->Instance->SR &= ~(UART_FLAG_IDLE | UART_FLAG_RXNE | 15U))
#define __HAL_UART_CLEAR_IDLEFLAG(h) __HAL_UART_CLEAR_OREFLAG(h)
extern uint32_t host_mask;
static inline uint32_t __get_PRIMASK(void) { return host_mask; }
static inline void __DSB(void) { }
static inline void __disable_irq(void) { host_mask = 1; }
static inline void __set_PRIMASK(uint32_t mask) { host_mask = mask; }
HAL_StatusTypeDef HAL_UART_Transmit_IT(UART_HandleTypeDef *uart, const uint8_t *data, uint16_t size);
HAL_StatusTypeDef HAL_UART_Receive_IT(UART_HandleTypeDef *uart, uint8_t *data, uint16_t size);
HAL_StatusTypeDef HAL_UART_Receive_DMA(UART_HandleTypeDef *uart, uint8_t *data, uint16_t size);
HAL_StatusTypeDef HAL_UART_Transmit_DMA(UART_HandleTypeDef *uart, const uint8_t *data, uint16_t size);
HAL_StatusTypeDef HAL_UART_AbortReceive(UART_HandleTypeDef *uart);
HAL_StatusTypeDef HAL_UART_AbortTransmit(UART_HandleTypeDef *uart);
#endif
