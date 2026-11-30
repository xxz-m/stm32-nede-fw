/** @file bsp_rs485.c
 * @brief USART2 自动方向 RS485 DMA；F103C8/QV，不配置 DE/RE 引脚。
 */
#include "bsp_internal.h"
#include "bsp_rs485_buffer.h"
#include <string.h>
static BspRxBuffer l_rx;
static uint8_t l_dma[APP_CFG_RS485_DMA_SIZE];
#if APP_CFG_SCL3300_PROTOCOL
#define BSP_RS485_TX_SLOTS APP_CFG_SCL3300_TX_SLOTS
#define BSP_RS485_TX_FRAME_SIZE APP_CFG_SCL3300_TX_FRAME_SIZE
#else
#define BSP_RS485_TX_SLOTS APP_CFG_RS485_TX_SLOTS
#define BSP_RS485_TX_FRAME_SIZE APP_CFG_RS485_FRAME_SIZE
#endif
static struct
{
    uint16_t size;
    uint8_t data[BSP_RS485_TX_FRAME_SIZE];
} l_tx[BSP_RS485_TX_SLOTS];
static uint8_t l_head;
static uint8_t l_tail;
static volatile uint8_t l_count;
static volatile bool l_busy;
static volatile bool l_recover;
static volatile bool l_paused;
static volatile bool l_blockRx;
#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
static volatile bool l_receiveAfterTx;
#endif
#if APP_CFG_DEVICE_PROTOCOL
static bool l_holdTx; /**< AO 预留接收窗口时禁止开始新帧，在途帧仍完成到 TC。 */
#endif
#if APP_CFG_SCL3300_PROTOCOL
static volatile bool l_stopWindows;
static volatile bool l_stopWindowOpen;
static volatile uint32_t l_stopWindowSince;
static uint32_t l_stopWindowUs;
static uint32_t l_stopWindowPeriodUs;
#endif
static BspSink l_sink;
/** @brief 把RX DMA剩余计数换算成循环缓冲字节偏移，整缓冲边界归一为0。 */
static uint16_t position(void)
{
    return (uint16_t)((APP_CFG_RS485_DMA_SIZE - __HAL_DMA_GET_COUNTER(&hdma_usart2_rx)) %
                      APP_CFG_RS485_DMA_SIZE);
}

/** @brief 按当前DMA位置收取增量；HT/TC只搬运数据，IDLE再决定封段。 */
static void harvest(void)
{
    BSP_rxHarvest(&l_rx, l_dma, position());
}

/** @brief 清空RS485收发槽、统计和暂停/故障状态，尚不开启接收。 */
void BSP_rs485Init(void)
{
    memset(&l_rx, 0, sizeof(l_rx));
    l_count = 0;
    l_tail = 0;
    l_head = 0;
    l_paused = false;
    l_blockRx = false;
#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
    l_receiveAfterTx = false;
#endif
#if APP_CFG_DEVICE_PROTOCOL
    l_holdTx = false;
#endif
#if APP_CFG_SCL3300_PROTOCOL
    l_stopWindows = false;
    l_stopWindowOpen = false;
#endif
    l_recover = false;
    l_busy = false;
    l_sink = 0;
}

/** @brief 注册RS485就绪通知，由App在开放接收前完成接线。 */
void BSP_rs485SetSink(BspSink sink)
{
    l_sink = sink;
}

/** @brief 开放接收前重设 USART2 波特率；HAL_UART_Init 会重建寄存器与中断配置。 */
bool BSP_rs485SetBaud(uint32_t baud)
{
    if (baud == 0U)
    {
        return false;
    }
    huart2.Init.BaudRate = baud;
    return HAL_UART_Init(&huart2) == HAL_OK;
}

/** @brief 开启USART2接收与循环DMA并使能IDLE；失败时登记有界恢复请求。 */
void BSP_rs485Start(void)
{
    l_rx.cursor = 0;
    __HAL_UART_CLEAR_OREFLAG(&huart2);
    if (!l_blockRx)
    {
        SET_BIT(huart2.Instance->CR1, USART_CR1_RE);
    }
    if (HAL_UART_Receive_DMA(&huart2, l_dma, sizeof(l_dma)) != HAL_OK)
    {
        ++l_rx.stats.errors;
        l_recover = true;
        CLEAR_BIT(huart2.Instance->CR1, USART_CR1_RE);
        return;
    }
    if (!l_blockRx)
    {
        __HAL_UART_ENABLE_IT(&huart2, UART_IT_IDLE);
    }
}

/** @brief HT/TC中断只收取有效接收增量；发送/暂停/恢复期间不接受本地回显。 */
void BSP_rs485RxIRQ(void)
{
    if (!l_busy && !l_recover && !l_paused && !l_blockRx)
    {
        harvest();
    }
}

