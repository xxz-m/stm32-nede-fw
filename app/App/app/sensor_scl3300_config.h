/** @file sensor_scl3300_config.h
 * @brief STM32F103 独立版的 SCL3300 配置事务，由 QV Sensor AO 独占。
 */
#ifndef SENSOR_SCL3300_CONFIG_H
#define SENSOR_SCL3300_CONFIG_H

#include "drv_scl3300.h"
#include "svc_device_store.h"

typedef enum
{
    SCL_CONFIG_IDLE, /**< 可以受理新配置。 */
    SCL_CONFIG_MODE, /**< 等待测量模式写入和芯片读回。 */
    SCL_CONFIG_SAVE, /**< 等待 Flash 提交并读回。 */
    SCL_CONFIG_REPLY, /**< 等待回填进入串口发送队列。 */
    SCL_CONFIG_WAIT_TC, /**< 等待回填的最后一个停止位发完。 */
} SclConfigPhase;

typedef struct
{
    SvcDeviceStore store; /**< 双页存储事务。 */
    SvcDeviceConfig current; /**< 当前生效的配置，供查询和采集使用。 */
    SvcDeviceConfig pending; /**< 等待读回和保存的配置。 */
    SclConfigPhase phase; /**< 当前事务阶段。 */
    uint32_t replySince; /**< 回填开始等待的时间。 */
    uint32_t txFrames; /**< 回填入队前的 UART TC 计数。 */
    uint32_t txDrops; /**< 回填入队前的串口丢帧计数。 */
    uint8_t echo[7]; /**< 原样回填副本，接收缓冲可立即释放。 */
    bool restart; /**< 回填成功后需要复位。 */
    bool communicationSaved; /**< 新通信参数已提交，回复异常时也必须收敛到该配置。 */
} SclConfig;

/** @brief 从 Flash 选择生效配置，再设置串口和驱动初始模式。 */
void SensorSclConfig_init(SclConfig *config, DrvScl3300 *device, uint32_t now);
/** @brief 受理解析后的改地址或写寄存器请求。 */
void SensorSclConfig_request(SclConfig *config, DrvScl3300 *device,
                             SvcDeviceCommand command, uint16_t reg, uint16_t value,
                             const uint8_t frame[7], uint32_t now);
/** @brief 收取测量模式的芯片读回结果，成功时开始持久化。 */
void SensorSclConfig_modeResult(SclConfig *config, DrvScl3300 *device,
                                const DrvScl3300Result *result, uint32_t now);
/** @brief 按事件推进一次 Flash 或回填操作。 */
void SensorSclConfig_step(SclConfig *config, DrvScl3300 *device, uint32_t now);

#endif
