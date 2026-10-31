/* App层：AO_Store历史消息与持久服务编排；STM32F103/QV，状态仅本AO读写。 */
#include "history.h"
#include "svc_history.h"
#include "store.h"
#include "modem.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_log.h"
#include <string.h>
static struct {
    SvcHistory queue;
    SvcHistoryRecord pending[APP_CFG_HISTORY_PENDING_DEPTH];
    uint8_t read, count;
    uint64_t ack;
    uint64_t saved_token;
    uint32_t retry_ms;
    bool started, notify, initial_backlog, blocked;
} l_history;
/** @brief 有界分配并投递；QP/C的POST_X失败路径自行回收动态事件，禁止二次gc。 */
bool App_History_Append(SvcHistoryRecord const *record) {
    HistoryAppendEvt *event;
    Q_NEW_X(event,HistoryAppendEvt,0U,SYS_HISTORY_APPEND_SIG);
    if(!event) { return false; } event->record=*record;
    if(!QACTIVE_POST_X(AO_Store,&event->super,0U,(void *)0)) { return false; } return true;
}
bool App_History_Acknowledge(uint64_t sequence) {
    HistoryAckEvt *event;
    Q_NEW_X(event,HistoryAckEvt,0U,SYS_HISTORY_ACK_SIG);
    if(!event) { return false; } event->sequence=sequence;
    if(!QACTIVE_POST_X(AO_Store,&event->super,0U,(void *)0)) { return false; } return true;
}
void App_History_RequestHead(void) {
    static QEvt const event={(QSignal)SYS_HISTORY_HEAD_REQUEST_SIG,0U,0U};
    (void)QACTIVE_POST_X(AO_Store,&event,0U,(void *)0);
}
void App_History_Init(void) { memset(&l_history,0,sizeof(l_history)); SVC_History_Init(&l_history.queue); }
bool App_History_Busy(void) { return l_history.queue.busy; }
bool App_History_Recovering(void) {
    return !l_history.blocked && (!l_history.started ||
        (l_history.queue.busy && l_history.queue.operation==1U));
}
bool App_History_Idle(void) {
    /* 冷恢复尚未发起、通知尚未交付都需要Store继续推进，不能提前停表。 */
    return (l_history.started || l_history.blocked) && !l_history.notify &&
        !l_history.queue.busy && l_history.count==0U && l_history.ack==0U;
}
void App_History_Dispatch(QEvt const *e) {
    if(e->sig==SYS_HISTORY_APPEND_SIG) {
        if(l_history.count<APP_CFG_HISTORY_PENDING_DEPTH) {
            l_history.pending[(l_history.read+l_history.count)%APP_CFG_HISTORY_PENDING_DEPTH]=((HistoryAppendEvt const *)e)->record;
            ++l_history.count;
        } else { LOG_E("history: pending buffer full; sample rejected"); }
    } else if(e->sig==SYS_HISTORY_ACK_SIG) { l_history.ack=((HistoryAckEvt const *)e)->sequence; }
    else if(e->sig==SYS_HISTORY_HEAD_REQUEST_SIG) { l_history.notify=true; }
}
/** @brief 事件通知重复也安全：通信AO按持久序号识别同一队首。 */
static void notifyHead(void) {
#if APP_CFG_MODEM_ENABLE != 0U
    HistoryHeadEvt *e;
    Q_NEW_X(e,HistoryHeadEvt,0U,SYS_HISTORY_HEAD_SIG);
    if(!e) { return; }
    memset(&e->record,0,sizeof(e->record));
    e->ready=l_history.queue.ready && !l_history.queue.fault;
    e->available=e->ready && l_history.queue.head_valid;
    e->backlog=l_history.initial_backlog; e->acknowledged=l_history.queue.acknowledged;
    e->saved_token=l_history.saved_token;
    if(e->available) { e->record=l_history.queue.head; }
    if(!QACTIVE_POST_X(AO_Modem,&e->super,0U,(void *)0)) { return; }
#endif
    l_history.notify=false;
}
void App_History_Process(void) {
    SvcHistory *h=&l_history.queue; svc_status_t st;
    if(l_history.blocked) { if(l_history.notify) { notifyHead(); } return; }
    if(!l_history.started) {
        if(SVC_History_Load(h)==SVC_OK) {
            l_history.started=true;
            LOG_I("history: loading sectors=%u",(unsigned)APP_CFG_HISTORY_SECTORS);
        }
        else { l_history.blocked=true; l_history.notify=true; LOG_E("history: load rejected"); } return;
    }
    if(h->busy) {
        uint8_t operation=h->operation;
        SVC_History_Process(h);
        if(h->busy) { return; }
        if(h->result==SVC_OK) {
            if(operation==1U) { l_history.initial_backlog=h->head_valid; LOG_I("history: load complete"); }
            if(operation==2U) {
                l_history.saved_token=l_history.pending[l_history.read].sequence;
                l_history.read=(uint8_t)((l_history.read+1U)%APP_CFG_HISTORY_PENDING_DEPTH); --l_history.count;
                LOG_I("history: saved record=%llu utc_ms=%llu",(unsigned long long)h->pending.sequence,(unsigned long long)h->pending.timestamp_ms);
            }
            if(operation==3U) { l_history.ack=0U; LOG_I("history: sent record=%llu removed",(unsigned long long)h->acknowledged); }
            if(!h->head_valid) { l_history.initial_backlog=false; }
        } else {
            LOG_E("history: operation=%u failed=%u; records retained",(unsigned)operation,(unsigned)h->result);
            l_history.retry_ms=BSP_uptimeMs()+APP_CFG_HISTORY_RETRY_MS;
            if(operation==1U || h->fault) { l_history.blocked=true; }
        }
        l_history.notify=true; return;
    }
    if(l_history.notify) { notifyHead(); }
    if((int32_t)(BSP_uptimeMs()-l_history.retry_ms)<0) { return; }
    if(l_history.ack) {
        st=SVC_History_Ack(h,l_history.ack);
        if(st==SVC_OK && !h->busy) { l_history.ack=0U; l_history.notify=true; }
        else if(st!=SVC_OK) { LOG_W("history: out-of-order ACK refused"); l_history.ack=0U; }
        return;
    }
    if(l_history.count) {
        st=SVC_History_Append(h,&l_history.pending[l_history.read]);
        if(st!=SVC_OK) { l_history.retry_ms=BSP_uptimeMs()+APP_CFG_HISTORY_RETRY_MS; }
    }
}
