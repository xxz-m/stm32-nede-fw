/* 主机事件链：真实AO_Modem/组件/寄存器/按键与BLE窗口；替换UART、采样和Store边界。
 * 同时运行workflow既有真实器件作业/BLE/协议回归，不证明真实板端电气或云连接。 */
#define main workflowRegressionMain
#include "workflow_test.c"
#undef main
#include "../../app/modem.c"
#ifdef TEST_FAULT_RECORDS
#include "bsp_fault_internal.h"
void BSP_print(char const *s) { (void)s; }
#endif
static uint32_t fault_cooldown;
#ifdef TEST_RESET_SLEEP_REAL
static bool reset_resume,reset_button,reset_enabled;
static uint32_t reset_deadline,exported_deadline;
bool BSP_resetSleepResume(uint32_t *deadline,bool *enabled) {
    if(!reset_resume) { return false; }
    *deadline=reset_deadline;*enabled=reset_enabled;return true;
}
bool BSP_resetSleepButton(void) { return reset_button; }
void BSP_resetSleepSchedule(uint32_t deadline,bool enabled) { (void)enabled;exported_deadline=deadline; }
#endif
uint32_t Test_faultCooldownMs(uint32_t period) { return fault_cooldown?(period>fault_cooldown?period:fault_cooldown):0U; }
static QActive testBleActor;
QActive * const AO_Ble=&testBleActor;
#if APP_CFG_STOP_ENABLE != 0U
static QActive testSystemActor;
QActive * const AO_System=&testSystemActor;
static AppPowerVoteEvt lastVote;
void BSP_powerCancel(void) {}
#endif
static QEvt const *powerEvents[64];
static unsigned powerRead,powerCount,powerOns,powerOffs,powerSamples,powerAdverts,powerLogs;
static bool powerOn,buttonDown,storeIdle=true,transactionIdle=true,uartIdle=true;
static union { uint64_t align; uint8_t bytes[128]; } powerPool;
static bool poolUsed,sampleQueued;
static ModemMeasurementEvt queuedSample;
static BleRuntime buttonBle;
void *testEventAllocate(size_t size,QSignal signal) {
    QEvt *e=(QEvt *)powerPool.bytes;
    CHECK(!poolUsed && size<=sizeof(powerPool.bytes)); poolUsed=true;
    memset(e,0,size); e->sig=signal; e->poolId_=1U; return e;
}
bool testEventPost(QActive *ao,QEvt const *e) {
#if APP_CFG_STOP_ENABLE != 0U
    if(ao==AO_System) {
        if(e->sig==SYS_POWER_VOTE_SIG) { lastVote=*(AppPowerVoteEvt const *)e; poolUsed=false; }
        return true;
    }
#endif
    if(ao==AO_Ble) { CHECK(e->sig==SYS_BLE_SIGNAL_SIG); poolUsed=false; return true; }
    CHECK(ao==AO_Modem && !e->poolId_ && powerCount<64U);
    powerEvents[(powerRead+powerCount)%64U]=e; ++powerCount; return true;
}
void SVC_Log_Write(char const *s) { if(strcmp(s,"cloud> sent ")==0) { ++powerLogs; } }
void BSP_rtcProcess(void) { }
void BSP_buttonInit(void) { }
bool BSP_buttonIsPressed(void) { return buttonDown; }
void Ble_RequestAdvertising(void) {
    static BleComponent component;
    ++powerAdverts; App_BleRuntime_OpenWindow(&buttonBle,&component,clock_ms);
}
bool App_Store_ConfigResolved(void) { return true; }
bool App_Store_IsIdle(void) { return storeIdle; }
bool App_Store_TransactionIdle(void) { return transactionIdle; }
void App_Store_Info(AppStoreInfo *i) { memset(i,0,sizeof(*i)); i->present=i->resolved=true; }
void App_History_RequestHead(void) { }
bool App_Command_Dispatch(AppCommandRequest const *request,AppCommandResult *result) {
    (void)request; result->status=APP_COMMAND_RESULT_DONE; strcpy(result->raw,"OK\r\n"); return true;
}
void BSP_modemUartInit(ModemPort *p,bsp_uart_id_t id) {
    CHECK(id==BSP_UART_3); *p=mp; powerOn=true; ++powerOns; input_size=0U;
}
bool BSP_modemUartIdle(void) { return uartIdle && input_size==0U; }
bool BSP_modemTryPowerOff(bool force) {
    if(!force && !BSP_modemUartIdle()) { return false; }
    powerOn=false; ++powerOffs; input_size=0U; return true;
}
void BSP_modemPowerSet(bool on) { if(on) { powerOn=true; } else { (void)BSP_modemTryPowerOff(true); } }
uint32_t BSP_modemUartBaud(void) { return APP_CFG_MODEM_UART_BAUD; }
uint32_t BSP_modemUartRxCount(void) { return 0U; }
uint32_t BSP_modemOverflowCount(void) { return 0U; }
uint32_t BSP_modemErrorCount(void) { return 0U; }
void BSP_modemUartDiag(BspModemDiag *d) { memset(d,0,sizeof(*d)); }
void BSP_modemPowerDiag(BspModemPowerDiag *d) {
    memset(d,0,sizeof(*d)); d->clock_enabled=true; d->crh=0x22U;
    d->odr=d->idr=powerOn?(1U<<9U):(1U<<8U);
}
void BSP_modemTxDiag(BspModemTxDiag *d) { memset(d,0,sizeof(*d)); }
bool Sensor_RequestSample(uint8_t targets) {
    if(!(targets&SENSOR_TARGET_CLOUD)) { return true; }
    CHECK(!sampleQueued); ++powerSamples; sampleQueued=true;
    memset(&queuedSample,0,sizeof(queuedSample)); queuedSample.super.sig=MODEM_MEASUREMENT_SIG;
    queuedSample.cloud_requested=queuedSample.valid=queuedSample.time_valid=true;
    queuedSample.timestamp_ms=rtc_base+clock_ms; queuedSample.report_mask=15U; queuedSample.mode=3U;
    queuedSample.angle_x_cdeg=-23; return true;
}
/** @brief 交付待处理的AO事件及采样结果，不递归调用运行到完成的处理函数。 */
static void powerFlush(void) {
    while(powerCount || sampleQueued) {
        if(powerCount) { QEvt const *e=powerEvents[powerRead]; powerRead=(powerRead+1U)%64U; --powerCount; (void)active(&l_modem,e); }
        else { sampleQueued=false; (void)active(&l_modem,&queuedSample.super); }
    }
}
static void powerTick(void) {
    QEvt e={MODEM_PROCESS_SIG,0U,0U}; clock_ms+=APP_CFG_MODEM_PROCESS_PERIOD_MS;
    (void)active(&l_modem,&e); powerFlush();
}
static void powerAdvance(uint32_t ms) { uint32_t stop=clock_ms+ms; while((int32_t)(clock_ms-stop)<0) { powerTick(); } }
static void powerHead(uint64_t sequence,uint64_t saved,uint64_t ack,bool backlog) {
    HistoryHeadEvt e={0}; e.super.sig=SYS_HISTORY_HEAD_SIG; e.ready=true; e.available=sequence!=0U;
    e.acknowledged=ack; e.saved_token=saved; e.backlog=backlog;
    e.record.sequence=sequence; e.record.timestamp_ms=APP_CFG_TIME_MIN_MS+1000U;
    e.record.flags=HISTORY_VALID_TIME|HISTORY_VALID_SENSOR; e.record.mode=3U; e.record.report_mask=15U;
    strcpy(e.record.device_id,"NODE0001"); (void)active(&l_modem,&e.super);
}
static void powerReset(bool valid) {
#ifdef TEST_FAULT_RECORDS
    BSP_faultStoreBoot(true,false,0U);
#endif
#ifdef TEST_RESET_SLEEP_REAL
    reset_resume=reset_button=false;reset_enabled=true;exported_deadline=0U;
#endif
    memset(&l_modem,0,sizeof(l_modem)); clock_ms=0U; powerRead=powerCount=0U;
    powerOns=powerOffs=powerSamples=powerAdverts=powerLogs=0U;
    input_size=writes=submitted_count=completion_requests=0U; port_status=0U;
    rtc_valid=valid; rtc_accept=storeIdle=transactionIdle=uartIdle=true; history_accept=completion_accept=true;
    sampleQueued=buttonDown=false; strcpy(stored_period,"20");
    Modem_ctor(); Modem_start(); App_BleRuntime_Init(&buttonBle);
    CHECK(!powerOn); powerOns=powerOffs=0U;
}
static void powerBootRtc(bool valid) {
    powerReset(valid); powerHead(0U,0U,0U,false); powerTick(); powerFlush();
    CHECK(powerOn==!valid && powerOns==(valid?0U:1U) && powerSamples==(valid?1U:0U));
    powerTick(); CHECK(submitted_count==(valid?1U:0U));
    if(valid) { CHECK(!powerOn && l_modem.history.save_pending && l_modem.roundPending); }
}
static void powerBoot(void) { powerBootRtc(true); }
/** @brief Store落盘事件必须先于无线供电，已有队首不被本轮新采样替换。 */
static void powerCommitSample(void) {
    uint64_t sequence=l_modem.history.available?l_modem.history.head.sequence:1U;
    powerTick(); CHECK(l_modem.history.save_pending && l_modem.history.append_sent);
    powerHead(sequence,l_modem.history.pending.sequence,l_modem.history.acknowledged,l_modem.history.backlog);
    powerTick();
}
/** @brief 仅替换无线连接完成通知；真实发布/命令仍经实际AT引擎推进。 */
static void powerReady(void) {
    if(l_modem.roundPending) { powerTick(); }
    CHECK(powerOn);
    Modem_Component_Stop(&l_modem.component); l_modem.component.report_result_available=false;
    l_modem.component.state=MODEM_COMPONENT_READY; l_modem.started=true; l_modem.attempts=1U;
    l_modem.clock.automatic=false; l_modem.clock.status=MODEM_CLOCK_SUCCESS;
}
static void powerRx(char const *line) {
    QEvt e={MODEM_RX_SIG,0U,0U}; feed(line);
    do { (void)active(&l_modem,&e); powerFlush(); } while(input_size);
}
static void powerCommand(char const *body,bool write) {
    char raw[120],line[256]; unsigned crc=0xFFFFU,bit; char const *s=body;
    while(*s) { crc^=(unsigned char)*s++; for(bit=0;bit<8U;++bit) { crc=(crc>>1U)^((crc&1U)?0xA001U:0U); } }
    snprintf(raw,sizeof(raw),"%s,%02X%02X",body,crc&255U,crc>>8U);
    snprintf(line,sizeof(line),"+RECV,1,\"%s\",{\"id\":\"power\",\"command\":\"AT+%s\",\"data\":\"%s\"}\r\n",
        l_modem.component.topic[MODEM_TOPIC_COMMAND].name,write?"WRITE":"READ",raw);
    powerRx(line);
}
static void powerReplyDone(void) {
    unsigned i; for(i=0;i<10U && l_modem.component.runtime_op!=MODEM_RUNTIME_REPLY;++i) { powerTick(); }
    CHECK(l_modem.component.runtime_op==MODEM_RUNTIME_REPLY); powerRx("+SENDR:0\r\nOK\r\n");
    CHECK(!l_modem.component.reply_pending);
}
static void testPowerPolicy(void) {
    ModemPower p; uint32_t tick=0xFFFFFF00U;
    CHECK(APP_CFG_MODEM_ONLINE_MS==10000U);
    App_ModemPower_Init(&p,0U); CHECK(App_ModemPower_Wake(&p));
    App_ModemPower_Published(&p); CHECK(p.normal_until==10000U);
    App_ModemPower_Tick(&p,9999U); CHECK(p.state==MODEM_POWER_ONLINE);
    App_ModemPower_Tick(&p,10000U); CHECK(p.state==MODEM_POWER_DRAIN);
    App_ModemPower_Init(&p,tick); CHECK(App_ModemPower_Wake(&p));
    tick+=500U; App_ModemPower_Tick(&p,tick); CHECK(p.now==500U);
    App_ModemPower_Published(&p); CHECK(App_ModemPower_Hold(&p,65535U));
    tick+=2000000000U; App_ModemPower_Tick(&p,tick);
    tick+=1900000000U; App_ModemPower_Tick(&p,tick); CHECK(p.now==3900000500ULL && p.state==MODEM_POWER_ONLINE);
    tick+=32100000U; App_ModemPower_Tick(&p,tick); CHECK(p.state==MODEM_POWER_DRAIN);
    App_ModemPower_Off(&p); CHECK(App_ModemPower_Remaining(&p)==0U);
    CHECK(App_ModemPower_Wake(&p)); tick+=APP_CFG_MODEM_ROUND_BUDGET_MS; App_ModemPower_Tick(&p,tick);
    CHECK(p.state==MODEM_POWER_DRAIN); CHECK(!App_ModemPower_Wake(&p));
    puts("PASS power policy: u32 wrap/u64 65535 minutes, bounded no-first-publish, merged drain wake");
}
static void testPowerOffline(void) {
    unsigned n; powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U);
    CHECK(!powerOn && powerOffs==1U && l_modem.history.available && !l_modem.history.save_pending);
    n=powerOns; powerAdvance(60000U); CHECK(powerOns==n && powerSamples==1U);
    powerAdvance(1200000U-clock_ms+20U); CHECK(!powerOn && powerOns==n && powerSamples==2U);
    powerCommitSample(); CHECK(powerOn && powerOns==n+1U);
    CHECK(submitted_count==2U && submitted_record.timestamp_ms>APP_CFG_TIME_MIN_MS);
    puts("PASS actual AO: no-network budget cuts once, stored UTC sample retained, next fixed period restores and samples");
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false); powerAdvance(600U);
    for(n=1U;n<=APP_CFG_MODEM_CONNECT_ATTEMPTS;++n) {
        l_modem.component.state=MODEM_COMPONENT_FAILED; powerAdvance(n<APP_CFG_MODEM_CONNECT_ATTEMPTS?10020U:60U);
    }
    CHECK(!powerOn && powerOffs==1U && powerOns==1U);
    puts("PASS actual AO: attempts exhausted without intermediate power cycles");
}
static void testPowerOnline(void) {
    uint64_t normal; unsigned samples;
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false); powerReady();
    powerTick(); CHECK(l_modem.component.runtime_op==MODEM_RUNTIME_REPORT);
    powerRx("OK\r\n"); CHECK(!l_modem.power.published);
    powerRx("+SENDR:0\r\nOK\r\n"); CHECK(l_modem.power.published && powerLogs==1U);
    normal=l_modem.power.normal_until; powerTick(); CHECK(completion_requests==1U);
    powerHead(0U,0U,1U,false); samples=powerSamples;
    powerCommand("0D,000A",true); CHECK(App_ModemPower_Remaining(&l_modem.power)==10U); powerReplyDone();
    powerAdvance(1000U); powerCommand("0D,0005",true); CHECK(App_ModemPower_Remaining(&l_modem.power)==5U);
    CHECK(l_modem.power.normal_until==normal); powerReplyDone();
    powerCommand("0D",false); CHECK(strstr(l_modem.component.reply_payload,"0D,0005")); powerReplyDone();
    /* 正常期限已过时取消临时在线，仍必须把取消命令的回复发完。 */
    clock_ms=(uint32_t)normal+1U; powerCommand("0D,0000",true);
    CHECK(l_modem.power.state==MODEM_POWER_DRAIN && powerOn); powerTick(); CHECK(powerOn);
    powerReplyDone(); powerCommand("0C,0001",true); CHECK(l_modem.clock.status==MODEM_CLOCK_PENDING);
    powerReplyDone(); powerTick(); CHECK(powerOn && l_modem.component.runtime_op==MODEM_RUNTIME_TIME);
    powerRx("+UTC: \"1791865200\"\r\nOK\r\n");
    CHECK(l_modem.clock.status==MODEM_CLOCK_PENDING && powerOn);
    uartIdle=false; powerTick(); CHECK(l_modem.clock.status==MODEM_CLOCK_SUCCESS && powerOn); uartIdle=true;
    storeIdle=false; powerTick(); CHECK(powerOn); storeIdle=true; powerTick();
    CHECK(!powerOn && powerSamples==samples && !l_modem.history.available);
    puts("PASS actual AO+ML307C+JSON/0D: empty FIFO window, overwrite/read/cancel, replies/UART/Store before off");
}
/** @brief 真实AO连续补传超过首轮120秒；迟到确认、0D取消及10秒边界不截断队列。 */
static void testBacklogReplay(void) {
    uint32_t due, origin; unsigned i;
    CHECK(APP_CFG_HISTORY_REPLAY_MS==10000U);
    powerBoot(); powerHead(101U,l_modem.history.pending.sequence,100U,true); powerReady();
    origin=clock_ms; powerTick(); completion_accept=false;
    powerRx("+SENDR:0\r\nOK\r\n"); powerAdvance(APP_CFG_HISTORY_REPLAY_MS+20U);
    CHECK(powerOn && l_modem.power.state==MODEM_POWER_ONLINE && powerLogs==1U);
    CHECK(l_modem.history.complete_sequence==101U && !l_modem.history.completion_posted);
    powerCommand("0D,0000",true); CHECK(l_modem.power.state==MODEM_POWER_ONLINE); powerReplyDone();
    completion_accept=true; powerTick(); CHECK(completed_record==101U);
    powerHead(102U,0U,101U,true); powerTick();
    for(i=102U;i<=115U;++i) {
        char id[40]; snprintf(id,sizeof(id),"\"recordId\":\"%u\"",i);
        CHECK(powerOn && l_modem.component.runtime_op==MODEM_RUNTIME_REPORT);
        CHECK(l_modem.history.inflight_sequence==i && strstr(l_modem.component.report_payload,id));
        powerRx("+SENDR:0\r\nOK\r\n"); powerTick(); CHECK(completed_record==i);
        if(i==115U) { break; }
        powerHead(i+1U,0U,i,true); due=l_modem.history.next_send;
        /* 本用例只测发布/电源链，周期小区诊断由既有workflow覆盖。 */
        l_modem.sessionTicks=l_modem.cellTicks=0U;
        powerAdvance(due-clock_ms-APP_CFG_MODEM_PROCESS_PERIOD_MS);
        CHECK(powerOn && l_modem.component.runtime_op==MODEM_RUNTIME_NONE && powerLogs==i-100U);
        powerTick();
    }
    CHECK(clock_ms-origin>APP_CFG_MODEM_ROUND_BUDGET_MS && powerOns==1U && powerLogs==15U && powerSamples==1U);
    /* 最后一条已发布而确认未到，超过通信窗口仍须等持久进度。 */
    powerAdvance(APP_CFG_MODEM_ONLINE_MS+20U); CHECK(powerOn && l_modem.history.complete_sequence==115U);
    powerHead(0U,0U,115U,false); powerTick();
    CHECK(!powerOn && powerOffs==1U && !l_modem.history.complete_sequence && !l_modem.history.available);
    puts("PASS replay AO: 15 FIFO records/10s, late durable ACK, cancel hold, progress beyond 120s, one final off without resampling");
}
/** @brief 补传没有持久/发送进展时有界退出，命令与链路抖动不能重置发布进展期限。 */
static void testReplayStall(void) {
    ModemPower p; uint64_t deadline;
    App_ModemPower_Init(&p,0U); CHECK(App_ModemPower_Wake(&p));
    App_ModemPower_Work(&p,true); App_ModemPower_Published(&p);
    App_ModemPower_Tick(&p,50000U); CHECK(p.state==MODEM_POWER_ONLINE);
    App_ModemPower_Published(&p); deadline=p.progress_until;
    App_ModemPower_Tick(&p,120000U); CHECK(p.state==MODEM_POWER_ONLINE);
    CHECK(App_ModemPower_Hold(&p,1U)); CHECK(App_ModemPower_Hold(&p,0U));
    App_ModemPower_Link(&p,false); App_ModemPower_Link(&p,true);
    App_ModemPower_Work(&p,true); CHECK(p.progress_until==deadline);
    App_ModemPower_Tick(&p,(uint32_t)deadline-1U); CHECK(p.state==MODEM_POWER_ONLINE);
    App_ModemPower_Tick(&p,(uint32_t)deadline); CHECK(p.state==MODEM_POWER_DRAIN);
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,true); powerReady(); powerTick();
    completion_accept=false; powerRx("+SENDR:0\r\nOK\r\n");
    powerAdvance(APP_CFG_HISTORY_PROGRESS_TIMEOUT_MS+APP_CFG_MODEM_DRAIN_MS+100U);
    CHECK(!powerOn && powerOffs==1U && powerOns==1U && powerLogs==1U);
    CHECK(l_modem.history.available && l_modem.history.complete_sequence==1U);
    puts("PASS replay stall: publication-only deadline survives hold/link/head activity; stalled ACK retained after bounded off");
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,true); powerReady(); powerTick();
    powerRx("+SENDR:0\r\nOK\r\n"); powerTick(); powerHead(2U,0U,1U,true);
    powerAdvance(l_modem.history.next_send-clock_ms);
    CHECK(l_modem.history.inflight_sequence==2U && l_modem.component.runtime_op==MODEM_RUNTIME_REPORT);
    powerRx("+SENDR:1\r\nOK\r\n");
    powerAdvance(APP_CFG_HISTORY_PROGRESS_TIMEOUT_MS+APP_CFG_MODEM_DRAIN_MS+100U);
    CHECK(!powerOn && powerOffs==1U && powerOns==1U && powerLogs==1U);
    CHECK(l_modem.history.available && l_modem.history.head.sequence==2U && !l_modem.history.complete_sequence);
    puts("PASS replay failure: negative SENDR and timeout cannot advance FIFO or keep radio on indefinitely");
}
static void testPowerButtonAndDrain(void) {
    unsigned samples; powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U); CHECK(!powerOn);
    buttonDown=true; powerAdvance(APP_CFG_BUTTON_DEBOUNCE_MS+60U);
    CHECK(!powerOn && powerAdverts==1U && buttonBle.window_open && powerSamples==2U);
    powerCommitSample(); CHECK(powerOn);
    samples=powerSamples; powerAdvance(200U); CHECK(powerAdverts==1U && powerSamples==samples);
    /* 半条下行/坏链路不能无限阻止关电；当前Flash事务仍须结束。 */
    powerHead(1U,l_modem.history.pending.sequence,0U,false); powerReady();
    l_modem.component.line_len=3U; storeIdle=false; transactionIdle=false;
    App_ModemPower_Drain(&l_modem.power); powerAdvance(APP_CFG_MODEM_DRAIN_MS+20U); CHECK(powerOn);
    transactionIdle=true; powerTick(); CHECK(!powerOn && powerOffs==2U);
    CHECK(buttonBle.window_open); /* 4G这轮只活跃约30秒，BLE独立120秒。 */
    puts("PASS actual debounced button: fresh sample+120s BLE window; bounded partial receive drain and current Flash transaction guard");
}
static void testRecoveryAndInvalidRtc(void) {
    ModemPower p; uint64_t until;
    App_ModemPower_Init(&p,0U); CHECK(App_ModemPower_Wake(&p));
    App_ModemPower_Published(&p); CHECK(App_ModemPower_Hold(&p,10U)); until=p.hold_until;
    App_ModemPower_Tick(&p,200000U); App_ModemPower_Link(&p,false);
    App_ModemPower_Tick(&p,210000U); App_ModemPower_Link(&p,false); CHECK(p.budget==320000U);
    App_ModemPower_Link(&p,true); CHECK(p.hold_until==until);
    App_ModemPower_Tick(&p,400000U); CHECK(p.state==MODEM_POWER_ONLINE);
    App_ModemPower_Link(&p,false); App_ModemPower_Tick(&p,520000U); CHECK(p.state==MODEM_POWER_DRAIN);
    powerBootRtc(false); powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U);
    CHECK(!powerOn && powerSamples==0U && submitted_count==0U);
    powerBootRtc(false); powerReady(); rtc_valid=true; powerTick(); powerTick(); powerTick();
    CHECK(powerSamples==1U && submitted_count==1U);
    puts("PASS recovery episode budget preserves original hold, cold invalid RTC cannot create fake history or prevent bounded off");
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerTick(); CHECK(powerOn);
    App_ModemPower_Drain(&l_modem.power);
