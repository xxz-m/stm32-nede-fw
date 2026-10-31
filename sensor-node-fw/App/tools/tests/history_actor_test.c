/* 主机测试：真实Store AO+历史服务，静态事件池/队列模型；不模拟中断或QV调度。 */
#define main storageRegressionMain
#include "storage_test.c"
#undef main
#include "history.h"
#include "modem.h"
static QActive modem_actor;
QActive * const AO_Modem=&modem_actor;
static union { uint64_t align; uint8_t bytes[256]; } pool[16];
static bool used[16],reject_next;
static bool reject_head;
static bool drop_dma;
static QEvt const *events[16];
static unsigned event_read,event_count;
static HistoryHeadEvt latest;
/** @brief 模拟框架分配；有限静态池，不使用宿主动态内存。 */
void *testEventAllocate(size_t size,QSignal signal) {
    unsigned i; CHECK(size<=sizeof(pool[0].bytes));
    for(i=0;i<16U;++i) { if(!used[i]) { QEvt *e=(QEvt *)pool[i].bytes; used[i]=true; memset(e,0,size); e->sig=signal; e->poolId_=1U; return e; } }
    return NULL;
}
static void release(QEvt const *event) {
    unsigned i;
    if(!event->poolId_) { return; }
    for(i=0;i<16U;++i) { if((void *)event==(void *)pool[i].bytes) { CHECK(used[i]); used[i]=false; return; } }
    CHECK(false);
}
/** @brief POST_X失败由框架回收，模拟QP/C 6.9.1而非让调用者二次释放。 */
bool testEventPost(QActive *ao,QEvt const *e) {
#if APP_CFG_STOP_ENABLE != 0U
    if(ao==AO_System) {
        if(e->sig==SYS_POWER_VOTE_SIG) { lastVote=*(AppPowerVoteEvt const *)e; }
        release(e); return true;
    }
#endif
    if(reject_next) { reject_next=false; release(e); return false; }
    if(ao==AO_Modem) {
        CHECK(e->sig==SYS_HISTORY_HEAD_SIG);
        if(reject_head) { release(e); return false; }
        latest=*(HistoryHeadEvt const *)e; release(e); return true;
    }
    CHECK(ao==AO_Store);
    if(event_count==16U) { release(e); return false; }
    events[(event_read+event_count)%16U]=e; ++event_count; return true;
}
static void tick(void) {
    /* DMA在下一毫秒完成；先派发实际完成事件，没有事件才走10ms后备。 */
    if(dma_notify_pending && owned && flash_sink) {
        dma_notify_pending=false; ++now; if(!drop_dma) { flash_sink(); }
    }
    if(event_count) {
        QEvt const *e=events[event_read]; event_read=(event_read+1U)%16U; --event_count;
        (void)AO_Store->handler(AO_Store,e); release(e); return;
    }
#if APP_CFG_STOP_ENABLE != 0U
    /* 尊重真正的撤销：不能像旧模型一样向停表AO继续强塞TICK。 */
    if(STORE_instance.tick.ctr==0U) { now+=10U; return; }
#endif
    actorTick();
}
static void boot(void) {
    static unsigned boots; unsigned i; uint32_t begin=now,params_at=0U;
    memset(&latest,0,sizeof(latest)); reboot(); Store_ctor(); Store_start();
#if APP_CFG_STORE_DMA_SCAN_ENABLE != 0U
    BSP_spiSetSink(BSP_SPI_FLASH,Store_spiSink);
#endif
    for(i=0;i<10000U && !(latest.ready && App_Store_IsIdle() && event_count==0U);++i) {
        tick();
        if(App_Store_ConfigResolved() && !params_at) { params_at=now; }
        if(App_Store_ConfigResolved() && !latest.ready) {
            /* 参数装载结束不代表历史恢复/首个通知已交付，不能提前声明空闲。 */
            CHECK(!App_History_Idle());
        }
    }
    if(!latest.ready) { fprintf(stderr,"cold history stalled: resolved=%u timer=%u sleeping=%u\n",App_Store_ConfigResolved(),(unsigned)STORE_instance.tick.ctr,DRV_Storage_IsSleeping()); }
    CHECK(latest.ready && App_Store_IsIdle());
    if(boots++==0U) {
        printf("cold scan model: sectors=%u event_driven=%u params_ms=%u history_ms=%u total_ms=%u\n",
            (unsigned)APP_CFG_HISTORY_SECTORS,(unsigned)APP_CFG_STORE_DMA_SCAN_ENABLE,
            (unsigned)(params_at-begin),(unsigned)(now-params_at),(unsigned)(now-begin));
#if APP_CFG_STORE_DMA_SCAN_ENABLE != 0U
        CHECK(now-params_at<APP_CFG_HISTORY_SECTORS*5U+1500U);
#endif
    }
}
int main(void) {
    SvcHistoryRecord r={0}; void *reserved[16]; unsigned i;
    memset(media,255,sizeof(media)); boot(); CHECK(!latest.available);
    r.sequence=42U; r.timestamp_ms=1791865200123ULL; r.mode=3U; r.report_mask=12U;
    r.flags=HISTORY_VALID_SENSOR|HISTORY_VALID_TIME; r.angle_cdeg[0]=-3; strcpy(r.device_id,"NODE0001");
    for(i=0;i<16U;++i) { reserved[i]=testEventAllocate(sizeof(HistoryAppendEvt),SYS_HISTORY_APPEND_SIG); CHECK(reserved[i]); }
    CHECK(!App_History_Append(&r)); for(i=0;i<16U;++i) { release(reserved[i]); }
    reject_next=true; CHECK(!App_History_Append(&r)); for(i=0;i<16U;++i) { CHECK(!used[i]); }
    CHECK(App_History_Append(&r)); CHECK(App_Store_SetName("transintvl","2")==SVC_OK);
    for(i=0;i<10000U && !(latest.saved_token==42U && App_Store_IsIdle() && event_count==0U);++i) { tick(); }
    CHECK(latest.available && latest.saved_token==42U && latest.record.sequence==1U && latest.record.timestamp_ms==r.timestamp_ms);
    CHECK(latest.record.report_mask==12U && App_Store_IsIdle());
    boot(); CHECK(latest.available && latest.record.sequence==1U && strcmp(App_Store_Value(SVC_PARAM_TRANSINTVL),"2")==0);
    CHECK(App_History_Acknowledge(1U));
    for(i=0;i<10000U && !(latest.acknowledged==1U && !latest.available && App_Store_IsIdle());++i) { tick(); }
    CHECK(latest.acknowledged==1U && !latest.available); boot(); CHECK(!latest.available && latest.acknowledged==1U);
    for(i=0;i<16U;++i) { CHECK(!used[i]); }
    puts("PASS actual Store/history event routing, pool/post backpressure, parameter serialization, durable notification and ACK restart");
    /* 无外部RequestHead时也必须完成冷恢复；通知暂时投递失败不能被睡眠吞掉。 */
    memset(&latest,0,sizeof(latest)); reboot(); Store_ctor(); Store_start(); reject_head=true;
#if APP_CFG_STORE_DMA_SCAN_ENABLE != 0U
    BSP_spiSetSink(BSP_SPI_FLASH,Store_spiSink);
#endif
    for(i=0;i<10000U;++i) { tick(); }
    CHECK(!latest.ready && !App_History_Idle() && !App_Store_IsIdle());
#if APP_CFG_STOP_ENABLE != 0U
    CHECK(STORE_instance.tick.ctr>0U);
#endif
    reject_head=false;
    for(i=0;i<10000U && !latest.ready;++i) { tick(); }
    CHECK(latest.ready);
    for(i=0;i<10000U && !(App_Store_IsIdle() && DRV_Storage_IsSleeping());++i) { tick(); }
    CHECK(App_Store_IsIdle() && DRV_Storage_IsSleeping());
#if APP_CFG_STOP_ENABLE != 0U
    CHECK(STORE_instance.tick.ctr==0U);
#endif
    puts("PASS cold history starts without radio/head request; rejected head notification keeps timer active then delivers and sleeps");
    memset(&latest,0,sizeof(latest)); reboot(); id_type=0x70U; Store_ctor(); Store_start();
    for(i=0;i<10000U && !App_Store_ConfigResolved();++i) { tick(); }
    CHECK(App_Store_ConfigResolved() && !STORE_instance.present && STORE_instance.blocked && App_Store_IsIdle());
    id_type=0x40U;
    puts("PASS absent flash resolves defaults without waiting for a history load that cannot start");
    drop_dma=true; boot(); CHECK(latest.ready && App_Store_IsIdle()); drop_dma=false;
    puts("PASS lost completion notifications recover through periodic polling without losing history");
    memset(&latest,0,sizeof(latest)); reboot(); Store_ctor(); Store_start(); sensor_owned=true;
#if APP_CFG_STORE_DMA_SCAN_ENABLE != 0U
    BSP_spiSetSink(BSP_SPI_FLASH,Store_spiSink);
#endif
    for(i=0U;i<20U;++i) { tick(); }
    CHECK(sensor_owned && !owned && !App_Store_ConfigResolved()); sensor_owned=false;
    for(i=0U;i<10000U && !latest.ready;++i) { tick(); }
    CHECK(latest.ready);
    memset(&latest,0,sizeof(latest)); reboot(); Store_ctor(); Store_start(); never_ready=true;
#if APP_CFG_STORE_DMA_SCAN_ENABLE != 0U
    BSP_spiSetSink(BSP_SPI_FLASH,Store_spiSink);
#endif
    {
        uint32_t since=now,polled=polls;
        while(now-since<300U) { tick(); }
        CHECK(!App_Store_ConfigResolved() && polls-polled<=(now-since)/10U+2U);
    }
    never_ready=false; for(i=0U;i<10000U && !latest.ready;++i) { tick(); } CHECK(latest.ready);
    puts("PASS shared sensor ownership retained; chip BUSY still yields to periodic ticks rather than an IRQ polling flood");
    puts("history actor tests: 5 groups passed"); return 0;
}
