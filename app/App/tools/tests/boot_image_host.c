/** @file boot_image_host.c
 * @brief 复用既有 Bootloader 原始 C 模拟端口，验证 App 的 SWD 和 IAP 镜像。
 */
#include "../../../../bootloadr/tests/test_storage.c"
API void host_load_swd(const uint8_t *app, uint32_t size, const uint8_t *metadata)
{
    assert(size >= 8 && size <= IAP_APP_MAX);
    memcpy((void *)IAP_APP_BASE, app, size);
    memcpy((void *)IAP_META_BASE, metadata, 36);
}
