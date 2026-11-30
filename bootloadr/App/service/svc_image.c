/** @file svc_image.c
 * @brief Service 固件头、CRC32 与向量校验；F103C8，裸机，项目独立实现。
 */
#include "svc_image.h"

uint32_t SVC_Image_Crc32(const void *data, uint32_t size)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFUL;
    while (size-- != 0U) {
        crc ^= *p++;
        for (uint32_t bit = 0; bit < 8U; ++bit) {
            crc = (crc >> 1) ^ ((0U - (crc & 1U)) & 0xEDB88320UL);
        }
    }
    return crc ^ 0xFFFFFFFFUL;
}

int SVC_Image_HeaderValid(const IapImageHeader *h)
{
    return h->magic == IAP_IMAGE_MAGIC && h->format == IAP_FORMAT &&
           h->board == IAP_BOARD_ID && h->address == IAP_APP_BASE &&
           h->size >= 8U && h->size <= IAP_APP_MAX &&
           h->header_crc == SVC_Image_Crc32(h, 28U);
}

int SVC_Image_VectorsValid(uint32_t sp, uint32_t reset, uint32_t size)
{
    return size >= 8U && size <= IAP_APP_MAX &&
           sp > IAP_RAM_BASE && sp <= IAP_RAM_END && (sp & 7U) == 0U &&
           (reset & 1U) != 0U && (reset & ~1UL) >= IAP_APP_BASE + 8U &&
           (reset & ~1UL) < IAP_APP_BASE + size;
}
