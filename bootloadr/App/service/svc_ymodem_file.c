/** @file svc_ymodem_file.c
 * @brief Service 文件边界与安装衔接；F103C8，裸机；只接受一个项目固件包。
 */
#include "svc_ymodem_internal.h"
#include <string.h>
static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static int fileHeader(const uint8_t *p, uint16_t size)
{
    uint32_t i = 0, length = 0;
    if (size != 128U || !p[0]) return 0;
    while (i < size && p[i]) ++i;
    if (++i >= size || p[i] < '0' || p[i] > '9') return 0;
    for (; i < size && p[i] >= '0' && p[i] <= '9'; ++i) {
        if (length > (IAP_APP_MAX + IAP_HEADER_SIZE - (p[i] - '0')) / 10U) return 0;
        length = length * 10U + p[i] - '0';
    }
    if (i == size || (p[i] != 0 && p[i] != ' ') || length < IAP_HEADER_SIZE + 8U) return 0;
    g_ym.fileSize = length;
    return 1;
}
static int append(const uint8_t *data, uint16_t size)
{
    uint32_t count = g_ym.fileSize - g_ym.received;
    if (count > size) count = size;
    if (count == 0U) return SVC_BAD_OFFSET;
    if (g_ym.received == 0U) {
        IapImageHeader header;
        memcpy(&header, data, sizeof(header));
        if (!SVC_Image_HeaderValid(&header) || header.size + IAP_HEADER_SIZE != g_ym.fileSize)
            return SVC_BAD_IMAGE;
        int result = SVC_Update_Begin(&header, get32(data + IAP_HEADER_SIZE),
                                     get32(data + IAP_HEADER_SIZE + 4U));
        if (result != SVC_OK) return result;
        data += IAP_HEADER_SIZE;
        count -= IAP_HEADER_SIZE;
    }
    int result = SVC_Update_Write(data, count);
    if (result == SVC_OK) {
        uint32_t consumed = g_ym.fileSize - g_ym.received;
        g_ym.received += consumed > size ? size : consumed;
    }
    return result;
}
void SVC_Ym_Packet(uint8_t number, const uint8_t *data, uint16_t size)
{
    if (g_ym.state == YM_END || g_ym.state == YM_DONE) {
        if (number != 0U || size != 128U) { SVC_Ym_Fail(SVC_BAD_STATE); return; }
        /* 单文件批次：结束头必须全部为零，不能悄悄接受第二个文件。 */
        for (uint32_t i = 0; i < size; ++i)
            if (data[i]) { SVC_Ym_Fail(SVC_BAD_IMAGE); return; }
        if (g_ym.state == YM_END) {
            int result = SVC_Update_Finish();
            if (result != SVC_OK) { SVC_Ym_Fail(result); return; }
            g_ym.state = YM_DONE;
            g_ym.result = SVC_OK;
        }
        /* 最终 ACK 丢失：只重新 ACK，不重复写元数据。 */
        SVC_Ym_Send(YM_ACK);
        return;
    }
    if (g_ym.previousSize == size && number == g_ym.previousNumber &&
        memcmp(data, g_ym.previous, size) == 0) {
        SVC_Ym_Send(YM_ACK);
        if (g_ym.received == 0U) SVC_Ym_Send(YM_C);
        return;
    }
    if (g_ym.state == YM_HEADER) {
        if (number != 0U || !fileHeader(data, size)) { SVC_Ym_Fail(SVC_BAD_IMAGE); return; }
        g_ym.state = YM_DATA;
        g_ym.expected = 1;
    } else if (g_ym.state == YM_DATA && number == g_ym.expected) {
        int result = append(data, size);
        if (result != SVC_OK) { SVC_Ym_Fail(result); return; }
        ++g_ym.expected;
    } else {
        if (++g_ym.retries > APP_CFG_YM_RETRIES) SVC_Ym_Fail(SVC_BAD_OFFSET);
        else SVC_Ym_Send(YM_NAK);
        return;
    }
    memcpy(g_ym.previous, data, size);
    g_ym.previousSize = size;
    g_ym.previousNumber = number;
    g_ym.retries = 0;
    SVC_Ym_Send(YM_ACK);
    if (g_ym.received == 0U) SVC_Ym_Send(YM_C);
}
