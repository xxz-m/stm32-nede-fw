/** @file app_boot.h
 * @brief App 层启动装配；F103C8 Bootloader，裸机，项目独立实现。
 */
#ifndef APP_BOOT_H
#define APP_BOOT_H
#include <stdint.h>
/** @brief 初始化启动决策状态；测试与主循环共用。 */
void App_bootStart(void);
/** @brief 有界推进自动启动与接收超时。 */
void App_bootPoll(void);
/** @brief 分流单字节到协议或控制命令。 */
void App_bootInput(uint8_t byte);
/** @brief BSP 初始化后进入启动决策及升级服务循环。 */
void App_bootRun(void);
#endif
