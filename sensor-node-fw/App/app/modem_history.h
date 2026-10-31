/* App层：Modem持有的历史队首与待保存快照；STM32F103/QV，跨AO只用事件。 */
#ifndef APP_MODEM_HISTORY_H
#define APP_MODEM_HISTORY_H
#include "history.h"
#include "modem.h"
#include "modem_component.h"
typedef struct {
    SvcHistoryRecord head,pending;
    uint64_t acknowledged, inflight_sequence, complete_sequence;
    uint32_t token,next_send;
    bool ready,available,backlog,save_pending,append_sent,online,completion_posted,paced;
} ModemHistory;
/** @brief 初始化本AO状态。 */
void App_ModemHistory_Init(ModemHistory *);
/** @brief 接收Store不可变队首及持久提交通知，不直接读取Store内部状态。 */
void App_ModemHistory_Head(ModemHistory *,HistoryHeadEvt const *,uint32_t now);
/** @brief 固定同批时间/测量/网络信息；未保存前拒绝覆盖，保持背压。 */
bool App_ModemHistory_Capture(ModemHistory *,ModemMeasurementEvt const *,ModemComponent const *,uint16_t mask);
/** @brief 排队保存与补传；发送成功后先持久推进队首，再允许发送下一条。 */
void App_ModemHistory_Process(ModemHistory *,ModemComponent *,uint32_t now);
/** @brief 保存/完成事件始终推进，allow_send只限制新补传。 */
void App_ModemHistory_ProcessGated(ModemHistory *,ModemComponent *,uint32_t now,bool allow_send);
/** @brief 模组发送成功即请求Store移除对应记录；失败保留原记录，不等平台确认。 */
void App_ModemHistory_Published(ModemHistory *,bool success,uint32_t now);
#endif
