/* BSP内部接口：STM32F103RCT6 STOP引脚/外设时钟保存恢复，所属内核QV。
 * 仅由bsp_power.c在PRIMASK关闭、设备/队列空闲时调用，不供AO单独调度。 */
#ifndef BSP_POWER_IO_H
#define BSP_POWER_IO_H
#include <stdbool.h>
#include <stdint.h>
/** @brief 复核SPI/DMA/I2C硬件后保存并切换；忙或重复准备返回false且不修改现场。 */
bool BSP_powerIoSuspend(void);
/** @brief 返回最近一次接口准备失败原因位，不触碰外设或覆盖待取结果。 */
uint32_t BSP_powerIoBlocked(void);
/** @brief 开中断前恢复原门控/引脚/外设使能；未准备时无动作，不改输出锁存。 */
void BSP_powerIoResume(void);
#endif
