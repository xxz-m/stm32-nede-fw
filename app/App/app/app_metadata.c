/** @file app_metadata.c
 * @brief 构建元数据占位；F103C8/QV，独立区域，After Build 原位回填。
 */
#include <stdint.h>
#include "app_config.h"
#if APP_CFG_IAP_ENABLE
/* NOTE (链接)：显式 keep 此节；初始化为无效状态，后处理失败不能启动。 */
__attribute__((section(".app_metadata"), used, aligned(4)))
const uint32_t App_metadata[9] = {0xffffffffU, 0xffffffffU, 0xffffffffU, 0xffffffffU, 0xffffffffU,
                                  0xffffffffU, 0xffffffffU, 0xffffffffU, 0xffffffffU};
#endif
