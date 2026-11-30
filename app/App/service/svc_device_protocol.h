/** @file svc_device_protocol.h
 * @brief 倾角仪 RS485 协议（03 10 / 03 11 / 03 12 / 03 13 / 03 14）编解码与准入。
 * @details Service 层，不访问硬件；CRC 与帧长规则见手册 5、6、7、8 节。
 */
#ifndef SVC_DEVICE_PROTOCOL_H
#define SVC_DEVICE_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>

#include "app_config.h"

#define SVC_DEVICE_ADDR_BROADCAST 0xFFU
#define SVC_DEVICE_CMD_CONFIG 0x02U /**< 配置帧偏移 1。 */
#define SVC_DEVICE_CMD_WRITE 0x01U /**< 写寄存器帧偏移 1。 */
#define SVC_DEVICE_CMD_READ 0x03U /**< 采集/停止帧偏移 1。 */
#define SVC_DEVICE_SUB_START 0x10U /**< 03 10 采集请求。 */
#define SVC_DEVICE_SUB_DATA 0x11U /**< 03 11 数据帧。 */
#define SVC_DEVICE_SUB_ERROR 0x12U /**< 03 12 错误帧。 */
#define SVC_DEVICE_SUB_STATUS 0x13U /**< 03 13 状态帧。 */
#define SVC_DEVICE_SUB_STOP 0x14U /**< 03 14 停止请求。 */

typedef struct
{
    uint8_t address; /**< 01..FF。 */
    uint8_t baudCode; /**< 00..03。 */
    uint8_t modeCode; /**< 00/02/04/08。 */
    uint8_t lpCode; /**< 00..06。 */
} SvcDeviceConfig;

typedef struct
{
    uint8_t mode; /**< 00 问询 / 01 持续 / 02 监听。 */
    uint16_t hz; /**< 请求采样率 1..2000。 */
    uint32_t total; /**< 总组数；持续填 0。 */
    uint8_t groups; /**< 每帧组数 1..13。 */
    uint8_t mask; /**< 数据掩码。 */
    uint8_t trigger; /**< 01 倾角 / 02 加速度。 */
    uint8_t axes; /**< 触发轴掩码。 */
    uint16_t threshold; /**< 触发阈值。 */
    uint8_t hits; /**< 连续达标组数。 */
} SvcDeviceRequest;

typedef struct
{
    int16_t angle[3]; /**< 0.01°。 */
    int16_t acc[3]; /**< 0.1 mg。 */
    int16_t temp; /**< 0.01 °C。 */
    uint32_t us; /**< 采样时刻。 */
} SvcDeviceSample;

/** @brief 报文解析结果，供 Sensor AO 分发命令。线上命令字由协议宏定义。 */
typedef enum
{
    SVC_CMD_INVALID = 0, /**< 帧校验失败、目标地址不匹配或命令格式无法识别。 */
    SVC_CMD_DISCOVER, /**< 发现设备，回复本机当前地址。 */
    SVC_CMD_INFO, /**< 查询设备信息，回复地址、波特率、模式和低通档位。 */
    SVC_CMD_SET_ADDRESS, /**< 修改设备地址，解析结果填入 newAddress。 */
    SVC_CMD_WRITE, /**< 写配置寄存器，解析结果填入 reg 和 value。 */
    SVC_CMD_START, /**< 03 10 开始采集，解析结果填入 request。 */
    SVC_CMD_STOP, /**< 03 14 停止当前采集。 */
    SVC_CMD_BAD_START /**< 本机 03 10 请求的 CRC 正确，但采集帧长度不合法。 */
} SvcDeviceCommand;

/** @brief CRC16/MODBUS，初值 0xFFFF，低字节先发。 */
uint16_t SVC_Device_Crc16(const uint8_t *data, uint16_t size);
/** @brief 掩码对应的单组字节数；非法掩码返回 0。 */
uint8_t SVC_Device_MaskBytes(uint8_t mask);
/** @brief 数据帧总长度 7+N*S；参数非法返回 0。 */
uint16_t SVC_Device_FrameBytes(uint8_t mask, uint8_t count);
/** @brief 解析一帧；输出寄存器/值/新地址等附加字段。 */
SvcDeviceCommand SVC_Device_Parse(const uint8_t *data, uint16_t size, uint8_t address,
                                  SvcDeviceRequest *request, uint16_t *reg, uint16_t *value,
                                  uint8_t *newAddress);
/** @brief 打包 43 信息帧（7 字节）。 */
uint16_t SVC_Device_BuildInfo(uint8_t *out, const SvcDeviceConfig *config);
/** @brief 打包发现回复（7 字节）。 */
uint16_t SVC_Device_BuildDiscovery(uint8_t *out, uint8_t address);
/** @brief 打包 03 12 错误帧（8 字节）。 */
uint16_t SVC_Device_BuildError(uint8_t *out, uint8_t address, uint8_t code, uint16_t limit);
/** @brief 打包 03 13 状态帧（6 字节）。 */
uint16_t SVC_Device_BuildStatus(uint8_t *out, uint8_t address, uint8_t status);
/** @brief 打包 03 11 数据帧；返回实际长度，参数非法返回 0。 */
uint16_t SVC_Device_BuildData(uint8_t *out, const SvcDeviceConfig *config,
                              const SvcDeviceRequest *request, const SvcDeviceSample *samples,
                              uint8_t count);
/** @brief 采集请求准入；返回 0 或错误码 01/02/03/04，01 时写上限。 */
uint8_t SVC_Device_Check(const SvcDeviceRequest *request, uint8_t baudCode, uint8_t lpCode,
                         uint16_t *limit);
/** @brief 波特率档位 → bps；非法返回 0。 */
uint32_t SVC_Device_Baud(uint8_t code);
/** @brief 低通档位对该模式是否合法。 */
bool SVC_Device_LpValid(uint8_t lpCode, uint8_t modeCode);
/** @brief 模式对应的芯片硬件截止频率（Hz）。 */
uint8_t SVC_Device_HwCutoff(uint8_t modeCode);
/** @brief 低通档位对应的标称截止频率（Hz）；00 返回 0 表示旁路。 */
uint8_t SVC_Device_LpCutoff(uint8_t lpCode);

#endif /* SVC_DEVICE_PROTOCOL_H */
