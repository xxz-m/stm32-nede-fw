/** @file svc_update.h
 * @brief Service 单 App 安装事务；F103C8，裸机；硬件访问仅经 BSP。
 */
#ifndef SVC_UPDATE_H
#define SVC_UPDATE_H
#include "svc_image.h"
enum { SVC_OK = 0, SVC_BAD_IMAGE = 2, SVC_BAD_STATE = 3, SVC_BAD_OFFSET = 4,
       SVC_FLASH_ERROR = 5, SVC_VERIFY_ERROR = 6, SVC_CANCELLED = 8, SVC_TIMEOUT = 9 };
/** @brief 验证已提交的 Flash 镜像；不依赖 RAM 会话状态。 */
int SVC_Update_Valid(void);
/** @brief 取得元数据；调用者必须先确认镜像有效。 */
const IapImageHeader *SVC_Update_Header(void);
/** @brief 核对头与首向量，先使元数据无效，再擦 App。 */
int SVC_Update_Begin(const IapImageHeader *header, uint32_t sp, uint32_t reset);
/** @brief 顺序追加真实镜像字节；奇数长度只允许在最终块。 */
int SVC_Update_Write(const uint8_t *data, uint32_t size);
/** @brief 对 Flash 全量校验后，最后写有效标志。 */
int SVC_Update_Finish(void);
/** @brief 丢弃 RAM 会话，不恢复被覆盖的 App。 */
void SVC_Update_Abort(void);
#endif