/** @brief 检查HT/TC同时积压导致的整圈不确定性，拒绝当前接收段。 */
void BSP_rs485DmaRxIRQ(void)
{
    /* NOTE (整圈积压)：HT/TC 同时未处理，游标已不能证明数据完整，拒绝本段。 */
    if (!l_busy && !l_paused && !l_blockRx && __HAL_DMA_GET_FLAG(&hdma_usart2_rx, DMA_FLAG_HT6) &&
        __HAL_DMA_GET_FLAG(&hdma_usart2_rx, DMA_FLAG_TC6))
    {
        BSP_rxInvalidate(&l_rx, position());
    }
}

/** @brief USART2前置IDLE处理：先排除错误，再收取尾部增量并发布完整段。 */
void BSP_rs485IdleIRQ(void)
{
    if (__HAL_UART_GET_FLAG(&huart2, UART_FLAG_IDLE) &&
        __HAL_UART_GET_IT_SOURCE(&huart2, UART_IT_IDLE))
    {
        /* NOTE (F1清标志)：读SR/DR会同时清除错误，必须先拒绝错误段。 */
        bool bad = __HAL_UART_GET_FLAG(&huart2, UART_FLAG_ORE) ||
                   __HAL_UART_GET_FLAG(&huart2, UART_FLAG_FE) ||
                   __HAL_UART_GET_FLAG(&huart2, UART_FLAG_NE) ||
                   __HAL_UART_GET_FLAG(&huart2, UART_FLAG_PE);
        __HAL_UART_CLEAR_IDLEFLAG(&huart2);
        if (!l_busy && !l_paused && !l_recover && !l_blockRx)
        {
            if (bad)
            {
                BSP_rs485ErrorIRQ();
                return;
            }
            /* IDLE可能先于待处理的DMA IRQ，同样检查是否已积压整圈。 */
            BSP_rs485DmaRxIRQ();
            harvest();
            (void)BSP_rxSeal(&l_rx);
            if (l_sink)
            {
                l_sink();
            }
        }
    }
}

/** @brief 短临界区内按值取一个完整接收段，返回true表示frame有效。 */
bool BSP_rs485Read(BspFrame *frame)
{
    uint32_t mask = BSP_lock();
    bool result = BSP_rxPop(&l_rx, frame);
    BSP_unlock(mask);
    return result;
}

/** @brief 复制size字节整段入静态发送队列；非法长度、暂停/故障或槽满返回false。 */
bool BSP_rs485Write(const uint8_t *data, uint16_t size)
{
    if (!size || size > BSP_RS485_TX_FRAME_SIZE)
    {
        return false;
    }
    uint32_t mask = BSP_lock();
    if (l_paused || l_count == BSP_RS485_TX_SLOTS || l_recover)
    {
        ++l_rx.stats.txDrops;
        BSP_unlock(mask);
        return false;
    }
    memcpy(l_tx[l_head].data, data, size);
    l_tx[l_head].size = size;
    l_head = (l_head + 1U) % BSP_RS485_TX_SLOTS;
    ++l_count;
    BSP_unlock(mask);
    return true;
}

/** @brief 队列槽位只由AO申请、ISR释放；满时保持上层待发帧并稍后重试。 */
bool BSP_rs485CanWrite(void)
{
    uint32_t mask = BSP_lock();
    bool available = !l_paused && !l_recover && l_count < BSP_RS485_TX_SLOTS;
    BSP_unlock(mask);
    return available;
}

