/** @file bsp_rs485_buffer.c
 * @brief BSP 静态接收段缓冲；F103C8/QV，纯 C，项目独立实现。
 */
#include "bsp_rs485_buffer.h"
#include <string.h>
/** @brief 把上次DMA游标到当前position间的增量搬入组段缓冲；position为字节偏移。 */
void BSP_rxHarvest(BspRxBuffer *rx, const uint8_t *dma, uint16_t position)
{
    if (position >= APP_CFG_RS485_DMA_SIZE)
    {
        position = 0;
    }
    while (rx->cursor != position)
    {
        uint8_t byte = dma[rx->cursor];
        rx->cursor = (uint16_t)((rx->cursor + 1U) % APP_CFG_RS485_DMA_SIZE);
        if (!rx->discarding)
        {
            if (rx->building.size < APP_CFG_RS485_FRAME_SIZE)
            {
                rx->building.data[rx->building.size++] = byte;
            }
            else
            {
                rx->discarding = true;
            }
        }
    }
}

/** @brief 仅IDLE时封段：超长/槽满整段丢弃计数，成功时发布完整段并返回true。 */
bool BSP_rxSeal(BspRxBuffer *rx)
{
    bool queued = false;
    if (rx->discarding || (rx->building.size && rx->count == APP_CFG_RS485_RX_SLOTS))
    {
        ++rx->stats.rxDrops;
    }
    else if (rx->building.size)
    {
        rx->slots[rx->head] = rx->building;
        rx->head = (uint8_t)((rx->head + 1U) % APP_CFG_RS485_RX_SLOTS);
        ++rx->count;
        ++rx->stats.rxFrames;
        rx->stats.rxBytes += rx->building.size;
        queued = true;
    }
    rx->building.size = 0;
    rx->discarding = false;
    return queued;
}

/** @brief 从静态接收队列按值取一段，true已取得；调用方负责与ISR互斥。 */
bool BSP_rxPop(BspRxBuffer *rx, BspFrame *frame)
{
    if (!rx->count)
    {
        return false;
    }
    *frame = rx->slots[rx->tail];
    rx->tail = (uint8_t)((rx->tail + 1U) % APP_CFG_RS485_RX_SLOTS);
    --rx->count;
    return true;
}

/** @brief DMA进度失去可信度时标记本段丢弃并计错，下一次IDLE后才重新组段。 */
void BSP_rxInvalidate(BspRxBuffer *rx, uint16_t position)
{
    rx->cursor = position % APP_CFG_RS485_DMA_SIZE;
    rx->discarding = true;
    ++rx->stats.errors;
}
