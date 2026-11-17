/** @file svc_device_store.h
 * @brief 独立 App 的双页配置记录，由 Sensor AO 独占。
 */
#ifndef SVC_DEVICE_STORE_H
#define SVC_DEVICE_STORE_H

#include "svc_device_protocol.h"

#define SVC_DEVICE_RECORD_WORDS 6U

typedef struct
{
    uint16_t record[SVC_DEVICE_RECORD_WORDS]; /**< 准备写入的半字，最后一项为提交标志。 */
    uint16_t sequence; /**< 当前有效记录的序号，允许回绕。 */
    uint8_t activePage; /**< 当前有效页，2 表示尚无有效页。 */
    uint8_t targetPage; /**< 本次写入的非活动页。 */
    uint8_t written; /**< 已读回验证的半字数。 */
    bool erasing; /**< 等待页擦除，结束后才写第一项。 */
} SvcDeviceStore;

/** @brief 冷启动加载最后完整配置；两页均无效时使用默认值。 */
void SVC_DeviceStore_Load(SvcDeviceStore *store, SvcDeviceConfig *config);
/** @brief 开始写入新配置；成功发起擦除返回 true，随后必须推进到终态。 */
bool SVC_DeviceStore_Begin(SvcDeviceStore *store, const SvcDeviceConfig *config);
/** @brief 推进一步，返回 0 等待、1 提交成功、-1 擦写或读回失败。 */
int SVC_DeviceStore_Step(SvcDeviceStore *store);
#endif
