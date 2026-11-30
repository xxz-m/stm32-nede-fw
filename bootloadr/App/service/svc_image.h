/** @file svc_image.h
 * @brief Service 固件格式与纯校验；F103C8，裸机；保留既有包格式。
 */
#ifndef SVC_IMAGE_H
#define SVC_IMAGE_H
#include "app_config.h"
#include <stdint.h>
typedef struct {
    uint32_t magic, format, board, address, size, image_crc, version, header_crc;
} IapImageHeader;
/** @brief CRC32/ISO-HDLC，与 zlib.crc32 一致。 */
uint32_t SVC_Image_Crc32(const void *data, uint32_t size);
/** @brief 检查头 CRC、板型、地址与最大长度。 */
int SVC_Image_HeaderValid(const IapImageHeader *header);
/** @brief 检查 SRAM 栈边界、对齐及 App 内的 Thumb 入口。 */
int SVC_Image_VectorsValid(uint32_t sp, uint32_t reset, uint32_t size);
#endif
