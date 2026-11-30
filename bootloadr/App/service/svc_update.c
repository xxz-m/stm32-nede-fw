/** @file svc_update.c
 * @brief Service 安装事务与提交；F103C8，裸机；原逻辑按层整理。
 */
#include "svc_update.h"
#include "bsp.h"
#include <string.h>
static IapImageHeader l_pending;
static uint32_t l_received;
static int l_updating;
const IapImageHeader *SVC_Update_Header(void)
{
    return (const IapImageHeader *)BSP_flashRead(IAP_META_BASE, sizeof(IapImageHeader));
}
int SVC_Update_Valid(void)
{
    const IapImageHeader *h = SVC_Update_Header();
    uint32_t marker;
    memcpy(&marker, BSP_flashRead(IAP_META_BASE + IAP_HEADER_SIZE, sizeof(marker)), sizeof(marker));
    if (marker != IAP_COMMIT || !SVC_Image_HeaderValid(h)) return 0;
    const uint32_t *v = (const uint32_t *)BSP_flashRead(IAP_APP_BASE, h->size);
    return SVC_Image_VectorsValid(v[0], v[1], h->size) &&
           SVC_Image_Crc32(v, h->size) == h->image_crc;
}
void SVC_Update_Abort(void) { l_updating = 0; l_received = 0; }
int SVC_Update_Begin(const IapImageHeader *h, uint32_t sp, uint32_t reset)
{
    SVC_Update_Abort();
    if (!SVC_Image_HeaderValid(h) || !SVC_Image_VectorsValid(sp, reset, h->size))
        return SVC_BAD_IMAGE;
    /* NOTE (掉电顺序)：元数据擦除并读回成功以前，不得擦 App。 */
    if (!BSP_flashErase(IAP_META_BASE, 1) ||
        !BSP_flashErase(IAP_APP_BASE, (h->size + IAP_PAGE_SIZE - 1U) / IAP_PAGE_SIZE))
        return SVC_FLASH_ERROR;
    l_pending = *h;
    l_updating = 1;
    return SVC_OK;
}
int SVC_Update_Write(const uint8_t *data, uint32_t size)
{
    if (!l_updating) return SVC_BAD_STATE;
    if (size == 0U || size > l_pending.size - l_received ||
        ((size & 1U) && size != l_pending.size - l_received)) return SVC_BAD_OFFSET;
    if (!BSP_flashProgram(IAP_APP_BASE + l_received, data, size, IAP_APP_END)) {
        SVC_Update_Abort();
        return SVC_FLASH_ERROR;
    }
    l_received += size;
    return SVC_OK;
}
int SVC_Update_Finish(void)
{
    if (!l_updating || l_received != l_pending.size) return SVC_BAD_STATE;
    const uint32_t *v = (const uint32_t *)BSP_flashRead(IAP_APP_BASE, l_pending.size);
    if (!SVC_Image_VectorsValid(v[0], v[1], l_pending.size) ||
        SVC_Image_Crc32(v, l_pending.size) != l_pending.image_crc) {
        SVC_Update_Abort();
        return SVC_VERIFY_ERROR;
    }
    uint32_t marker = IAP_COMMIT;
    int ok = BSP_flashProgram(IAP_META_BASE, (const uint8_t *)&l_pending,
                             sizeof(l_pending), IAP_FLASH_END) &&
             BSP_flashProgram(IAP_META_BASE + sizeof(l_pending), (const uint8_t *)&marker,
                              sizeof(marker), IAP_FLASH_END);
    SVC_Update_Abort();
    if (!ok) return SVC_FLASH_ERROR;
    return SVC_Update_Valid() ? SVC_OK : SVC_VERIFY_ERROR;
}
