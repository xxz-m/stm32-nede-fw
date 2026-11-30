/** @file sensor_scl3300_monitor.c
 * @brief SCL3300 监听判定，STM32F103 独立版 App 层，由 QV Sensor AO 推进。
 */
#include "sensor_scl3300_monitor.h"
#include <string.h>

/** @brief 检查任一选中轴是否达到相对基准的绝对变化阈值。 */
static bool thresholdReached(const SclMonitor *monitor, const SvcDeviceRequest *request,
                             const int16_t values[3])
{
    int32_t groups = (int32_t)APP_CFG_DEVICE_MONITOR_BASELINE_GROUPS;
    int32_t threshold = (int32_t)request->threshold * groups;
    for (uint8_t axis = 0U; axis < 3U; ++axis)
    {
        if ((request->axes & (1U << axis)) != 0U)
        {
            /* 按相同倍数比较，避免将基准均值提前舍入。 */
            int32_t delta = (int32_t)values[axis] * groups - monitor->baselineSum[axis];
            if ((delta >= threshold) || (delta <= -threshold))
            {
                return true;
            }
        }
    }
    return false;
}

/** @brief 建立新的布防会话。 */
void SensorSclMonitor_reset(SclMonitor *monitor)
{
    (void)memset(monitor, 0, sizeof(*monitor));
    monitor->phase = SCL_MONITOR_BASELINE;
}

/** @brief 对同一份上报单位的倾角或加速度累计基准并判断触发。 */
SclMonitorAction SensorSclMonitor_sample(SclMonitor *monitor, const SvcDeviceRequest *request,
                                         const SvcDeviceSample *sample)
{
    const int16_t *values = (request->trigger == 1U) ? sample->angle : sample->acc;
    switch (monitor->phase)
    {
    case SCL_MONITOR_BASELINE:
        for (uint8_t axis = 0U; axis < 3U; ++axis)
        {
            monitor->baselineSum[axis] += values[axis];
        }
        ++monitor->baselineCount;
        if (monitor->baselineCount == APP_CFG_DEVICE_MONITOR_BASELINE_GROUPS)
        {
            monitor->phase = SCL_MONITOR_ARMED;
            return SCL_MONITOR_NOTIFY_ARMED;
        }
        break;
    case SCL_MONITOR_ARMED:
        if (!thresholdReached(monitor, request, values))
        {
            monitor->consecutive = 0U;
            break;
        }
        ++monitor->consecutive;
        /* 检查前递增，hits 为 00 或 01 时都由首个达标样本触发。 */
        if (monitor->consecutive >= request->hits)
        {
            monitor->phase = SCL_MONITOR_REPORTING;
            return SCL_MONITOR_EMIT;
        }
        break;
    case SCL_MONITOR_REPORTING:
        return SCL_MONITOR_EMIT;
    case SCL_MONITOR_RELEASE:
        if (!thresholdReached(monitor, request, values))
        {
            monitor->consecutive = 0U;
            monitor->phase = SCL_MONITOR_ARMED;
        }
        break;
    case SCL_MONITOR_DRAINING:
    default:
        break;
    }
    return SCL_MONITOR_SKIP;
}
