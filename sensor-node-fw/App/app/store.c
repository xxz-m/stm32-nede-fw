/*============================================================================
 * store.c —— App 层：AO_Store，参数 RAM 影子与 NOR 配置日志编排
 * 目标平台：STM32F103RCT6；所属内核：QP/C 6.9.1 QV。
 * 只调用 svc_param/svc_config_journal 与 BSP；不依赖具体存储芯片。
 * NOTE (失败)：保存失败保留 dirty 并停止无限重试；下一次编辑可重新尝试。
 *===========================================================================*/
#include "store_internal.h"
#include "app_power.h"
#include "app_health.h"
#include "drv_storage.h"
#include "history.h"
#include "app_prio.h"
#include "app_signals.h"
#include "bsp.h"
#include "svc_log.h"
#include <string.h>
Q_DEFINE_THIS_MODULE("store")
void Q_onAssert(char const * const module, int loc);
Store STORE_instance;
QActive * const AO_Store = &STORE_instance.super;
static QEvt const *l_queue[8];
static volatile bool l_dma_scan;
#define STORE_TICKS ((APP_CFG_STORE_PROCESS_PERIOD_MS * BSP_TICKS_PER_SEC) / 1000U)
/** @brief 只有启动只读恢复可按完成事件连贯推进，写擦仍按原周期让出。 */
static bool scanActive(Store const *me) {
    return APP_CFG_STORE_DMA_SCAN_ENABLE!=0U &&
        (me->phase==STORE_LOADING || (me->present && App_History_Recovering()));
}
/** @brief 一次成功或失败的装载都结束启动等待；读错误时禁止覆盖介质。 */
static void loadFinished(Store *me) {
    SvcConfigJournalInfo info;
    SVC_ConfigJournal_Info(&me->journal, &info);
    me->present = info.present;
    if (SVC_ConfigJournal_Result(&me->journal) == SVC_OK) {
        if (info.loaded && SVC_Param_Decode(&me->param, SVC_ConfigJournal_Record(&me->journal), info.length) == SVC_OK) {
            me->param.from_media = true;
            LOG_I("store: loaded ver=%u seq=%u gen=%lu offset=0x%04lX",
                  (unsigned)me->param.config_version, (unsigned)me->param.slot_seq,
                  (unsigned long)info.generation, (unsigned long)info.address);
        } else { LOG_I("store: blank flash, using built-in defaults"); }
    } else {
        ++me->failed; me->blocked = true;
        LOG_E("store: flash load failed (%u), using defaults; media writes disabled",
              (unsigned)SVC_ConfigJournal_Result(&me->journal));
    }
    me->param.dirty = false; me->resolved = true; me->phase = STORE_READY;
}
/** @brief 对当前影子编码一次；服务复制记录，后续编辑不改变正在写入的快照。 */
static void beginSave(Store *me) {
    uint8_t record[SVC_PARAM_RECORD_MAX];
    size_t length;
    svc_status_t st;
    me->next_version = (uint16_t)(me->param.config_version + 1U);
    me->next_seq = (uint8_t)(me->param.slot_seq + 1U);
    length = SVC_Param_Encode(&me->param, me->next_version, me->next_seq, record, sizeof(record));
    if (length == 0U) { me->blocked = true; ++me->failed; return; }
    st = SVC_ConfigJournal_SaveStart(&me->journal, record, (uint16_t)length);
    if (st == SVC_OK) { me->save_edit_seq = me->edit_seq; me->phase = STORE_SAVING; }
    else if (st != SVC_ERR_BUSY) {
        ++me->failed; me->blocked = true;
        LOG_E("store: save rejected (%u), change not persisted", (unsigned)st);
    }
}
/** @brief 只有提交和最终回读均正确才更新版本及清 dirty。 */
static void saveFinished(Store *me) {
    if (SVC_ConfigJournal_Result(&me->journal) == SVC_OK) {
        SvcConfigJournalInfo info;
        SVC_ConfigJournal_Info(&me->journal, &info);
        me->param.config_version = me->next_version; me->param.slot_seq = me->next_seq;
        me->param.from_media = true; me->param.dirty = me->edit_seq != me->save_edit_seq;
        ++me->saved; me->attempts = 0U;
        LOG_I("store: saved ver=%u seq=%u gen=%lu offset=0x%04lX %u B",
              (unsigned)me->next_version, (unsigned)me->next_seq,
              (unsigned long)info.generation, (unsigned long)info.address, (unsigned)info.length);
    } else {
        ++me->failed;
        if (++me->attempts > APP_CFG_STORE_RETRY) { me->blocked = true; }
        LOG_E("store: save failed (%u), dirty retained, retry=%u blocked=%u",
              (unsigned)SVC_ConfigJournal_Result(&me->journal), (unsigned)me->attempts, me->blocked ? 1U : 0U);
    }
    me->phase = STORE_READY;
}
/** @brief 推进日志或 I2C 诊断；所有存储作业只由本 AO 持有。 */
static void processWork(Store *me) {
    if (me->phase == STORE_DISABLED) { return; }
    if (App_History_Busy()) { App_History_Process(); return; }
    if (me->phase == STORE_LOADING || me->phase == STORE_SAVING) {
        SVC_ConfigJournal_Process(&me->journal);
        if (SVC_ConfigJournal_State(&me->journal) == SVC_STORAGE_BUSY) { return; }
        if (me->phase == STORE_LOADING) { loadFinished(me); } else { saveFinished(me); }
        return;
    }
    if (me->param.dirty && !me->blocked && me->present) { beginSave(me); return; }
    if(me->present) { App_History_Process(); }
    App_Store_ScanProcess(); /* 保留 AT+I2C? 诊断，独立于 Flash 参数介质。 */
}
/** @brief 日志/历史/参数全部空闲才请求睡眠，睡眠SPI也由Store节拍收回。 */
static void process(Store *me) {
    unsigned i,steps=scanActive(me)?APP_CFG_STORE_SCAN_STEP_BUDGET:1U;
    l_dma_scan=scanActive(me);
    for(i=0U;i<steps;++i) {
        processWork(me);
        if(!scanActive(me) || BSP_spiIsBusy() || DRV_Storage_NeedsDelay()) { break; }
    }
    l_dma_scan=scanActive(me);
    if(me->phase!=STORE_DISABLED) { SVC_Storage_IdleProcess(App_Store_IsIdle()); }
}
/** @brief 单状态 AO，周期推进 DMA 结果和芯片 BUSY，禁止原地等待。 */
static QState handle(Store * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG: QTimeEvt_armX(&me->tick, STORE_TICKS, STORE_TICKS); return Q_HANDLED();
        case STORE_TICK_SIG: case STORE_BUS_SIG: case STORE_CMD_SIG: process(me); return Q_HANDLED();
        case SYS_HISTORY_APPEND_SIG: case SYS_HISTORY_ACK_SIG: case SYS_HISTORY_HEAD_REQUEST_SIG:
            App_History_Dispatch(e); return Q_HANDLED();
        default: return Q_SUPER(&QHsm_top);
    }
}
/** @brief 存储芯片确认睡眠后才停节拍，编辑或历史事件立即恢复推进。 */
static QState active(Store * const me, QEvt const * const e) {
    static uint32_t health_progress;
    static bool health_needed;
    bool health_need=!App_Store_IsIdle() || !DRV_Storage_IsSleeping();
    if((health_need && !health_needed) || e->sig==SYS_POWER_RESUME_SIG || e->sig==Q_ENTRY_SIG) { health_progress=BSP_uptimeMs(); }
    health_needed=health_need;
    if(App_Health_Request(e,2U,health_need,health_progress)) { return Q_HANDLED(); }
    if(e->sig==STORE_TICK_SIG) { health_progress=BSP_uptimeMs(); }
    if(e->sig>=Q_USER_SIG && e->sig!=SYS_POWER_PREPARE_SIG && e->sig!=SYS_POWER_RESUME_SIG) { BSP_faultCheckpoint(2U,e->sig,BSP_FAULT_STAGE_EVENT,0U); }
    /* NOTE (QP内部探测)：0号父状态查询和INIT不得提前装载ENTRY拥有的时间事件。 */
    if(e->sig<Q_USER_SIG && e->sig!=Q_ENTRY_SIG) { return handle(me,e); }
#if APP_CFG_STOP_ENABLE != 0U
    bool ready=App_Store_IsIdle() && DRV_Storage_IsSleeping();
    if(e->sig==SYS_POWER_PREPARE_SIG) {
        if(ready) { (void)QTimeEvt_disarm(&me->tick); }
        App_Power_Vote(e,APP_POWER_STORE,ready,false,0U); return Q_HANDLED();
    }
    if(e->sig==SYS_POWER_RESUME_SIG) {
        App_Power_Timer(&me->tick,!ready,STORE_TICKS);
        App_Power_Resumed(APP_POWER_STORE); return Q_HANDLED();
    }
    if(e->sig!=Q_ENTRY_SIG && e->sig!=Q_EXIT_SIG && e->sig!=STORE_TICK_SIG && e->sig!=STORE_BUS_SIG) { App_Power_Activity(); }
#endif
    {
        QState state=handle(me,e);
        App_Power_Timer(&me->tick,!App_Store_IsIdle() || !DRV_Storage_IsSleeping(),STORE_TICKS);
        return state;
    }
}
/** @brief 初始转换只进入 Active。 */
static QState initial(Store * const me, void const * const par) { (void)me; (void)par; return Q_TRAN(&active); }
/** @brief 构造影子和日志作业；必须先于 BLE/4G 构造，不访问总线。 */
void Store_ctor(void) {
    Store *me = &STORE_instance;
    memset(me, 0, sizeof(*me));
    l_dma_scan=APP_CFG_STORE_DMA_SCAN_ENABLE!=0U;
    App_History_Init();
    QActive_ctor(&me->super, Q_STATE_CAST(&initial));
    QTimeEvt_ctorX(&me->tick, &me->super, STORE_TICK_SIG, 0U);
    SVC_Param_SetDefaults(&me->param); SVC_ConfigJournal_Init(&me->journal);
#if APP_CFG_STORE_ENABLE == 0
    me->phase = STORE_DISABLED; me->resolved = true;
#else
    me->phase = STORE_LOADING;
    if (SVC_ConfigJournal_LoadStart(&me->journal) != SVC_OK) {
        me->phase = STORE_READY; me->resolved = true; me->blocked = true; ++me->failed;
        LOG_E("store: invalid partition layout, media writes disabled");
    }
#endif
}
/** @brief 启动 AO；静态队列与 QV 单栈，不增加活动对象。 */
void Store_start(void) {
    QACTIVE_START(AO_Store, APP_STORE_PRIO, l_queue, Q_DIM(l_queue), (void *)0, 0U, (QEvt *)0);
}
/** @brief I2C 兼容完成通知，只投递事件；Flash DMA 完成不经过这个入口。 */
void Store_i2cSink(void) {
    static QEvt const evt = { (QSignal)STORE_BUS_SIG, 0U, 0U };
    (void)QACTIVE_POST_X(AO_Store, &evt, 0U, 0U);
}
/** @brief DMA ISR只投递单个静态唤醒事件；队满依靠10ms后备，不在中断重试。 */
void Store_spiSink(void) {
    static QEvt const evt={(QSignal)STORE_BUS_SIG,0U,0U};
    if(l_dma_scan) { (void)QACTIVE_POST_X(AO_Store,&evt,0U,0U); }
}
/** @brief 主上下文编辑通知，调用者不等待落盘。 */
void App_Store_PostEdit(void) {
    static QEvt const evt = { (QSignal)STORE_CMD_SIG, 0U, 0U };
    (void)QACTIVE_POST_X(AO_Store, &evt, 0U, 0U);
}
