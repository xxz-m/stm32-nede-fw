/* BSP层：STM32F103 STOP许可、时钟与唤醒接口，QV；不依赖应用对象。 */
#ifndef BSP_POWER_H
#define BSP_POWER_H
#include <stdint.h>
#include <stdbool.h>
enum { BSP_WAKE_RTC=1U, BSP_WAKE_BUTTON=2U, BSP_WAKE_RELEASE=4U,
    BSP_WAKE_FALLBACK=8U, BSP_WAKE_CLOCK=16U };
typedef void (*BspPowerWakeSink)(void);
/** @brief 注册只投事件的唤醒回调；BSP保存原因，由接收者消费。 */
void BSP_powerSetSink(BspPowerWakeSink sink);
/** @brief 主上下文提交许可；epoch用于诊断，不替代最终硬件复核。 */
void BSP_powerPrepare(uint32_t epoch, uint32_t deadline_ms);
void BSP_powerCancel(void);
uint32_t BSP_powerTakeWake(void);
/** @brief ISR只记录原因并投递注册通知，不打印、不处理业务。 */
void BSP_powerWakeIsr(uint32_t reason);
/** @brief 从QV空闲钩子调用，返回时开放中断，不调度AO。 */
void BSP_powerIdle(void);
/** @brief 累加STOP经过时间，原HAL毫秒计数运行时仍为1kHz。 */
uint32_t BSP_powerElapsedMs(void);
/** @brief 时钟恢复；有界DWT周期超时，失败留在HSI并禁用STOP。 */
bool BSP_clockRestore(void);
/** @brief 按实际时钟重建调试串口，深睡前后只在队列排空时调用。 */
bool BSP_uartStop(bool suspend);
bool BSP_uartIdle(void);
bool BSP_adcIdle(void);
#endif
