/** @file sensor_scl3300_monitor.h
 * @brief SCL3300 监听判定，由 STM32F103 独立版的 QV Sensor AO 持有状态。
 */
#ifndef SENSOR_SCL3300_MONITOR_H
#define SENSOR_SCL3300_MONITOR_H

#include "svc_device_protocol.h"

typedef enum
{
    SCL_MONITOR_BASELINE, /**< 收集布防基准。 */
    SCL_MONITOR_ARMED, /**< 等待连续达标。 */
    SCL_MONITOR_REPORTING, /**< 从确认触发样本起上报。 */
    SCL_MONITOR_DRAINING, /**< 已采齐，等待末帧发完。 */
    SCL_MONITOR_RELEASE, /**< 等信号回到阈值以下再布防。 */
} SclMonitorPhase;

typedef enum
{
    SCL_MONITOR_SKIP, /**< 本组用于监听判定。 */
    SCL_MONITOR_NOTIFY_ARMED, /**< 本组完成基准，需回复布防成功。 */
    SCL_MONITOR_EMIT, /**< 本组加入触发后的数据帧。 */
} SclMonitorAction;

typedef struct
{
    int32_t baselineSum[3]; /**< 布防期间各轴样本之和。 */
    SclMonitorPhase phase; /**< 当前监听状态。 */
    uint8_t baselineCount; /**< 已收集的基准组数。 */
    uint8_t consecutive; /**< 连续达标组数。 */
} SclMonitor;

/** @brief 清空上一次会话的监听基准和连续计数。 */
void SensorSclMonitor_reset(SclMonitor *monitor);
/** @brief 用本组工程量推进监听状态，返回 AO 需执行的动作。 */
SclMonitorAction SensorSclMonitor_sample(SclMonitor *monitor, const SvcDeviceRequest *request,
                                         const SvcDeviceSample *sample);

#endif
