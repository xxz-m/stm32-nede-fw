/** @file svc_iap_control.h
 * @brief Service 层 IAP485 帧及设备地址解码；STM32F103C8，裸机。
 */
#ifndef SVC_IAP_CONTROL_H
#define SVC_IAP_CONTROL_H

#include <stdint.h>

#define SVC_IAP_GROUP 0x03U
#define SVC_IAP_ENTER 0x20U
#define SVC_IAP_RECEIVE 0x21U
#define SVC_IAP_STATUS 0x22U
#define SVC_IAP_RUN 0x23U
#define SVC_IAP_INFO 0x24U
#define SVC_IAP_REQUEST_SIZE 5U
#define SVC_IAP_REPLY_MAX 16U
#define SVC_IAP_CONFIG_SIZE 12U

/** @brief 确认固定长度请求的设备地址、命令组和 CRC，成功返回命令码。 */
uint8_t SVC_IapCommand(const uint8_t *frame, uint8_t address);
/** @brief 回填 CRC16/MODBUS，低字节在前，返回完整帧长度。 */
uint8_t SVC_IapFinishFrame(uint8_t *frame, uint8_t size);
/** @brief 写入低字节在前的 32 位字段。 */
void SVC_IapWriteU32(uint8_t *out, uint32_t value);
/** @brief 从两条已保存的 SCL3300 配置记录中选择最新的有效地址。 */
uint8_t SVC_IapAddress(const uint8_t *first, const uint8_t *second, uint8_t fallback);

#endif
