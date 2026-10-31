/* App层：寄存器设备语义与调用方持有的测量快照；STM32F103 / QV。 */
#ifndef APP_REGISTER_H
#define APP_REGISTER_H
#include "app_command.h"
#include "svc_register.h"

typedef struct {
    int32_t angle_cdeg[3];
    int32_t acc_mg[3];
    int32_t temperature_cC;
    uint16_t battery_mV;
    bool valid;
    bool battery_valid;
    uint64_t history_head, history_acked; /* Store事件送达后由各自AO持有。 */
    bool history_ready;
    uint16_t time_sync_status; /* 0空闲/1查询或提交中/2成功/3失败，由Modem AO持有。 */
    /* 同一AO内同步执行的命令端口；串口/BLE来源不能调用，不跨AO共享电源状态。 */
    void *online_context;
    uint16_t (*online_remaining)(void *);
    bool (*online_hold)(void *,uint16_t);
} AppRegisterSnapshot;

/** @brief 映射一个设备寄存器；context为所属AO的只读同批快照，可为NULL。 */
SvcRegisterStatus App_Register_Read(void *context, uint8_t address, uint16_t *value);
/** @brief 写入周期/模式/选择；64位校时与确认由整帧事务适配器处理。 */
SvcRegisterStatus App_Register_Write(void *context, uint8_t address, uint16_t value);
/** @brief 统一串口/云端寄存器语义，回复按来源选用AT文本或纯负载。 */
bool App_Register_Dispatch(AppCommandRequest const *request,
                           AppRegisterSnapshot const *snapshot, AppCommandResult *result);
#endif
