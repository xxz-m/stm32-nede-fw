/* App层：AO_System持有的STOP准备会话；STM32F103/QV。 */
#ifndef SYSTEM_POWER_H
#define SYSTEM_POWER_H
#include "app_power.h"
typedef struct {
    uint32_t epoch, votes, deadline, debug_until, started;
    uint32_t resume_pending, resume_posted;
    uint32_t last_diag_ms;
    uint8_t last_busy;
    bool preparing, permitted, fault;
} SystemPower;
/** @brief 构造、处理电源事件；返回true表示事件已消费。 */
void App_SystemPower_Init(SystemPower *);
bool App_SystemPower_Handle(SystemPower *, QEvt const *, QTimeEvt *, bool reboot);
/** @brief AO启动后接入唤醒事件，避免向未启动队列投递。 */
void App_SystemPower_Connect(void);
#endif
