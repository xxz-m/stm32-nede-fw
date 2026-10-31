/* App层：VG6328电源窗口编排，STM32F103/QV；硬件只经BSP。 */
#ifndef APP_BLE_POWER_H
#define APP_BLE_POWER_H
#include "ble_runtime.h"
typedef struct { bool on,draining; uint32_t started_ms,drain_ms; } BlePower;
/** @brief 上电启动一次；重复按键不重置正在运行的模组。 */
void App_BlePower_On(BlePower *, BleComponent *, BlePort *, BleConfig const *, BleRuntime *);
/** @brief 窗口结束且无连接时收尾关电；启动失败也有总期限。 */
void App_BlePower_Process(BlePower *, BleComponent *, BleRuntime *, bool exhausted);
#endif
