/* App 层：测量模式和上传选择的持久配置接口；STM32F103 / QP/C QV。
 * 复用 Store 参数影子，不持有第二份可变配置；硬件生效由采样 AO 负责。 */
#ifndef APP_MEASUREMENT_CONFIG_H
#define APP_MEASUREMENT_CONFIG_H
#include "svc_param.h"
/** @brief 读取期望模式（1～4）；旧记录缺字段或异常值回到编译期默认值。 */
uint8_t App_MeasurementConfig_Mode(void);
/** @brief 读取上传类别掩码（1～15）；只控制上报，不影响寄存器查询。 */
uint16_t App_MeasurementConfig_ReportMask(void);
/** @brief 更新模式影子并异步保存；当前批次结束后由采样 AO 非阻塞切换。 */
svc_status_t App_MeasurementConfig_SetMode(uint16_t mode);
/** @brief 更新上传选择并异步保存；不改已经冻结的在途发布报文。 */
svc_status_t App_MeasurementConfig_SetReportMask(uint16_t mask);
#endif
