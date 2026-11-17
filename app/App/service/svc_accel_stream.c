/** @file svc_accel_stream.c
 * @brief Service层FF 03 01组帧，XYZ float32 g/温度0.1℃/时间us/CRC；无动态内存。
 */
#include "svc_accel_stream.h"
#include <float.h>
#include <string.h>

_Static_assert(sizeof(float) == 4 && FLT_MANT_DIG == 24, "IEEE754_float32_required");
_Static_assert(APP_CFG_STREAM_PACKET_SAMPLES == 4 && APP_CFG_STREAM_SAMPLE_BYTES == 18 &&
               APP_CFG_STREAM_PACKET_BYTES == 77, "FF0301_protocol_size_mismatch");

/** @brief 显式写小端uint32，不依赖结构体填充、地址对齐或宿主端序。 */
static void writeU32(uint8_t *out, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
    {
        out[i] = (uint8_t)(value >> (i * 8U));
    }
}

/** @brief 原始20位计数按实际量程换算为g，再按IEEE754位模式输出小端4字节。 */
static void writeAxis(uint8_t *out, int32_t raw, uint8_t range)
{
    float acceleration = (float)raw * (float)(1U << (range - 1U)) / 256000.0f;
    uint32_t bits;
    memcpy(&bits, &acceleration, sizeof(bits));
    writeU32(out, bits);
}

/** @brief 逐位CRC16/MODBUS，处理帧头及全部样本，排除末尾两字节自身。 */
uint16_t SVC_AccelStream_Crc16(const uint8_t *data, uint16_t size)
{
    uint16_t crc = 0xFFFFU;
    for (uint16_t i = 0; i < size; ++i)
    {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
        {
            crc = (crc & 1U) ? (uint16_t)((crc >> 1) ^ 0xA001U) : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

/** @brief 初始化静态队列元数据；缓存中无效内容不会对外暴露。 */
void SVC_AccelStream_Init(SvcAccelStream *stream)
{
    SVC_AccelStream_Begin(stream, 0xFFU, APP_CFG_STREAM_PACKET_SAMPLES);
}

/** @brief 设置新会话地址和组数，丢弃旧会话的缓存。 */
void SVC_AccelStream_Begin(SvcAccelStream *stream, uint8_t address, uint8_t groups)
{
    memset(stream, 0, sizeof(*stream));
    stream->address = address;
    stream->groups = groups;
}

/** @brief 返回包含帧头和CRC的完整帧字节数。 */
uint16_t SVC_AccelStream_Size(const SvcAccelStream *stream)
{
    return 5U + stream->groups * APP_CFG_STREAM_SAMPLE_BYTES;
}

/** @brief 组齐或补齐后封帧；调用方已确认有空位。 */
static void finishPacket(SvcAccelStream *stream)
{
    uint16_t size = SVC_AccelStream_Size(stream);
    uint16_t crc = SVC_AccelStream_Crc16(stream->partial, size - 2U);
    stream->partial[size - 2U] = (uint8_t)crc;
    stream->partial[size - 1U] = (uint8_t)(crc >> 8);
    memcpy(stream->packets[stream->head], stream->partial, size);
    stream->head = (uint8_t)((stream->head + 1U) % APP_CFG_STREAM_PACKET_SLOTS);
    ++stream->count;
    stream->samples = 0;
}

/** @brief 正常结束时只填充末帧未使用的样本字节。 */
bool SVC_AccelStream_PadLast(SvcAccelStream *stream)
{
    if (!stream->samples)
    {
        return true;
    }
    if (stream->count == APP_CFG_STREAM_PACKET_SLOTS)
    {
        return false;
    }
    memset(stream->partial + 3U + stream->samples * APP_CFG_STREAM_SAMPLE_BYTES, 0,
           (stream->groups - stream->samples) * APP_CFG_STREAM_SAMPLE_BYTES);
    finishPacket(stream);
    return true;
}

/** @brief 顺序写入18字节样本，达到本轮组数后加CRC并按值发布完整帧。 */
bool SVC_AccelStream_Append(SvcAccelStream *stream, const DrvAccelSample *sample,
                          uint8_t range, int16_t temperature, uint32_t timeUs)
{
    if (!sample || range < 1 || range > 3 || stream->count == APP_CFG_STREAM_PACKET_SLOTS)
    {
        ++stream->dropped;
        return false;
    }
    stream->partial[0] = stream->address;
    stream->partial[1] = 0x03U;
    stream->partial[2] = 0x01U;
    uint8_t *record = stream->partial + 3U + stream->samples * APP_CFG_STREAM_SAMPLE_BYTES;
    writeAxis(record, sample->x, range);
    writeAxis(record + 4, sample->y, range);
    writeAxis(record + 8, sample->z, range);
    record[12] = (uint8_t)temperature;
    record[13] = (uint8_t)((uint16_t)temperature >> 8);
    writeU32(record + 14, timeUs);
    ++stream->samples;
    if (stream->samples == stream->groups)
    {
        finishPacket(stream);
    }
    return true;
}

/** @brief 只借用完整帧指针，BSP复制完成之前保持槽所有权。 */
const uint8_t *SVC_AccelStream_Peek(const SvcAccelStream *stream)
{
    return stream->count ? stream->packets[stream->tail] : NULL;
}

/** @brief 释放已经交给BSP的一个完整槽；空队列不操作。 */
void SVC_AccelStream_Pop(SvcAccelStream *stream)
{
    if (stream->count)
    {
        stream->tail = (uint8_t)((stream->tail + 1U) % APP_CFG_STREAM_PACKET_SLOTS);
        --stream->count;
    }
}

/** @brief 不把断流前后样本拼在同一帧；完整旧帧仍允许有序送出。 */
void SVC_AccelStream_Break(SvcAccelStream *stream)
{
    stream->dropped += stream->samples;
    stream->samples = 0;
}

/** @brief 丢弃未交给BSP的软件缓存，记录样本数并恢复空队列。 */
void SVC_AccelStream_Clear(SvcAccelStream *stream)
{
    SVC_AccelStream_Break(stream);
    stream->dropped += (uint32_t)stream->count * stream->groups;
    stream->head = 0;
    stream->tail = 0;
    stream->count = 0;
}
