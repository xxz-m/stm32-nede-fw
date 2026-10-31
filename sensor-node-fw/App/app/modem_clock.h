/* App层：AO_Modem独占的网络取时/RTC校准编排；STM32F103 / QV，无阻塞。 */
#ifndef APP_MODEM_CLOCK_H
#define APP_MODEM_CLOCK_H
#include "modem_component.h"
enum { MODEM_CLOCK_IDLE=0, MODEM_CLOCK_PENDING=1, MODEM_CLOCK_SUCCESS=2, MODEM_CLOCK_FAILED=3 };
typedef struct {
    uint64_t utc_ms;
    uint32_t received_ms, deadline_ms, retry_at_ms;
    uint8_t status;
    bool automatic, have_time, setting;
} ModemClock;
/** @brief 冷启动开启一次自动校时，成功后仅显式命令重新校时。 */
void App_ModemClock_Init(ModemClock *clock);
/** @brief 在线时受理一次校时；重复在途请求拒绝，不清除旧RTC。 */
bool App_ModemClock_Request(ModemClock *clock,ModemComponent *component);
/** @brief 增量消费UTC、等待RTC写提交；首次失败按配置周期重试。 */
void App_ModemClock_Process(ModemClock *clock,ModemComponent *component,uint32_t now);
/** @brief 收尾时只完成已接受的RTC作业，不新发自动查询。 */
void App_ModemClock_ProcessGated(ModemClock *,ModemComponent *,uint32_t now,bool allow_request);
#endif
