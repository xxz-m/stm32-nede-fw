/** @file bsp_uart.c
 * @brief USART1 调试收发及异步日志；F103C8/QV，按源框架队列方式精简移植。
 */
#include "bsp_internal.h"
#include <string.h>
static uint8_t l_rxByte;
static uint8_t l_rx[APP_CFG_UART_RX_RING_SIZE];
static char l_tx[APP_CFG_LOG_TX_RING_SIZE];
static volatile uint16_t l_rxHead;
static volatile uint16_t l_rxTail;
static volatile uint16_t l_rxCount;
static volatile uint16_t l_txHead;
static volatile uint16_t l_txTail;
static volatile uint16_t l_txCount;
static volatile uint16_t l_chunk;
static volatile bool l_busy;
static volatile bool l_recover;
static uint32_t l_drops;
static BspSink l_sink;
/** @brief 已有数据且串口空闲时启动一块连续日志发送，不跨环尾且不等待完成。 */
static void txKick(void)
{
    if (l_busy || !l_txCount)
    {
        return;
    }
    uint16_t size = APP_CFG_LOG_TX_RING_SIZE - l_txTail;
    if (size > l_txCount)
    {
        size = l_txCount;
    }
    l_chunk = size;
    l_busy = true;
    if (HAL_UART_Transmit_IT(&huart1, (uint8_t *)&l_tx[l_txTail], size) != HAL_OK)
    {
        l_busy = false;
    }
}

/** @brief 复位USART1接收/日志环与故障状态；此时尚不开启接收。 */
void BSP_debugInit(void)
{
    l_rxCount = 0;
    l_rxTail = 0;
    l_rxHead = 0;
    l_chunk = 0;
    l_txCount = 0;
    l_txTail = 0;
    l_txHead = 0;
    l_recover = false;
    l_busy = false;
    l_drops = 0;
    l_sink = 0;
}

/** @brief 注册USART1接收通知；在开放IO前由App装配点设置。 */
void BSP_uartRxSetSink(BspSink sink)
{
    l_sink = sink;
}

/** @brief 清串口溢出标志并装载单字节中断接收，启动失败登记恢复请求。 */
void BSP_debugStart(void)
{
    __HAL_UART_CLEAR_OREFLAG(&huart1);
    if (HAL_UART_Receive_IT(&huart1, &l_rxByte, 1) != HAL_OK)
    {
        l_recover = true;
    }
}

/** @brief 接收字节存入静态环，立即重装接收并通知Node，不在ISR组行。 */
void BSP_debugRxIRQ(void)
{
    if (l_rxCount < APP_CFG_UART_RX_RING_SIZE)
    {
        l_rx[l_rxHead] = l_rxByte;
        l_rxHead = (l_rxHead + 1U) % APP_CFG_UART_RX_RING_SIZE;
        ++l_rxCount;
    }
    if (HAL_UART_Receive_IT(&huart1, &l_rxByte, 1) != HAL_OK)
    {
        l_recover = true;
    }
    if (l_sink)
    {
        l_sink();
    }
}

/** @brief ISR只登记调试口恢复并通知，HAL恢复留给AO上下文。 */
void BSP_debugErrorIRQ(void)
{
    l_recover = true;
    if (l_sink)
    {
        l_sink();
    }
}

/** @brief AO非阻塞读出一个字节；必要时恢复接收，true表示输出byte有效。 */
bool BSP_uartRead(uint8_t *byte)
{
    if (l_recover)
    {
        (void)HAL_UART_AbortReceive(&huart1);
        l_recover = false;
        BSP_debugStart();
    }
    uint32_t mask = BSP_lock();
    txKick();
    bool present = l_rxCount != 0U;
    if (present)
    {
        *byte = l_rx[l_rxTail];
        l_rxTail = (l_rxTail + 1U) % APP_CFG_UART_RX_RING_SIZE;
        --l_rxCount;
    }
    BSP_unlock(mask);
    return present;
}

/** @brief 在短临界区原子复制完整文本；空间不足整条丢弃计数并返回false。 */
bool BSP_logTryWrite(const char *text)
{
    size_t size = strlen(text);
    uint32_t mask = BSP_lock();
    if (size > APP_CFG_LOG_TX_RING_SIZE - l_txCount)
    {
        ++l_drops;
        BSP_unlock(mask);
        return false;
    }
    for (size_t i = 0; i < size; ++i)
    {
        l_tx[l_txHead] = text[i];
        l_txHead = (l_txHead + 1U) % APP_CFG_LOG_TX_RING_SIZE;
    }
    l_txCount += (uint16_t)size;
    txKick();
    BSP_unlock(mask);
    return true;
}

/** @brief 兼容日志服务的异步入队入口，发送/拥塞处理归BSP队列。 */
void BSP_logWrite(const char *text)
{
    (void)BSP_logTryWrite(text);
}

/** @brief UART TC后释放本批日志缓冲并启动下一连续块，保持环形队列所有权。 */
void BSP_debugTxIRQ(void)
{
    if (!l_busy)
    {
        return;
    }
    l_txTail = (l_txTail + l_chunk) % APP_CFG_LOG_TX_RING_SIZE;
    l_txCount -= l_chunk;
    l_chunk = 0;
    l_busy = false;
    txKick();
}

/** @brief 返回日志队列及在途输出均空闲且UART TC已置位，用于复位前排空确认。 */
bool BSP_debugIdle(void)
{
    uint32_t mask = BSP_lock();
    bool idle = !l_busy && !l_txCount && __HAL_UART_GET_FLAG(&huart1, UART_FLAG_TC);
    BSP_unlock(mask);
    return idle;
}

/** @brief 返回因调试发送队列空间不足丢弃的累计整条文本数。 */
uint32_t BSP_logDropped(void)
{
    return l_drops;
}
