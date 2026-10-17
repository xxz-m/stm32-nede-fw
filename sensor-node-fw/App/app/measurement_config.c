/* App 层：测量配置的校验与 Store 接入；STM32F103 / QP/C QV，不访问硬件。 */
#include "measurement_config.h"
#include "store.h"
#include <stdio.h>
/** @brief 数值异常时使用配置默认值，避免损坏记录改变硬件模式或关闭全部上报。 */
static uint32_t readValue(uint8_t id, uint32_t max, uint32_t fallback) {
    uint32_t value;
    if (!SVC_Param_TextToU32(App_Store_Value(id), &value) || value == 0U || value > max) {
        return fallback;
    }
    return value;
}
uint8_t App_MeasurementConfig_Mode(void) {
    return (uint8_t)readValue(SVC_PARAM_MEASUREMENT_MODE, 4U, APP_CFG_SCL3300_MODE);
}
uint16_t App_MeasurementConfig_ReportMask(void) {
    return (uint16_t)readValue(SVC_PARAM_REPORT_MASK, APP_CFG_REGISTER_REPORT_MASK_VALID,
                               APP_CFG_REGISTER_REPORT_MASK);
}
/** @brief 存储不可用时拒绝写入；成功仅表示更新影子和受理异步保存。 */
static svc_status_t setValue(uint8_t id, uint16_t value) {
    AppStoreInfo info;
    /* 使用参数文本上限，完整容纳uint16转换；不依赖编译器跨调用推导业务范围。 */
    char text[SVC_PARAM_VALUE_MAX];
    App_Store_Info(&info);
    if (!info.resolved || !info.present || APP_CFG_STORE_ENABLE == 0U) { return SVC_ERR_STATE; }
    (void)snprintf(text, sizeof(text), "%u", (unsigned)value);
    return App_Store_SetName(SVC_Param_Name(id), text);
}
svc_status_t App_MeasurementConfig_SetMode(uint16_t mode) {
    if (mode < 1U || mode > 4U) { return SVC_ERR_RANGE; }
    return setValue(SVC_PARAM_MEASUREMENT_MODE, mode);
}
svc_status_t App_MeasurementConfig_SetReportMask(uint16_t mask) {
    if (mask == 0U || (mask & ~APP_CFG_REGISTER_REPORT_MASK_VALID) != 0U) { return SVC_ERR_RANGE; }
    return setValue(SVC_PARAM_REPORT_MASK, mask);
}
