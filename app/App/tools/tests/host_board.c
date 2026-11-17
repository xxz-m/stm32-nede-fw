/** @file host_board.c
 * @brief 本机 HAL 及可重复 MCU 启动驱动；真实 BSP UART/DMA、服务、AO 和 QP 共用。
 */
#include "bsp_internal.h"
#include "qpc.h"
#include "app.h"
#include "drv_adxl355.h"
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define API __declspec(dllexport)
static USART_TypeDef u1, u2;
void HostSpi_reset(void);
int HostSpi_pump(void);
void HostSpi_tick(uint32_t time);
UART_HandleTypeDef huart1 = {&u1}, huart2 = {&u2};
DMA_HandleTypeDef hdma_usart2_rx, hdma_usart2_tx;
uint32_t host_mask;
static uint8_t *rx_dma, *rx_debug;
static const uint8_t *tx_dma, *tx_debug;
static uint16_t rx_dma_size, rx_position, tx_dma_size, tx_debug_size;
static uint8_t debug_wire[262144], rs485_wire[262144];
static uint32_t debug_used, rs485_used, now, resets;
static jmp_buf idle;
static int start_failures;
static uint32_t subus, tx_started_us;
static uint32_t baud = APP_CFG_RS485_BAUD;
#if APP_CFG_DEVICE_PROTOCOL
void HostFlash_powerCycle(void);
bool BSP_deviceBaud(uint32_t value) { baud = value; return true; }
void BSP_deviceReset(void) { ++resets; }
API uint32_t host_baud(void) { return baud; }
#endif
uint32_t BSP_uptimeMs(void) { return now; }
uint32_t BSP_uptimeUs(void) { return now * 1000U + subus; }
void BSP_bootRequestUpgrade(void) { ++resets; }
void BSP_startIO(void) { BSP_debugStart(); BSP_rs485Start(); }
void QF_onStartup(void) { }
void QF_onCleanup(void) { }
void QV_onIdle(void) { longjmp(idle, 1); }
Q_NORETURN Q_onAssert(char const * const module, int loc)
{ fprintf(stderr, "QP ASSERT %s:%d\n", module, loc); abort(); }
HAL_StatusTypeDef HAL_UART_Transmit_IT(UART_HandleTypeDef *u, const uint8_t *data, uint16_t size)
{
    (void)u;
    if (tx_debug) return HAL_BUSY;
    tx_debug = data; tx_debug_size = size; u1.SR &= ~UART_FLAG_TC; return HAL_OK;
}
HAL_StatusTypeDef HAL_UART_Receive_IT(UART_HandleTypeDef *u, uint8_t *data, uint16_t size)
{ (void)u; (void)size; rx_debug = data; return HAL_OK; }
HAL_StatusTypeDef HAL_UART_Receive_DMA(UART_HandleTypeDef *u, uint8_t *data, uint16_t size)
{
    (void)u;
    if (start_failures) { --start_failures; return HAL_ERROR; }
    rx_dma = data; rx_dma_size = size; rx_position = 0; hdma_usart2_rx.counter = size; return HAL_OK;
}
HAL_StatusTypeDef HAL_UART_Transmit_DMA(UART_HandleTypeDef *u, const uint8_t *data, uint16_t size)
{
    (void)u;
    if (tx_dma) return HAL_BUSY;
    tx_started_us = BSP_uptimeUs(); tx_dma = data; tx_dma_size = size; u2.SR &= ~UART_FLAG_TC; return HAL_OK;
}
HAL_StatusTypeDef HAL_UART_AbortReceive(UART_HandleTypeDef *u)
{ if (u == &huart2) rx_dma = 0; else rx_debug = 0; return HAL_OK; }
HAL_StatusTypeDef HAL_UART_AbortTransmit(UART_HandleTypeDef *u)
{ if (u == &huart2) { tx_dma = 0; u2.SR |= UART_FLAG_TC; } else tx_debug = 0; return HAL_OK; }
API void host_run(void)
{
    for (unsigned i=0;i<64;++i) {
        if (!setjmp(idle)) (void)QF_run();
        if (!HostSpi_pump()) break;
    }
}
API void host_reset(void)
{
#if APP_CFG_DEVICE_PROTOCOL
    HostFlash_powerCycle();
#endif
    memset(&u1, 0, sizeof(u1)); memset(&u2, 0, sizeof(u2));
    u1.SR = u2.SR = UART_FLAG_TC; u1.CR1 = u2.CR1 = USART_CR1_RE;
    memset(&hdma_usart2_rx, 0, sizeof(hdma_usart2_rx));
    rx_dma = rx_debug = 0; tx_dma = tx_debug = 0;
    subus = tx_started_us = 0; debug_used = rs485_used = now = resets = host_mask = 0; start_failures = 0;
    HostSpi_reset();
    QF_init(); BSP_debugInit(); BSP_rs485Init(); BSP_spiInit(); App_start(); host_run();
}
API void host_debug_input(const uint8_t *bytes, uint32_t size)
{
    for (uint32_t i = 0; i < size; ++i) {
        if (!rx_debug) abort();
        *rx_debug = bytes[i]; rx_debug = 0; BSP_debugRxIRQ();
    }
}
API void host_debug_drain(void)
{
    while (tx_debug) {
        if (debug_used + tx_debug_size > sizeof(debug_wire)) abort();
        memcpy(debug_wire + debug_used, tx_debug, tx_debug_size); debug_used += tx_debug_size;
        tx_debug = 0; u1.SR |= UART_FLAG_TC; BSP_debugTxIRQ();
    }
}
API void host_rx(const uint8_t *bytes, uint32_t size, int end_idle)
{
    for (uint32_t i = 0; i < size; ++i) {
        if (!(u2.CR1 & USART_CR1_RE) || !rx_dma) continue;
        rx_dma[rx_position++] = bytes[i];
        if (rx_position == rx_dma_size) rx_position = 0;
        hdma_usart2_rx.counter = rx_dma_size - rx_position;
        if (rx_position == rx_dma_size / 2U || rx_position == 0) BSP_rs485RxIRQ();
    }
    if (end_idle && (u2.CR1 & USART_CR1_RE)) {
        u2.SR |= UART_FLAG_IDLE; BSP_rs485IdleIRQ();
    }
}
API void host_idle_before_late_dma(void)
{
    u2.SR |= UART_FLAG_IDLE; BSP_rs485IdleIRQ(); BSP_rs485RxIRQ();
}
API void host_rx_defer_last_irq(const uint8_t *bytes, uint32_t size)
{
    if (size > 1) host_rx(bytes, size-1, 0);
    if (!(u2.CR1 & USART_CR1_RE) || !rx_dma || !size) return;
    rx_dma[rx_position++] = bytes[size-1];
    if (rx_position == rx_dma_size) rx_position = 0;
    hdma_usart2_rx.counter = rx_dma_size-rx_position;
    host_idle_before_late_dma();
}
API void host_dma_only(void) { }
API void host_tc(void)
{
    if (!tx_dma) return;
    if (rs485_used + tx_dma_size > sizeof(rs485_wire)) abort();
    memcpy(rs485_wire + rs485_used, tx_dma, tx_dma_size); rs485_used += tx_dma_size;
    tx_dma = 0; u2.SR |= UART_FLAG_TC; BSP_rs485TxIRQ();
}
API void host_tick(uint32_t ticks)
{
    for (uint32_t i = 0; i < ticks; ++i) {
        now += 10;
        HostSpi_tick(now);
        QF_TICK_X(0U, (void *)0); host_run();
    }
}
API uint32_t host_debug_output(uint8_t *target)
{ memcpy(target, debug_wire, debug_used); uint32_t n = debug_used; debug_used = 0; return n; }
API uint32_t host_rs485_output(uint8_t *target)
{ memcpy(target, rs485_wire, rs485_used); uint32_t n = rs485_used; rs485_used = 0; return n; }
API uint32_t host_resets(void) { return resets; }
API int host_tx_busy(void) { return tx_dma != 0; }
API int host_rx_enabled(void) { return !!(u2.CR1 & USART_CR1_RE); }
API void host_error(int rx_start_failures)
{ start_failures = rx_start_failures; BSP_rs485ErrorIRQ(); }
API void host_lapped(void)
{ hdma_usart2_rx.flags = DMA_FLAG_HT6 | DMA_FLAG_TC6; BSP_rs485DmaRxIRQ(); hdma_usart2_rx.flags = 0; }
API void host_idle_fault(int dma_lapped)
{
    if (dma_lapped) hdma_usart2_rx.flags = DMA_FLAG_HT6 | DMA_FLAG_TC6;
    else u2.SR |= UART_FLAG_ORE;
    u2.SR |= UART_FLAG_IDLE; BSP_rs485IdleIRQ();
    hdma_usart2_rx.flags = 0; u2.SR &= ~UART_FLAG_ORE;
}
API void host_stats(BspRs485Stats *stats) { BSP_rs485Stats(stats); }
API uint32_t host_logdrops(void) { return BSP_logDropped(); }
API int host_write(const uint8_t *data, uint16_t size) { return BSP_rs485Write(data, size); }
API void host_poll(void) { BSP_rs485Poll(); }

void Host_addTime(uint32_t ms) { now+=ms; HostSpi_tick(now); }

/* 高速测试以100us粒度推进主机时间和串口线速；SPI响应仍是理想化即时端口。 */
API void host_stream_advance(uint32_t microseconds)
{
    while (microseconds) {
        uint32_t step = microseconds > 100U ? 100U : microseconds;
        uint32_t previous = now;
        subus += step; now += subus / 1000U; subus %= 1000U; microseconds -= step;
        HostSpi_tick(now);
        if (tx_dma && BSP_uptimeUs() - tx_started_us >=
            ((uint32_t)tx_dma_size * 10000000U + baud - 1U) / baud) {
            host_tc();
        }
        if (now / 10U != previous / 10U) QF_TICK_X(0U, (void *)0);
        host_run();
    }
}