/** @brief AO上下文推进故障恢复和DMA发送；仅接收段空闲时切换半双工发送。 */
void BSP_rs485Poll(void)
{
    if (l_recover)
    {
        (void)HAL_UART_AbortReceive(&huart2);
        (void)HAL_UART_AbortTransmit(&huart2);
        uint32_t mask = BSP_lock();
        l_rx.stats.txDrops += l_count;
        l_rx.stats.rxDrops += l_rx.count + (l_rx.building.size || l_rx.discarding ? 1U : 0U);
        l_count = 0;
        l_tail = 0;
        l_head = 0;
        l_rx.count = 0;
        l_rx.tail = 0;
        l_rx.head = 0;
        l_rx.building.size = 0;
        l_rx.discarding = false;
        l_busy = false;
#if APP_CFG_SCL3300_PROTOCOL
        if (l_receiveAfterTx)
        {
            /* 发送故障取消了末帧，恢复命令接收，避免永久等待本次 TC。 */
            l_receiveAfterTx = false;
            l_blockRx = false;
        }
#endif
        l_recover = false;
        BSP_unlock(mask);
        if (!l_paused)
        {
            BSP_rs485Start();
        }
    }
#if APP_CFG_DEVICE_PROTOCOL
    if (l_holdTx)
    {
        return;
    }
#endif
    uint32_t mask = BSP_lock();
#if APP_CFG_SCL3300_PROTOCOL
    if (l_stopWindowOpen)
    {
        if (BSP_uptimeUs() - l_stopWindowSince < l_stopWindowUs)
        {
            BSP_unlock(mask);
            return;
        }
        l_stopWindowOpen = false;
    }
#endif
    if (!l_busy && !l_recover && l_count)
    {
        if (!l_paused && !l_blockRx)
        {
            harvest();
        }
        if (!l_rx.building.size && !l_rx.discarding &&
#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
            !l_rx.count && /* 已封段的命令先交给会话处理，防止波形抢先占用总线。 */
#endif
            !__HAL_UART_GET_FLAG(&huart2, UART_FLAG_RXNE))
        {
            __HAL_UART_DISABLE_IT(&huart2, UART_IT_IDLE);
            CLEAR_BIT(huart2.Instance->CR1, USART_CR1_RE);
            l_busy = true;
            if (HAL_UART_Transmit_DMA(&huart2, l_tx[l_tail].data, l_tx[l_tail].size) != HAL_OK)
            {
                l_recover = true;
                ++l_rx.stats.errors;
            }
        }
    }
    BSP_unlock(mask);
}

/** @brief UART TC后释放发送槽，恢复接收并通知AO，防止本地回显循环回发。 */
void BSP_rs485TxIRQ(void)
{
    if (!l_busy)
    {
        return;
    }
    /* HAL 的 UART TC 回调，已发送最后一个停止位，不是 DMA 内存搬运完成。 */
    ++l_rx.stats.txFrames;
    l_rx.stats.txBytes += l_tx[l_tail].size;
    l_tail = (l_tail + 1U) % BSP_RS485_TX_SLOTS;
    --l_count;
    l_busy = false;
    __HAL_UART_CLEAR_OREFLAG(&huart2);
#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
    if (l_receiveAfterTx && !l_count)
    {
        l_receiveAfterTx = false;
        l_blockRx = false;
    }
#endif
    if (!l_paused && !l_blockRx)
    {
        SET_BIT(huart2.Instance->CR1, USART_CR1_RE);
        __HAL_UART_ENABLE_IT(&huart2, UART_IT_IDLE);
#if APP_CFG_SCL3300_PROTOCOL
        if (l_stopWindows)
        {
            uint32_t now = BSP_uptimeUs();
            /* NOTE (半双工)：从最后一个停止位发完起计时，确保整个窗口可接收。 */
            if (now - l_stopWindowSince >= l_stopWindowPeriodUs)
            {
                l_stopWindowSince = now;
                l_stopWindowOpen = true;
            }
        }
#endif
    }
    if (l_sink)
    {
        l_sink();
    }
}

/** @brief 记录错误并停止接收，当前半段标为无效，后续Poll统一恢复。 */
void BSP_rs485ErrorIRQ(void)
{
    /* 尚未达到HT的字节也属于错误段；恢复时整段计数并丢弃。 */
    if (!l_busy && !l_paused && !l_blockRx)
    {
        l_rx.discarding = true;
    }
    ++l_rx.stats.errors;
    l_recover = true;
#if APP_CFG_DEVICE_PROTOCOL
    l_receiveAfterTx = false;
#endif
    __HAL_UART_DISABLE_IT(&huart2, UART_IT_IDLE);
    CLEAR_BIT(huart2.Instance->CR1, USART_CR1_RE);
    if (l_sink)
    {
        l_sink();
    }
}

/** @brief 停止新接收并丢弃未处理接收段，保留既有TX队列继续排空。 */
void BSP_rs485Quiesce(void)
{
    uint32_t mask = BSP_lock();
    l_paused = true;
    __HAL_UART_DISABLE_IT(&huart2, UART_IT_IDLE);
    CLEAR_BIT(huart2.Instance->CR1, USART_CR1_RE);
    l_rx.stats.rxDrops += l_rx.count + (l_rx.building.size || l_rx.discarding ? 1U : 0U);
    l_rx.count = 0;
    l_rx.tail = 0;
    l_rx.head = 0;
    l_rx.building.size = 0;
    l_rx.discarding = false;
    BSP_unlock(mask);
}

/** @brief 解除暂停；无在途发送时登记重启接收请求，后续Poll执行。 */
void BSP_rs485Resume(void)
{
    uint32_t mask = BSP_lock();
    l_paused = false;
    if (!l_busy)
    {
        l_recover = true;
    }
    BSP_unlock(mask);
}

/** @brief 返回无在途发送、无排队发送且无待恢复动作的排空状态。 */
bool BSP_rs485Idle(void)
{
    return !l_busy && !l_count && !l_recover;
}

