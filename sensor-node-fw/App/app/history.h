/* App层：历史队列消息接口；STM32F103/QV，由AO_Store独占Flash与队列状态。 */
#ifndef APP_HISTORY_H
#define APP_HISTORY_H
#include "qpc.h"
#include "svc_history_record.h"
typedef struct { QEvt super; SvcHistoryRecord record; } HistoryAppendEvt;
typedef struct { QEvt super; uint64_t sequence; } HistoryAckEvt;
typedef struct {
    QEvt super; SvcHistoryRecord record; uint64_t acknowledged, saved_token;
    bool ready, available, backlog;
} HistoryHeadEvt;
/** @brief 按值投递，队列/事件池满时返回false，调用者保留快照重试。 */
bool App_History_Append(SvcHistoryRecord const *);
/** @brief 模组发送成功后由Modem投递本地完成序号；复用持久检查点，不依赖云端回复。 */
bool App_History_Acknowledge(uint64_t sequence);
/** @brief 请求Store用事件返回当前队首，禁止跨AO共享可变记录。 */
void App_History_RequestHead(void);
/** @brief 以下仅在Store AO上下文调用；参数日志和历史作业串行。 */
void App_History_Init(void);
bool App_History_Busy(void);
/** @brief 仅Store上下文查询启动只读恢复阶段，写擦与后续队首推进不走加速循环。 */
bool App_History_Recovering(void);
/** @brief 冷恢复已启动或终止，且无事务/排队/待交付通知时才空闲。 */
bool App_History_Idle(void);
void App_History_Process(void);
void App_History_Dispatch(QEvt const *);
#endif
