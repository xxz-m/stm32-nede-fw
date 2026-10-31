/* Driver层：SCL3300电源命令仲裁；STM32F103共享SPI，内核无关。 */
#ifndef DRV_SCL3300_POWER_H
#define DRV_SCL3300_POWER_H
#include <stdbool.h>
/** @brief 初始化为未知休眠状态，首次工作也先执行唤醒。 */
void SCL_Power_Init(void);
/** @brief 设置整批采样所需电源状态，不打断在途帧。 */
void SCL_Power_Want(bool awake);
/** @brief 推进电源命令；只有返回true时主驱动才能访问SPI。 */
bool SCL_Power_Process(bool can_switch);
/** @brief 消费唤醒标志，要求主驱动重新初始化模式和自检。 */
bool SCL_Power_TakeWoke(void);
/** @brief 主驱动可以继续启动/采样，唤醒稳定等待已结束。 */
bool SCL_Power_Awake(void);
/** @brief 休眠SPI命令发送成功，失败时保持false。 */
bool SCL_Power_Sleeping(void);
#endif