#if APP_CFG_STOP_ENABLE != 0U
    l_modem.scheduleMs=clock_ms-App_ReportPeriod_Milliseconds()+APP_CFG_MODEM_PROCESS_PERIOD_MS;
#else
    l_modem.reportTicks=reportIntervalTicks()-1U;
#endif
    powerTick(); CHECK(powerOn && powerOns==1U && powerSamples==2U);
    powerTick(); powerHead(1U,l_modem.history.pending.sequence,0U,false); powerTick();
    CHECK(!powerOn && powerOns==1U); powerAdvance(60000U); CHECK(!powerOn && powerOns==1U);
    puts("PASS period coincident with drain stores sample and waits for a future period without a queued immediate re-power");
}
/** @brief 真实AO顺序：冷恢复/落盘均不耗无线电，首条仍取旧队首且不重采。 */
static void testPrepareBeforeRadio(void) {
    QEvt request={SYS_REPORT_REQUEST_SIG,0U,0U};
    powerReset(true); powerTick(); powerAdvance(59000U);
    CHECK(!powerOn && powerOns==0U && powerSamples==0U && l_modem.roundPending);
    powerHead(305U,0U,304U,true); powerTick(); powerTick();
    CHECK(powerSamples==1U && submitted_count==1U && !powerOn && l_modem.history.save_pending);
    CHECK(submitted_record.timestamp_ms==rtc_base+59040U && submitted_record.signal==99U);
    (void)active(&l_modem,&request); powerFlush(); powerAdvance(1000U);
    CHECK(powerSamples==1U && !powerOn);
    powerHead(305U,l_modem.history.pending.sequence,304U,true); powerTick();
    CHECK(powerOn && powerOns==1U && !l_modem.roundPending && !l_modem.history.save_pending);
    powerReady(); powerTick();
    CHECK(l_modem.component.runtime_op==MODEM_RUNTIME_REPORT && l_modem.history.inflight_sequence==305U);
    CHECK(strstr(l_modem.component.report_payload,"\"recordId\":\"305\"") && powerSamples==1U);
    puts("PASS prepare: 59s restore and durable append keep RF off, merged requests, immediate oldest FIFO and no ready-time resample");
}
/** @brief 无效采样不白开无线电；有旧历史仍允许上传，UTC无效则等恢复再联网校时。 */
static void testPrepareExceptions(void) {
    QEvt process={MODEM_PROCESS_SIG,0U,0U};
    unsigned old;
    powerReset(true); powerHead(0U,0U,0U,false); clock_ms+=APP_CFG_MODEM_PROCESS_PERIOD_MS;
    (void)active(&l_modem,&process); CHECK(sampleQueued); queuedSample.valid=false; powerFlush(); powerTick();
    CHECK(!powerOn && !l_modem.roundPending && submitted_count==0U);
    powerReset(true); powerHead(8U,0U,7U,true); clock_ms+=APP_CFG_MODEM_PROCESS_PERIOD_MS;
    (void)active(&l_modem,&process); queuedSample.valid=false; powerFlush(); powerTick();
    CHECK(powerOn && submitted_count==0U); powerReady(); powerTick();
    CHECK(l_modem.history.inflight_sequence==8U);
    powerReset(false); powerTick(); powerAdvance(59000U);
    CHECK(!powerOn && powerSamples==0U && l_modem.roundPending);
    powerHead(0U,0U,0U,false); powerTick(); CHECK(powerOn && powerSamples==0U);
    powerReady(); powerTick(); CHECK(powerSamples==0U); rtc_valid=true;
    powerTick(); powerTick(); powerTick(); CHECK(powerSamples==1U && submitted_count==1U);
    old=powerSamples; powerHead(9U,l_modem.history.pending.sequence,8U,false); powerTick();
    CHECK(l_modem.history.inflight_sequence==9U && powerSamples==old);
    puts("PASS prepare exceptions: failed batch without history keeps RF off, old FIFO survives, cold UTC calibrates before new cloud capture");
}
/** @brief 准备超时跨回绕仍有界；迟到落盘只保存数据，不能自动重开已结束的一轮。 */
static void testPrepareTimeout(void) {
    QEvt request={SYS_REPORT_REQUEST_SIG,0U,0U};
    powerReset(true); clock_ms=0xFFFFFF00U; powerTick();
    powerAdvance(APP_CFG_MODEM_PREPARE_TIMEOUT_MS+20U);
    CHECK(!powerOn && powerOns==0U && !l_modem.roundPending && !l_modem.reportWaiting);
#if APP_CFG_STOP_ENABLE != 0U
    CHECK(!l_modem.processEvt.ctr);
#endif
    (void)active(&l_modem,&request); CHECK(l_modem.roundPending && !powerOn);
    powerReset(true); history_accept=false; powerHead(0U,0U,0U,false); powerTick();
    powerAdvance(APP_CFG_MODEM_PREPARE_TIMEOUT_MS+20U);
    CHECK(!powerOn && !l_modem.roundPending && l_modem.history.save_pending && submitted_count==0U);
    history_accept=true; powerTick(); CHECK(submitted_count==1U);
    powerHead(1U,l_modem.history.pending.sequence,0U,false); powerTick();
    CHECK(!powerOn && powerOns==0U && !l_modem.history.save_pending);
    powerReset(true); history_accept=false; powerHead(31U,0U,30U,true); powerTick();
    powerAdvance(APP_CFG_MODEM_PREPARE_TIMEOUT_MS+20U);
    CHECK(powerOn && !l_modem.roundPending && l_modem.history.save_pending);
    powerReady(); powerTick(); CHECK(l_modem.history.inflight_sequence==31U);
    powerRx("+SENDR:0\r\nOK\r\n"); powerTick(); CHECK(completed_record==31U);
    history_accept=true; powerTick(); CHECK(submitted_count==1U);
    powerHead(32U,l_modem.history.pending.sequence,31U,true); powerTick();
    CHECK(!l_modem.history.save_pending && !l_modem.history.complete_sequence && l_modem.history.head.sequence==32U);
    puts("PASS prepare timeout: wrap-safe limit/manual retry, late completion cannot repower, persisted FIFO breaks full-queue save/power deadlock");
}
#if APP_CFG_STOP_ENABLE != 0U
/** @brief 睡眠期间完全不推进Process，用一次期限/恢复事件校验真实AO。 */
static void testStopDeadlines(void) {
    QEvt resume={SYS_POWER_RESUME_SIG,0U,0U},period={MODEM_PERIOD_SIG,0U,0U};
    AppPowerRequestEvt prep={{SYS_POWER_PREPARE_SIG,0U,0U},42U};
    uint32_t origin; unsigned samples;
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U); CHECK(!powerOn && !l_modem.processEvt.ctr);
    origin=l_modem.scheduleMs; (void)active(&l_modem,&prep.super);
    CHECK(lastVote.ready && lastVote.timed && lastVote.epoch==42U && !l_modem.periodEvt.ctr);
    clock_ms=origin+1200000U; (void)active(&l_modem,&resume); powerFlush();
    CHECK(!powerOn && powerSamples==2U && l_modem.scheduleMs==clock_ms && l_modem.processEvt.ctr);
    powerCommitSample(); CHECK(powerOn);
    /* 不能只验上电那一瞬；必须覆盖下一拍及模组启动，捕获睡前旧预算误到期。 */
    powerTick(); CHECK(powerOn && l_modem.power.state==MODEM_POWER_STARTING);
    CHECK(l_modem.power.last_tick==clock_ms &&
        l_modem.power.budget-l_modem.power.now==APP_CFG_MODEM_ROUND_BUDGET_MS-APP_CFG_MODEM_PROCESS_PERIOD_MS);
    powerAdvance(600U); CHECK(powerOn && l_modem.started && l_modem.attempts==1U);
    puts("PASS STOP actual AO: OFF disarms 20ms, vote exports deadline, no Process ticks during sleep, resume triggers once");
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U); origin=l_modem.scheduleMs;
    strcpy(stored_period,"1"); clock_ms=origin+180000U; (void)active(&l_modem,&resume); powerFlush();
    CHECK(!powerOn && powerSamples==2U && l_modem.scheduleMs==clock_ms);
    powerCommitSample(); CHECK(powerOn);
    samples=powerSamples; (void)active(&l_modem,&period); powerFlush(); CHECK(powerSamples==samples);
    puts("PASS STOP actual AO: period shortened against old origin, elapsed periods merged once");
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U); origin=l_modem.scheduleMs;
    buttonDown=true; (void)active(&l_modem,&resume); CHECK(l_modem.processEvt.ctr);
    powerAdvance(APP_CFG_BUTTON_DEBOUNCE_MS+60U); CHECK(powerAdverts==1U && l_modem.scheduleMs==origin);
    powerAdvance(300U); CHECK(powerAdverts==1U);
    puts("PASS STOP actual AO: PB15 wake restarts debounce, long hold single report and unchanged normal period origin");
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U);
    clock_ms=0xFFFFFF00U; l_modem.scheduleMs=clock_ms; strcpy(stored_period,"1"); samples=powerSamples;
    rtc_base+=100000000U; clock_ms+=60001U; (void)active(&l_modem,&period); powerFlush();
    CHECK(powerSamples==samples+1U && l_modem.scheduleMs==clock_ms);
    puts("PASS STOP actual AO: uptime wrap and UTC jump preserve relative periodic scheduling");
    powerBoot(); powerHead(1U,l_modem.history.pending.sequence,0U,false);
    powerAdvance(APP_CFG_MODEM_ROUND_BUDGET_MS+100U); origin=l_modem.scheduleMs;
    clock_ms=origin+1200000U-1500U; (void)active(&l_modem,&resume); powerFlush();
    CHECK(!powerOn && l_modem.periodEvt.ctr && !l_modem.processEvt.ctr);
    clock_ms=origin+1200000U; (void)active(&l_modem,&period); powerFlush();
    powerCommitSample(); CHECK(powerOn && l_modem.power.state==MODEM_POWER_STARTING);
    CHECK(l_modem.power.budget-l_modem.power.now==APP_CFG_MODEM_ROUND_BUDGET_MS);
    powerAdvance(600U); CHECK(powerOn && l_modem.started);
    puts("PASS STOP early RTC resume then period deadline: fresh full connection budget survives next tick and starts AT");
}
#endif
int main(void) {
    CHECK(workflowRegressionMain()==0);
    testPowerPolicy(); testPowerOffline(); testPowerOnline(); testPowerButtonAndDrain(); testRecoveryAndInvalidRtc();
    testPrepareBeforeRadio(); testPrepareExceptions(); testPrepareTimeout();
    testBacklogReplay(); testReplayStall();
#ifdef TEST_FAULT_RECORDS
    {
        BspFaultRecord fault={0},out;char summary[192];uint32_t old;uint64_t normal,progress;unsigned samples,acks;
        powerBoot();fault.reason=BSP_FAULT_HAL;fault.stage=BSP_FAULT_STAGE_IWDG_UPDATE;BSP_faultStoreCommit(&fault);old=fault.sequence;
        BSP_faultStoreCommit(&fault);
        powerHead(1U,l_modem.history.pending.sequence,0U,false);powerReady();powerTick();
        CHECK(!l_modem.faultAttempted);powerRx("+SENDR:0\r\nOK\r\n");
        powerTick();CHECK(!l_modem.faultAttempted && completion_requests==1U);
        normal=l_modem.power.normal_until;progress=l_modem.power.progress_until;samples=powerSamples;acks=completion_requests;
        powerHead(0U,0U,1U,false);powerTick();
        CHECK(l_modem.faultAttempted==old && l_modem.component.report_diagnostic);
        CHECK(strstr(l_modem.component.report_payload,"\"type\":\"fault\"") && strstr(l_modem.component.report_payload,"\"stage\":10"));
        powerRx("+SENDR:0\r\nOK\r\n");
        CHECK(BSP_faultRead(&out,true) && out.sequence==fault.sequence);
        CHECK(powerLogs==1U && powerSamples==samples && completion_requests==acks && !l_modem.history.complete_sequence);
        CHECK(l_modem.power.normal_until==normal && l_modem.power.progress_until==progress);
        powerAdvance(APP_CFG_MODEM_ONLINE_MS+200U);CHECK(!powerOn && powerOffs==1U);
        CHECK(BSP_faultQuery(0U,summary,sizeof(summary)) && !strstr(summary,"EMPTY"));
        BSP_faultReported(fault.sequence);CHECK(BSP_faultQuery(0U,summary,sizeof(summary)) && strstr(summary,"EMPTY"));
        puts("PASS actual AO + retained fault slots: durable history first, diagnostic on same round, success clears exact ID, newer fault retained, no history ACK/window renewal");
        powerBoot();fault.reason=BSP_FAULT_HAL;BSP_faultStoreCommit(&fault);
        powerHead(1U,l_modem.history.pending.sequence,0U,false);powerReady();powerTick();powerRx("+SENDR:0\r\nOK\r\n");
        powerTick();powerHead(0U,0U,1U,false);powerTick();CHECK(l_modem.faultAttempted==fault.sequence);
        powerRx("+SENDR:-1\r\nOK\r\n");CHECK(BSP_faultRead(&out,true) && out.sequence==fault.sequence);
        Modem_Component_Stop(&l_modem.component);consumeComponentResult(&l_modem);
        CHECK(BSP_faultRead(&out,true) && out.sequence==fault.sequence && !l_modem.history.complete_sequence);
        CHECK(powerLogs==1U);
        puts("PASS actual AO + retained fault slots: negative diagnostic SENDR and cancellation retain the record, no measurement success/ACK");
    }
#endif
#if APP_CFG_STOP_ENABLE != 0U
    {
        QEvt period={MODEM_PERIOD_SIG,0U,0U};AppPowerRequestEvt prepare={0};
        fault_cooldown=600000U;powerReset(true);powerHead(0U,0U,0U,false);powerTick();
        CHECK(l_modem.cooldownUntil==1200000U && !powerSamples && !powerOn);
        prepare.super.sig=SYS_POWER_PREPARE_SIG;prepare.epoch=1U;(void)active(&l_modem,&prepare.super);
        CHECK(lastVote.ready && lastVote.deadline==1200000U);
        clock_ms=1199999U;(void)active(&l_modem,&period);powerFlush();CHECK(!powerSamples && !powerOn);
        clock_ms=1200000U;(void)active(&l_modem,&period);powerFlush();CHECK(powerSamples==1U && !powerOn && !l_modem.cooldownUntil);
        powerCommitSample();CHECK(powerOn);fault_cooldown=0U;
        puts("PASS actual AO fault cooldown exports STOP deadline, suppresses startup RF and samples once at expiry");
    }
    testStopDeadlines();
    puts("STOP deadline tests: 5 groups passed (actual Modem AO)");
#ifdef TEST_RESET_SLEEP_REAL
    /* 新启动读取Flash再恢复AO，不能把这段启动时间累加成上传周期偏移。 */
    powerReset(true);reset_resume=true;reset_deadline=1200000U;clock_ms=1200500U;
    powerHead(0U,0U,0U,false);powerTick();
    CHECK(powerSamples==1U && !powerOn && l_modem.scheduleMs==1200000U && exported_deadline==2400000U);
    powerTick();CHECK(powerSamples==1U);powerCommitSample();CHECK(powerOn);
    powerReset(true);reset_resume=reset_button=true;reset_deadline=1200000U;clock_ms=100000U;
    powerHead(0U,0U,0U,false);powerTick();CHECK(powerSamples==1U && !powerOn && l_modem.scheduleMs==0U && exported_deadline==1200000U);
    powerReset(true);reset_resume=true;reset_deadline=1200000U;clock_ms=1198000U;
    powerHead(0U,0U,0U,false);powerTick();CHECK(!powerSamples && !powerOn && exported_deadline==1200000U);
    powerReset(true);reset_resume=true;reset_enabled=false;reset_deadline=1200000U;clock_ms=1200000U;
    powerHead(0U,0U,0U,false);powerTick();CHECK(!powerSamples && !powerOn && !l_modem.component.report_enabled);
    powerReset(true);reset_resume=true;reset_deadline=20U;clock_ms=30U;
    powerHead(0U,0U,0U,false);powerTick();CHECK(powerSamples==1U && l_modem.scheduleMs==20U && exported_deadline==1200020U);
    puts("PASS reset sleep actual AO: delayed Flash init, button/early wake, disabled report, uptime wrap; no duplicate sample and fixed next deadline");
#endif
#endif
    puts("power tests: 12 groups passed (actual Modem AO, hardware/Store boundary model)"); return 0;
}
