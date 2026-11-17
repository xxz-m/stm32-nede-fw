/** @file svc_device_protocol.h
 * @brief Service 层 V0.4 RS485 配置与采集帧，独立 App / F103C8 / QV。
 */
#ifndef SVC_DEVICE_PROTOCOL_H
#define SVC_DEVICE_PROTOCOL_H

#include "app_config.h"
#include <stdbool.h>
#include <stdint.h>

#define SVC_DEVICE_CONFIG_BYTES 7U
#define SVC_DEVICE_ERROR_BYTES 8U
#define SVC_DEVICE_START_BYTES 12U
#define SVC_DEVICE_ARM_BYTES 14U
#define SVC_DEVICE_MONITOR_STATUS_BYTES 6U
#define SVC_DEVICE_REG_BAUD 0x1001U
#define SVC_DEVICE_REG_RANGE 0x1002U
#define SVC_DEVICE_REG_HPF 0x1003U
#define SVC_DEVICE_REG_RESET 0x1004U /* 写 1 请求普通 MCU 复位，不属于持久参数。 */

typedef struct
{
    uint8_t address; /**< 设备地址 01..FF，00 留给发现。 */
    uint8_t baudCode; /**< 手册波特率档位 0..3。 */
    uint8_t range; /**< 协议量程 2、4、8，单位 g。 */
    uint8_t hpf; /**< 高通档位 0..6。 */
} SvcDeviceConfig;

typedef enum
{
    SVC_DEVICE_INVALID, /**< 帧不可执行，保持待命。 */
    SVC_DEVICE_DISCOVER, /**< 单机发现，回复当前地址。 */
    SVC_DEVICE_INFO, /**< 目标地址匹配，回复当前配置。 */
    SVC_DEVICE_SET_ADDRESS, /**< 单机固定报文修改地址。 */
    SVC_DEVICE_WRITE, /**< 匹配地址的寄存器写入。 */
    SVC_DEVICE_RESET, /**< 地址和 CRC 正确且向复位寄存器写 1。 */
    SVC_DEVICE_START, /**< 匹配地址的采集请求。 */
    SVC_DEVICE_ARM, /**< 匹配地址的监听布防请求。 */
} SvcDeviceCommand;

typedef struct
{
    uint32_t total; /**< 有效总组数，0 持续。 */
    uint16_t hz; /**< 请求频率或手册名义整数档位，单位 Hz。 */
    uint16_t reg; /**< 配置写入的协议寄存器地址。 */
    uint16_t value; /**< 配置写入的值。 */
    uint8_t groups; /**< 每帧 XYZ 组数。 */
    uint8_t axes; /**< 监听轴掩码，位 0～2 对应 XYZ。 */
    uint8_t hits; /**< 连续达标组数，0 等同 1。 */
    uint16_t thresholdMg; /**< 相对静止基准的阈值，单位 mg。 */
    uint16_t durationSeconds; /**< 触发后的采样秒数，0 为持续采样。 */
} SvcDeviceRequest;

/** @brief 配置字段是否可安全应用，供协议与 Flash 记录共用。 */
bool SVC_Device_ConfigValid(const SvcDeviceConfig *config);
/** @brief 返回合法波特率档位的 bps，非法档返回 0。 */
uint32_t SVC_Device_Baud(uint8_t baudCode);
/** @brief 校验完整接收段的长度、地址和 CRC，再解码命令。 */
SvcDeviceCommand SVC_Device_Parse(const uint8_t *data, uint16_t size, uint8_t address,
                                  SvcDeviceRequest *request);
/** @brief 按 V0.4 打包发现回复或 43 设备信息，out 至少 7 字节。 */
void SVC_Device_Report(uint8_t *out, const SvcDeviceConfig *config, bool discovery);
/** @brief 按 V0.4 打包 03 02 错误，out 至少 8 字节。 */
void SVC_Device_Error(uint8_t *out, uint8_t address, uint8_t error, uint16_t limit);
/** @brief 打包 03 05 监听状态，status 为 0 布防成功或 1 定时采样发送完成。 */
void SVC_Device_MonitorStatus(uint8_t *out, uint8_t address, uint8_t status);
/** @brief 校验采集请求，成功输出芯片 ODR 编码；否则返回手册错误码和带宽上限。 */
uint8_t SVC_Device_CheckStart(const SvcDeviceRequest *request, uint8_t baudCode,
                              uint8_t *odr, uint16_t *limit);
#endif
