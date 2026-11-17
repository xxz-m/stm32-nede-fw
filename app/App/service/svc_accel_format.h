/** @file svc_accel_format.h
 * @brief Service层三轴ASCII输出；F103C8/QV，无HAL依赖，项目独立实现。
 */
#ifndef SVC_ACCEL_FORMAT_H
#define SVC_ACCEL_FORMAT_H
#include "drv_adxl355.h"
#include <stddef.h>
/** @brief 生成一整行原始计数及mg；返回有效字节数，截断则返回0。 */
size_t SVC_Accel_Format(char *line, size_t capacity, const DrvAccelSample *sample, uint32_t seq);
/** @brief 使用样本采集时的有效量程换算，供运行期量程切换使用。 */
size_t SVC_Accel_FormatRange(char *line, size_t capacity, const DrvAccelSample *sample,
                             uint32_t seq, uint8_t range);
#endif
