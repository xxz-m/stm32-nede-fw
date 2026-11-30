/* BSP层：STM32F103 LSI RTC的UTC毫秒与闹钟接口；QV主上下文使用。 */
#ifndef BSP_RTC_H
#define BSP_RTC_H
#include <stdint.h>
#include <stdbool.h>
/** @brief 非阻塞启动LSI；保留同源RTC，切换旧时钟源时复位后备域。 */
void BSP_rtcInit(void);
/** @brief 增量同步后备域/完成计数器写入，绝不忙等。 */
void BSP_rtcProcess(void);
/** @brief 成功时返回UTC Unix毫秒；尚未校时或RTC未同步时返回false。 */
bool BSP_rtcNowMs(uint64_t *milliseconds);
/** @brief 受理UTC毫秒校准；硬件忙或时间越界时拒绝，不覆盖原有效时间。 */
bool BSP_rtcSetMs(uint64_t milliseconds);
/** @brief 不要求UTC有效，读取RTC原始相对毫秒；校时/同步期间拒绝。 */
bool BSP_rtcRelativeMs(uint64_t *milliseconds);
/** @brief 按相对延时设置单次RTC闹钟，提前不足2秒唤醒；非阻塞写入。 */
bool BSP_rtcWakeArm(uint32_t delay_ms);
/** @brief 复位后最小启动使用原始RTC绝对毫秒，向上取整到秒，不提前唤醒。 */
bool BSP_rtcWakeArmAt(uint64_t deadline_ms);
bool BSP_rtcWakeReady(void);
void BSP_rtcWakeCancel(void);
#endif