/** @brief 短临界区内复制通信累计统计快照，避免ISR更新造成字段不一致。 */
void BSP_rs485Stats(BspRs485Stats *stats)
{
    uint32_t mask = BSP_lock();
    *stats = l_rx.stats;
    BSP_unlock(mask);
}

#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
/** @brief 屏蔽时硬件停止接收，避免提前发送的命令在采集结束后被执行。 */
void BSP_rs485BlockCommands(bool blocked)
{
    uint32_t mask = BSP_lock();
    bool wasBlocked = l_blockRx;
    l_blockRx = blocked;
    l_receiveAfterTx = false;
    if (blocked)
    {
        __HAL_UART_DISABLE_IT(&huart2, UART_IT_IDLE);
        CLEAR_BIT(huart2.Instance->CR1, USART_CR1_RE);
        __HAL_UART_CLEAR_OREFLAG(&huart2);
        l_rx.stats.rxDrops += l_rx.count + (l_rx.building.size || l_rx.discarding ? 1U : 0U);
        l_rx.count = 0;
        l_rx.head = 0;
        l_rx.tail = 0;
        l_rx.building.size = 0;
        l_rx.discarding = false;
        l_rx.cursor = position();
    }
    else if (wasBlocked && !l_busy && !l_recover && !l_paused)
    {
        __HAL_UART_CLEAR_OREFLAG(&huart2);
        SET_BIT(huart2.Instance->CR1, USART_CR1_RE);
        __HAL_UART_ENABLE_IT(&huart2, UART_IT_IDLE);
    }
    BSP_unlock(mask);
}
#endif

#if APP_CFG_DEVICE_PROTOCOL
/** @brief 暂缓发送队列的下一帧，DMA 恢复和在途帧的 TC 回调继续工作。 */
void BSP_rs485HoldTx(bool held)
{
    l_holdTx = held;
}
#endif

#if APP_CFG_SCL3300_PROTOCOL
/** @brief 开始新采集时重置窗口计时，停止或末帧收尾时立即恢复发送。 */
void BSP_rs485SetStopWindows(bool enabled)
{
    uint32_t mask = BSP_lock();
    if (enabled)
    {
        bool slow = huart2.Init.BaudRate <= APP_CFG_SCL3300_STOP_SLOW_BAUD;
        l_stopWindowSince = BSP_uptimeUs();
        l_stopWindowUs = slow ? APP_CFG_SCL3300_STOP_SLOW_WINDOW_US
                              : APP_CFG_SCL3300_STOP_WINDOW_US;
        l_stopWindowPeriodUs = slow ? APP_CFG_SCL3300_STOP_SLOW_PERIOD_US
                                    : APP_CFG_SCL3300_STOP_WINDOW_PERIOD_US;
    }
    l_stopWindows = enabled;
    l_stopWindowOpen = false;
    BSP_unlock(mask);
}

/** @brief 仅在停发窗口生效时推进发送，避免在延迟期间积累过多待发帧。 */
void BSP_rs485PollStopWindow(void)
{
    if (l_stopWindowOpen)
    {
        BSP_rs485Poll();
    }
}
#endif

#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
/** @brief 释放未发槽，保留 DMA 持有的槽，避免截断已上线的帧。 */
void BSP_rs485DiscardQueuedTx(void)
{
    uint32_t mask = BSP_lock();
    uint8_t retained = l_busy ? 1U : 0U;
    l_rx.stats.txDrops += l_count - retained;
    l_count = retained;
    l_head = (l_tail + retained) % BSP_RS485_TX_SLOTS;
    BSP_unlock(mask);
}
/** @brief AO 已提交本轮全部数据，最后一个 TC 可立即开放接收。 */
void BSP_rs485ReceiveAfterTx(void)
{
    uint32_t mask = BSP_lock();
    if (l_blockRx && l_count && !l_recover)
    {
        l_receiveAfterTx = true;
    }
#if APP_CFG_SCL3300_PROTOCOL
    else if (l_blockRx)
    {
        /* 队列已空或发送提交失败时不会再收到本轮 TC。 */
        BSP_rs485BlockCommands(false);
    }
#endif
    BSP_unlock(mask);
}
#endif

#if APP_CFG_DEVICE_PROTOCOL
/** @brief 统一走现有DMA恢复路径，确保排队数据也被取消。 */
void BSP_rs485Abort(void)
{
    BSP_rs485ErrorIRQ();
}
#endif

#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
/** @brief DMA取消仍可能留下正在发送的字节，因此另查UART TC。 */
bool BSP_rs485WireIdle(void)
{
    return __HAL_UART_GET_FLAG(&huart2, UART_FLAG_TC);
}
#endif
