/** @file bsp_rs485_buffer.h
 * @brief BSP 内部 DMA 游标和静态帧槽；纯 C，F103C8/QV，无 HAL 依赖。
 */
#ifndef BSP_RS485_BUFFER_H
#define BSP_RS485_BUFFER_H
#include "bsp.h"
typedef struct
{
    BspFrame slots[APP_CFG_RS485_RX_SLOTS]; /**< 已封段的静态接收槽，消费前不得覆盖。 */
    BspFrame building; /**< 当前IDLE之前的组段缓冲，HT/TC仅追加。 */
    uint16_t cursor; /**< 最后已消费的DMA字节偏移，范围0..DMA_SIZE-1。 */
    uint8_t head; /**< 下一接收槽写入位置。 */
    uint8_t tail; /**< 下一个待读段位置。 */
    uint8_t count; /**< 已发布且尚未消费的完整段数。 */
    bool discarding; /**< 当前段已损坏/超长，必须丢弃到下一次IDLE。 */
    BspRs485Stats stats; /**< BSP拥有的累计统计，AO只读取快照。 */
} BspRxBuffer;
/** @brief 消费当前 DMA 写位置到上次位置间的增量，重复通知不重复拷贝。 */
void BSP_rxHarvest(BspRxBuffer *rx, const uint8_t *dma, uint16_t position);
/** @brief IDLE 时发布完整段；超长/队列满按整段丢弃。 */
bool BSP_rxSeal(BspRxBuffer *rx);
/** @brief 取出一个完整段；调用方负责短临界区。 */
bool BSP_rxPop(BspRxBuffer *rx, BspFrame *frame);
/** @brief 失去 DMA 进度时丢弃本段，直到下一 IDLE 重新同步。 */
void BSP_rxInvalidate(BspRxBuffer *rx, uint16_t position);
#endif
