/* App层：AO间睡眠准备/投票事件，STM32F103/QV；不访问寄存器。 */
#ifndef APP_POWER_H
#define APP_POWER_H
#include "qpc.h"
#include "app_config.h"
#include <stdint.h>
#include <stdbool.h>
typedef enum { APP_POWER_NODE, APP_POWER_SENSOR, APP_POWER_STORE,
    APP_POWER_BLE, APP_POWER_MODEM, APP_POWER_COUNT } AppPowerOwner;
typedef struct { QEvt super; uint32_t epoch; } AppPowerRequestEvt;
typedef struct { QEvt super; uint8_t owner; } AppPowerOwnerEvt;
typedef struct {
    QEvt super; uint32_t epoch, deadline;
    uint8_t owner; bool ready, timed;
} AppPowerVoteEvt;
#if APP_CFG_STOP_ENABLE != 0U
/** @brief 新业务撤销BSP许可并通知System，主上下文使用。 */
void App_Power_Activity(void);
/** @brief 所属AO消费恢复事件后确认，静态消息不占动态事件池。 */
void App_Power_Resumed(AppPowerOwner owner);
/** @brief 向System投递本AO的准备结果，旧epoch由System拒绝。 */
void App_Power_Vote(QEvt const *, AppPowerOwner, bool ready, bool timed, uint32_t deadline);
/** @brief 按需启停短周期过程定时器，不重置已运行的相位。 */
void App_Power_Timer(QTimeEvt *, bool needed, uint32_t ticks);
/** @brief 重新装载绝对期限的唤醒事件，最多60000拍以兼容QP16位计数器。 */
void App_Power_Wait(QTimeEvt *, uint32_t remaining_ms);
#else
#define App_Power_Activity() ((void)0)
#define App_Power_Resumed(owner) ((void)0)
#define App_Power_Timer(t,n,k) ((void)0)
#endif
#endif
