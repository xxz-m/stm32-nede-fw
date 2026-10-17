/* App内部：校时/补传确认的四字整帧事务；STM32F103/QV，复用既有寄存器协议。 */
#ifndef APP_REGISTER_SYNC_H
#define APP_REGISTER_SYNC_H
#include "app_register.h"
typedef struct {
    AppRegisterSnapshot const *snapshot;
    AppCommandSource source;
    uint64_t now, time, ack;
    uint8_t time_seen,ack_seen,count;
    bool time_valid, duplicate, preflight;
    SvcRegisterStatus time_status,ack_status;
} AppRegisterSync;
void App_RegisterSync_Init(AppRegisterSync *,AppCommandSource,AppRegisterSnapshot const *);
SvcRegisterStatus App_RegisterSync_Read(void *,uint8_t,uint16_t *);
SvcRegisterStatus App_RegisterSync_Write(void *,uint8_t,uint16_t);
/** @brief 首遍无副作用校验后整组一次提交；缺字/重复/混写均拒绝，不暂存跨帧半组。 */
void App_RegisterSync_Commit(AppRegisterSync *,bool valid_frame);
#endif
