/* Driver层：W25Q32JV电源事务；共享SPI，内核无关。 */
#ifndef DRV_W25Q32_POWER_H
#define DRV_W25Q32_POWER_H
#include <stdbool.h>
/** @brief 初始化未知硬件状态，首次事务先AB，兼容MCU单独复位。 */
void W25_Power_Init(void);
/** @brief Store声明逻辑空闲；不会中断当前存储作业。 */
void W25_Power_Idle(bool idle);
/** @brief 新作业请求唤醒，也允许从上次电源事务失败恢复。 */
void W25_Power_Work(void);
/** @brief 返回1可工作、0等待、-1唤醒失败；先收在途事务再返回。 */
int W25_Power_Process(bool job_busy, bool job_pending);
/** @brief 已完成B9事务及进入等待。 */
bool W25_Power_Sleeping(void);
#endif
