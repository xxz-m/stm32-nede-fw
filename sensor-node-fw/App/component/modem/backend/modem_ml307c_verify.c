/* Component内部层：ML307C先核验后复用的连接计划；标准C，无HAL/QP依赖。
 * 依据度云系列手册97/99/121/150/152/157/159/163页；全量配置仍由原后端负责。 */
#include "modem_ml307c_verify.h"
#include <stdio.h>
#include <string.h>
#if MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C
#define VERIFY_STEP(op_) {op_,MODEM_STEP_ONCE,MODEM_COMPONENT_TIMEOUT_MS,MODEM_COMPONENT_AT_RETRY_MS,0U,1U,0,0U}
ModemStep const Modem_Ml307cVerifyPlan[MODEM_ML307C_VERIFY_STEPS] = {
    {MODEM_OP_PROBE,MODEM_STEP_REPEAT,MODEM_COMPONENT_PROBE_TIMEOUT_MS,MODEM_COMPONENT_AT_RETRY_MS,MODEM_COMPONENT_PROBE_BUDGET_MS,MODEM_COMPONENT_PROBE_ATTEMPTS,0,0U},
    {MODEM_OP_SIGNAL,MODEM_STEP_OPTIONAL,MODEM_COMPONENT_TIMEOUT_MS,MODEM_COMPONENT_AT_RETRY_MS,0U,1U,0,0U},
    VERIFY_STEP(MODEM_OP_TASK), VERIFY_STEP(MODEM_OP_SERVER),
    VERIFY_STEP(MODEM_OP_PLATFORM), VERIFY_STEP(MODEM_OP_AUTH),
    VERIFY_STEP(MODEM_OP_MSGHEAD), VERIFY_STEP(MODEM_OP_ROUTE_DOWN),
    VERIFY_STEP(MODEM_OP_TOPIC_SUB), VERIFY_STEP(MODEM_OP_TOPIC_PUB),
    {MODEM_OP_CHANNEL_STATE,MODEM_STEP_REPEAT,MODEM_COMPONENT_TIMEOUT_MS,MODEM_COMPONENT_POLL_INTERVAL_MS,MODEM_COMPONENT_REUSE_WAIT_MS,1U,0,0U}
};
#undef VERIFY_STEP
/** @brief 诊断及通道状态沿用原命令，其余项仅查询，不发送RESET。 */
bool Modem_Ml307cVerifyBuild(ModemComponent *m,uint8_t step,char *expected,size_t capacity) {
    ModemOp op; char const *command=0; int size; uint8_t i;
    if(step>=MODEM_ML307C_VERIFY_STEPS || capacity<3U) { return false; }
    op=Modem_Ml307cVerifyPlan[step].op;
    switch(op) {
        case MODEM_OP_TASK: command="AT+DTUTASK=1?"; break;
        case MODEM_OP_SERVER: command="AT+MQTT=1?"; break;
        case MODEM_OP_PLATFORM: command="AT+MQTTPLATFORM=1?"; break;
        /* NOTE (2.1.40实机)：无问号返回CME4；采用手册155页带问号的查询示例。 */
        case MODEM_OP_AUTH: command="AT+MQTTAUTH=1?"; break;
        case MODEM_OP_MSGHEAD: command="AT+DTUMSGHEAD?"; break;
        case MODEM_OP_ROUTE_DOWN: command="AT+DTUPSDN=1?"; break;
        case MODEM_OP_TOPIC_SUB: command="AT+MQTTSUB=1?"; break;
        case MODEM_OP_TOPIC_PUB: command="AT+MQTTPUB=1?"; break;
        default:
            for(i=0U;i<Modem_Ml307c_Backend.plan_count;++i) {
                if(Modem_Ml307c_Backend.plan[i].op==op) { break; }
            }
            if(i==Modem_Ml307c_Backend.plan_count ||
               !Modem_Ml307c_Backend.build(m,i,expected,capacity)) { return false; }
            strcpy(expected,"OK"); return true;
    }
    size=snprintf(m->command,sizeof(m->command),"%s",command);
    strcpy(expected,"OK");
    return size>=0 && (size_t)size<sizeof(m->command);
}
/** @brief 必须完整接收最终OK；核验失败不能通过旧会话状态冒充成功。 */
bool Modem_Ml307cVerifyApply(ModemComponent *m,uint8_t step) {
    ModemOp op; uint8_t i;
    if(step>=MODEM_ML307C_VERIFY_STEPS || m->startup_response_overflow) { return false; }
    op=Modem_Ml307cVerifyPlan[step].op;
    if(op==MODEM_OP_PROBE) { return true; }
    if(op==MODEM_OP_SIGNAL) {
        for(i=0U;i<Modem_Ml307c_Backend.plan_count;++i) {
            if(Modem_Ml307c_Backend.plan[i].op==op) { return Modem_Ml307c_Backend.apply(m,i); }
        }
        return false;
    }
    return Modem_Ml307cVerifyConfig(m,op);
}
#endif
