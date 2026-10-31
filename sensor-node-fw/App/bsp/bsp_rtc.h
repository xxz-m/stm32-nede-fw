/* BSP层：STM32F103 LSE RTC的UTC毫秒接口；QV主上下文使用，无RTC中断。 */
#ifndef BSP_RTC_H
#define BSP_RTC_H
#include <stdint.h>
#include <stdbool.h>
/** @brief 启动LSE，不等待晶振稳定；保留软复位前的有效RTC，VBAT仅主电源。 */
void BSP_rtcInit(void);
/** @brief 增量同步后备域/完成计数器写入，绝不忙等。 */
void BSP_rtcProcess(void);
/** @brief 成功时返回UTC Unix毫秒；尚未校时/晶振未就绪时返回false。 */
bool BSP_rtcNowMs(uint64_t *milliseconds);
/** @brief 受理UTC毫秒校准；硬件忙或时间越界时拒绝，不覆盖原有效时间。 */
bool BSP_rtcSetMs(uint64_t milliseconds);
/** @brief 不要求UTC有效，读取RTC原始相对毫秒；校时/同步期间拒绝。 */
bool BSP_rtcRelativeMs(uint64_t *milliseconds);
/** @brief 按相对延时设置单次RTC闹钟，提前不足2秒唤醒；非阻塞写入。 */
bool BSP_rtcWakeArm(uint32_t delay_ms);
bool BSP_rtcWakeReady(void);
void BSP_rtcWakeCancel(void);
#endif
