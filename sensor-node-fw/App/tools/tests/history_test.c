/* 主机测试：复用实际NOR命令模型，验证历史记录/确认/回收各掉电边界；不用于固件。 */
#define main storageRegressionMain
#include "storage_test.c"
#undef main
#include "svc_history.h"
static SvcHistory history;
static SvcHistoryRecord measurement;
/** @brief 模拟RTC已校准后的有效快照，固定值不随补传/重启改变。 */
static void initializeSample(void) {
    memset(&measurement,0,sizeof(measurement));
    measurement.timestamp_ms=1791865200123ULL; measurement.sequence=1U;
    measurement.angle_cdeg[0]=-3; measurement.angle_cdeg[1]=-575; measurement.angle_cdeg[2]=8355;
    measurement.acc_mg[0]=50; measurement.acc_mg[1]=-100; measurement.acc_mg[2]=991;
    measurement.temperature_cC=2440; measurement.battery_mV=3993; measurement.signal=24;
    measurement.flags=HISTORY_VALID_SENSOR|HISTORY_VALID_TIME|HISTORY_VALID_BATTERY|HISTORY_VALID_LOCATION;
    measurement.mode=3; measurement.report_mask=15; measurement.longitude_e6=119948620; measurement.latitude_e6=31943966;
    strcpy(measurement.device_id,"NODE0001");
}
static void advance(void) {
    unsigned budget=200000U;
    while(history.busy && !cut && budget--) { now+=10U; SVC_History_Process(&history); }
    CHECK(cut || !history.busy);
}
static void recover(void) {
    reboot(); (void)loadValue();
    SVC_History_Init(&history); CHECK(SVC_History_Load(&history)==SVC_OK); advance();
    CHECK(history.result==SVC_OK && history.ready && !history.fault);
}
static void blankHistory(void) {
    memset(media,255,sizeof(media)); initializeSample(); recover(); CHECK(!history.head_valid);
}
static void append(void) {
    CHECK(SVC_History_Append(&history,&measurement)==SVC_OK); advance(); CHECK(history.result==SVC_OK);
}
static void acknowledge(void) {
    CHECK(history.head_valid && SVC_History_Ack(&history,history.head.sequence)==SVC_OK);
    advance(); CHECK(history.result==SVC_OK);
}
static void codec(void) {
    uint8_t page[128]; SvcHistoryRecord out; unsigned i;
    initializeSample(); CHECK(SVC_HistoryRecord_Encode(&measurement,page));
    CHECK(!SVC_HistoryRecord_Decode(page,&out)); memset(page+124U,0,4U);
    CHECK(SVC_HistoryRecord_Decode(page,&out) && out.timestamp_ms==measurement.timestamp_ms && out.angle_cdeg[0]==-3);
    CHECK(out.acc_mg[1]==-100 && out.longitude_e6==119948620 && out.battery_mV==3993);
    for(i=0;i<124U;++i) { page[i]^=1U; CHECK(!SVC_HistoryRecord_Decode(page,&out)); page[i]^=1U; }
    measurement.timestamp_ms=0; CHECK(!SVC_HistoryRecord_Encode(&measurement,page));
    puts("PASS fixed little-endian record, negative values, timestamp and all 124 protected bytes");
}
static void fifo(void) {
    blankHistory(); append(); append(); CHECK(history.head.sequence==1U && history.next_sequence==3U);
    CHECK(SVC_History_Ack(&history,2U)==SVC_ERR_PARAM && SVC_History_Ack(&history,0U)!=SVC_OK);
    acknowledge(); CHECK(history.head_valid && history.head.sequence==2U);
    CHECK(SVC_History_Ack(&history,1U)==SVC_OK && !history.busy);
    recover(); CHECK(history.head.sequence==2U && history.acknowledged==1U);
    CHECK(history.head.timestamp_ms==measurement.timestamp_ms && history.head.report_mask==15U);
    acknowledge(); CHECK(!history.head_valid); recover(); CHECK(!history.head_valid && history.next_sequence==3U);
    puts("PASS persistent FIFO, strict/duplicate ACK, original time/mask and restart without sequence reuse");
}
static void appendCuts(void) {
    unsigned i;
    blankHistory(); append(); memcpy(baseline,media,sizeof(media));
    for(i=0;i<=132U;++i) {
        memcpy(media,baseline,sizeof(media)); recover(); cut_after=(int)i;
        CHECK(SVC_History_Append(&history,&measurement)==SVC_OK); advance(); recover();
        CHECK(history.head_valid && history.head.sequence==1U); acknowledge();
        CHECK(history.head_valid==(i>=132U));
        if(history.head_valid) { CHECK(history.head.sequence==2U && history.head.timestamp_ms==measurement.timestamp_ms); }
    }
    puts("PASS 133 record body/commit power-cut points; incomplete records skipped and prior sample retained");
}
static void ackCuts(void) {
    unsigned i;
    blankHistory(); append(); append(); acknowledge(); memcpy(baseline,media,sizeof(media));
    for(i=0;i<=68U;++i) {
        memcpy(media,baseline,sizeof(media)); recover(); cut_after=(int)i;
        CHECK(SVC_History_Ack(&history,2U)==SVC_OK); advance(); recover();
        CHECK(history.acknowledged==(i>=68U?2U:1U)); CHECK(history.head_valid==(i<68U));
        if(history.head_valid) { CHECK(history.head.sequence==2U); }
    }
    puts("PASS 69 ACK checkpoint power-cut points; unconfirmed data never cleared");
}
static void ringAndErase(void) {
    unsigned i; unsigned const cuts[]={0,1,67,68,69,100,4096,4163,4164,4165,4295,4296,4427,4428};
    blankHistory();
    for(i=0;i<62U;++i) { append(); acknowledge(); }
    memcpy(baseline,media,sizeof(media));
    for(i=0;i<sizeof(cuts)/sizeof(cuts[0]);++i) {
        memcpy(media,baseline,sizeof(media)); recover(); cut_after=(int)cuts[i];
        CHECK(SVC_History_Append(&history,&measurement)==SVC_OK); advance(); recover();
        CHECK(history.acknowledged==62U && history.next_sequence>=63U);
        CHECK(history.head_valid==(cuts[i]>=4428U));
        if(history.head_valid) { CHECK(history.head.sequence==63U); acknowledge(); }
        append(); CHECK(history.head_valid && history.head.sequence>=63U);
    }
    blankHistory(); for(i=0;i<62U;++i) { append(); }
    CHECK(SVC_History_Append(&history,&measurement)==SVC_OK); advance(); CHECK(history.result==SVC_ERR_NOMEM);
    recover(); CHECK(history.head.sequence==1U && history.next_sequence==63U);
    acknowledge(); CHECK(history.head.sequence==2U);
    puts("PASS durable erase intent and ring recovery at 14 cuts; full queue preserves all unconfirmed records");
}
static void checkpointRotation(void) {
    unsigned i; unsigned const cuts[]={0,1,4095,4096,4097,4159,4160,4163,4164};
    blankHistory();
    for(i=0;i<64U;++i) { append(); acknowledge(); }
    /* 回收意图也占检查点；直接填到下一检查点扇区边界，以真实状态为准。 */
    append();
    while(history.ack_slot%64U!=0U) { acknowledge(); append(); }
    CHECK(history.head_valid && history.ack_slot%64U==0U); memcpy(baseline,media,sizeof(media));
    for(i=0;i<sizeof(cuts)/sizeof(cuts[0]);++i) {
        uint64_t before,target;
        memcpy(media,baseline,sizeof(media)); recover(); before=history.acknowledged; target=history.head.sequence;
        cut_after=(int)cuts[i]; CHECK(SVC_History_Ack(&history,target)==SVC_OK); advance(); recover();
        CHECK(history.acknowledged==before || history.acknowledged==target);
        if(history.acknowledged==before) { CHECK(history.head_valid && history.head.sequence==target); }
    }
    puts("PASS ACK sector rotation: previous checkpoint survives 9 erase/body/commit cuts");
}
static void ioAndCorruption(void) {
    unsigned budget;
    blankHistory(); append();
    CHECK(SVC_History_Append(&history,&measurement)==SVC_OK);
    for(budget=0U;budget<2000U && !(history.phase==HIST_RECORD_FINAL && history.waiting);++budget) { now+=10U; SVC_History_Process(&history); }
    CHECK(history.phase==HIST_RECORD_FINAL && history.waiting);
    runDriver(); io_error=true; advance(); CHECK(history.result==SVC_ERR_STATE && history.head.sequence==1U);
    io_error=false; append(); CHECK(history.next_sequence==3U); acknowledge(); CHECK(history.head.sequence==2U);
    media[APP_CFG_STORAGE_DATA_BASE+2U*128U+24U]^=1U;
    reboot(); (void)loadValue(); SVC_History_Init(&history); CHECK(SVC_History_Load(&history)==SVC_OK); advance();
    CHECK(history.fault && history.result==SVC_ERR_CRC && SVC_History_Append(&history,&measurement)==SVC_ERR_STATE);
    puts("PASS transient IO retry after record commit; corrupted committed data fails closed without erase");
}
int main(void) {
    codec(); fifo(); appendCuts(); ackCuts(); ringAndErase(); checkpointRotation(); ioAndCorruption();
    printf("history tests: 7 groups passed; 225 power-cut scenarios; program=%lu erase=%lu\n",(unsigned long)programs,(unsigned long)erases);
    return 0;
}
