/** @file host_stream.c
 * @brief 仅本机测试：直接调用生产组帧服务，检查已知协议向量与队列所有权。
 */
#include "svc_accel_stream.h"
#include <string.h>
#define API __declspec(dllexport)
static SvcAccelStream stream;
API void host_packet_init(void) { SVC_AccelStream_Init(&stream); }
API int host_packet_append(int32_t x, int32_t y, int32_t z, uint8_t range,
                           int16_t temperature, uint32_t timeUs)
{
    DrvAccelSample sample = {x, y, z, 0};
    return SVC_AccelStream_Append(&stream, &sample, range, temperature, timeUs);
}
API unsigned host_packet_take(uint8_t *out)
{
    const uint8_t *packet = SVC_AccelStream_Peek(&stream);
    if (!packet) return 0;
    memcpy(out, packet, APP_CFG_STREAM_PACKET_BYTES);
    SVC_AccelStream_Pop(&stream);
    return APP_CFG_STREAM_PACKET_BYTES;
}
API uint32_t host_packet_drops(void) { return stream.dropped; }
API void host_packet_break(void) { SVC_AccelStream_Break(&stream); }
API void host_packet_clear(void) { SVC_AccelStream_Clear(&stream); }
