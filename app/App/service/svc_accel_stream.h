/** @file svc_accel_stream.h
 * @brief Service层高速二进制组帧及静态待发队列；F103C8/QV，不访问HAL或QP。
 */
#ifndef SVC_ACCEL_STREAM_H
#define SVC_ACCEL_STREAM_H
#include "drv_adxl355.h"

typedef struct
{
    uint8_t packets[APP_CFG_STREAM_PACKET_SLOTS][APP_CFG_STREAM_STORAGE_BYTES]; /**< 完整待发帧。 */
    uint8_t partial[APP_CFG_STREAM_STORAGE_BYTES]; /**< 正在积累的样本帧。 */
    uint8_t address; /**< 本轮上报目标设备地址。 */
    uint8_t groups; /**< 本轮每帧组数。 */
    uint8_t head; /**< 下一完整帧写槽。 */
    uint8_t tail; /**< 最老待发帧读槽。 */
    uint8_t count; /**< 尚未复制给BSP的完整帧数。 */
    uint8_t samples; /**< partial中已经写入的样本数，0..3。 */
    uint32_t dropped; /**< 队列满或断流时丢弃的样本数。 */
} SvcAccelStream;

/** @brief 初始化组帧及所有权状态，首次使用或重新构造AO时调用。 */
void SVC_AccelStream_Init(SvcAccelStream *stream);
/** @brief 开始一轮组帧；调用方已校验地址和组数，清空本轮缓存。 */
void SVC_AccelStream_Begin(SvcAccelStream *stream, uint8_t address, uint8_t groups);
/** @brief 返回本轮帧长，单位字节。 */
uint16_t SVC_AccelStream_Size(const SvcAccelStream *stream);
/** @brief 正常采够指定组数后，给末帧补零并入队；满队列返回false。 */
bool SVC_AccelStream_PadLast(SvcAccelStream *stream);
/** @brief 追加一个XYZ样本；range为生效量程，temperature为0.1℃，timeUs为名义采样微秒。 */
bool SVC_AccelStream_Append(SvcAccelStream *stream, const DrvAccelSample *sample,
                          uint8_t range, int16_t temperature, uint32_t timeUs);
/** @brief 返回最老完整77字节帧，空队列返回NULL；Pop之前指针及内容保持有效。 */
const uint8_t *SVC_AccelStream_Peek(const SvcAccelStream *stream);
/** @brief BSP已复制整帧后释放最老槽，不允许在DMA仍直接引用槽时调用。 */
void SVC_AccelStream_Pop(SvcAccelStream *stream);
/** @brief 断流丢弃尚未成帧的样本并计数，保留已完成的待发帧。 */
void SVC_AccelStream_Break(SvcAccelStream *stream);
/** @brief 升级暂停时清空软件待发数据并计数，BSP已入队部分仍由通信AO排空。 */
void SVC_AccelStream_Clear(SvcAccelStream *stream);
/** @brief CRC16/MODBUS，初值FFFF、多项式A001；线上先发返回值低字节。 */
uint16_t SVC_AccelStream_Crc16(const uint8_t *data, uint16_t size);
#endif
