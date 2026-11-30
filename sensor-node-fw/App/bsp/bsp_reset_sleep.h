/* BSP层：一次性计划休眠票与早期启动分支；STM32F103/QV，不依赖应用对象。 */
#ifndef BSP_RESET_SLEEP_H
#define BSP_RESET_SLEEP_H
#include <stdint.h>
#include <stdbool.h>
/** @brief main最早调用，有效计划软件复位时仅RTC/按键STOP，真正唤醒后才返回。 */
void BSP_resetSleepBoot(void);
/** @brief 原STOP准入后生成一次性票；成功后调用方立即复位，不再进入普通STOP。 */
bool BSP_resetSleepPrepare(uint32_t deadline);
/** @brief Modem拥有的正常上报期限/开关，不通过BSP反向读取应用对象。 */
void BSP_resetSleepSchedule(uint32_t deadline,bool report_enabled);
/** @brief 正常初始化后读取已唤醒的原上报期限/开关；普通启动返回false。 */
bool BSP_resetSleepResume(uint32_t *deadline,bool *report_enabled);
bool BSP_resetSleepButton(void);
#endif
