/* 主机验证：真实批采样、蓝牙窗口及 MQTT 状态机；硬件与时钟由测试替身注入。
 * 不属于固件编译源，不验证实际无线链路、电气时序或云端接收。 */
#include "bsp.h"
#include "sensor_cycle.h"
#include "ble_runtime.h"
#include "report_period.h"
#include "store.h"
#include "modem_history.h"
#include "modem_clock.h"
#include "backend/ble_backend.h"
#include "drv_battery.h"
#include "svc_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* 复用真实静态运行期状态机，避免仅为测试扩大组件公共 API。 */
#include "../../component/modem/modem_component.c"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
/* 只替换Store介质/调度边界，周期校验和BLE协议调用真实实现。 */
static char stored_period[8] = "20";
static svc_status_t store_status = SVC_OK;
static unsigned store_writes;
static SvcHistoryRecord submitted_record;
static unsigned submitted_count;
static bool history_accept=true;
static bool completion_accept=true;
static unsigned completion_requests;
static uint64_t completed_record;
bool App_History_Acknowledge(uint64_t sequence) {
    if(!completion_accept) { return false; }
    ++completion_requests; completed_record=sequence; return true;
}
bool App_History_Append(SvcHistoryRecord const *record) {
    if(!history_accept) { return false; } submitted_record=*record; ++submitted_count; return true;
}
char const *App_Store_Value(uint8_t id) {
#ifdef TEST_BLE_POWER
    if(id==SVC_PARAM_BLE_SN) { return "NODE0001"; }
    if(id==SVC_PARAM_BLE_PIN) { return "123456"; }
    if(id==SVC_PARAM_BLE_UUID) { return APP_CFG_BLE_SERVICE_UUID; }
    if(id==SVC_PARAM_BLE_DEVNAME || id==SVC_PARAM_BLE_MODEL || id==SVC_PARAM_BLE_BATCH) { return "TEST"; }
#endif
#ifdef TEST_MODEM_POWER
    if(id==SVC_PARAM_BLE_SN) { return "NODE0001"; }
    if(id==SVC_PARAM_MEASUREMENT_MODE) { return "3"; }
    if(id==SVC_PARAM_REPORT_MASK) { return "15"; }
#endif
    CHECK(id == SVC_PARAM_TRANSINTVL); return stored_period;
}
svc_status_t App_Store_SetName(char const *name, char const *value) {
    CHECK(strcmp(name,"transintvl")==0);
    if (store_status != SVC_OK) { return store_status; }
    CHECK(strlen(value)<sizeof(stored_period)); strcpy(stored_period,value); ++store_writes;
    return SVC_OK;
}
static uint32_t clock_ms;
static bool rtc_valid=true, rtc_accept=true;
static uint64_t rtc_base=APP_CFG_TIME_MIN_MS;
static unsigned rtc_sets;
static unsigned sensor_starts, battery_starts, sensor_ticks, battery_ticks;
static bool sensor_busy, sensor_done, sensor_stuck, battery_busy, battery_done;
static drv_status_t sensor_status, battery_status;
static int32_t angle;
static uint8_t sensor_mode = APP_CFG_SCL3300_MODE;
drv_status_t DRV_Sensor_SetMode(uint8_t mode) {
    if (mode < 1U || mode > 4U) { return DRV_ERR_PARAM; }
    if (mode == sensor_mode) { return DRV_OK; }
    if (sensor_busy || sensor_done) { return DRV_ERR_BUSY; }
    sensor_mode = mode; return DRV_OK;
}
uint32_t BSP_uptimeMs(void) { return clock_ms; }
bool BSP_rtcNowMs(uint64_t *out) { *out=rtc_base+clock_ms; return rtc_valid; }
bool BSP_rtcSetMs(uint64_t value) {
    if(!rtc_accept) { return false; } rtc_base=value-clock_ms; rtc_valid=true; ++rtc_sets; return true;
}
void BSP_spiProcess(void) { }
void SVC_Log_Printf(svc_log_lvl_t lvl, char const *fmt, ...) { (void)lvl; (void)fmt; }
void DRV_Sensor_Process(void) {
    if (sensor_busy && !sensor_stuck && ++sensor_ticks >= 2U) { sensor_busy=false; sensor_done=true; }
}
bool DRV_Sensor_IsReady(void) { return !sensor_busy && !sensor_done; }
void DRV_Sensor_SetAwake(bool awake) { (void)awake; }
bool DRV_Sensor_IsDone(void) { return sensor_done; }
drv_status_t DRV_Sensor_StartSample(void) {
    if (!DRV_Sensor_IsReady()) { return DRV_ERR_BUSY; }
    sensor_busy=true; sensor_ticks=0U; ++sensor_starts; return DRV_OK;
}
drv_status_t DRV_Sensor_GetSample(DrvSensorSample *out) {
    unsigned i;
    if (!sensor_done) { return DRV_ERR_BUSY; }
    sensor_done=false;
    if (sensor_status != DRV_OK) { return sensor_status; }
    memset(out,0,sizeof(*out));
    for (i=0;i<DRV_SENSOR_AXIS_COUNT;++i) { out->angle_cdeg[i]=angle; }
    out->temp_cC=2530; angle+=100; return DRV_OK;
}
void DRV_Battery_Process(void) {
    if (battery_busy && ++battery_ticks >= 14U) { battery_busy=false; battery_done=true; }
}
bool DRV_Battery_IsDone(void) { return battery_done; }
drv_status_t DRV_Battery_StartSample(void) {
    CHECK(!battery_busy && !battery_done);
    battery_busy=true; battery_ticks=0U; ++battery_starts; return DRV_OK;
}
drv_status_t DRV_Battery_GetSample(DrvBatterySample *out) {
    CHECK(battery_done); battery_done=false;
    out->voltage_mV=3670U; return battery_status;
}
void DRV_Battery_Cancel(void) { battery_busy=false; battery_done=false; }
DrvBatteryDiagnostic DRV_Battery_GetDiagnostic(void) {
    DrvBatteryDiagnostic d={0}; d.reason="injected"; return d;
}
static void resetCycle(SensorCycle *c) {
    clock_ms=0; sensor_starts=battery_starts=0;
    sensor_busy=sensor_done=sensor_stuck=battery_busy=battery_done=false;
    sensor_status=battery_status=DRV_OK; angle=100; sensor_mode=APP_CFG_SCL3300_MODE;
    App_SensorCycle_Init(c);
}
static SensorCycleResult completeCycle(SensorCycle *c) {
    SensorCycleResult r;
    unsigned i;
    for(i=0;i<500U;++i) {
        clock_ms+=20U; App_SensorCycle_Process(c);
        if(App_SensorCycle_Take(c,&r)) { return r; }
    }
    CHECK(false); memset(&r,0,sizeof(r)); return r;
}
static void testCycle(void) {
    SensorCycle c; SensorCycleResult r; unsigned i;
    resetCycle(&c);
    for(i=0;i<500U;++i) { clock_ms+=20U; App_SensorCycle_Process(&c); }
    CHECK(sensor_starts==0U && battery_starts==0U);
    App_SensorCycle_Request(&c,SENSOR_TARGET_CLOUD); App_SensorCycle_Process(&c);
    c.requested_report_mask=2U;
    App_SensorCycle_Request(&c,SENSOR_TARGET_BLE);
    for(i=0;i<10U;++i) { clock_ms+=20U; App_SensorCycle_Process(&c); }
    CHECK(!App_SensorCycle_Take(&c,&r)); /* 倾角已齐也必须等本次电池终态。 */
    r=completeCycle(&c);
    CHECK(r.valid && r.targets==3U && r.battery_valid && r.battery_mV==3670U);
    CHECK(sensor_starts==4U && battery_starts==1U && r.sensor.angle_cdeg[0]==250);
    CHECK(r.time_valid && r.timestamp_ms==APP_CFG_TIME_MIN_MS+10000U && r.report_mask==15U);
    angle=2000; App_SensorCycle_Request(&c,SENSOR_TARGET_CLOUD); r=completeCycle(&c);
    CHECK(r.sensor.angle_cdeg[0]==2150 && sensor_starts==8U); /* 不混入上一批。 */
    CHECK(r.report_mask==2U);
    puts("PASS idle, merged requests, complete battery, and batch filter reset");
    resetCycle(&c); battery_status=DRV_ERR_BUS;
    App_SensorCycle_Request(&c,SENSOR_TARGET_CLOUD); r=completeCycle(&c);
    CHECK(r.valid && !r.battery_valid);
    resetCycle(&c); sensor_status=DRV_ERR_BUS;
    App_SensorCycle_Request(&c,SENSOR_TARGET_BLE); r=completeCycle(&c);
    CHECK(!r.valid && !battery_busy);
    resetCycle(&c); sensor_stuck=true;
    App_SensorCycle_Request(&c,SENSOR_TARGET_CLOUD); r=completeCycle(&c); CHECK(!r.valid);
    sensor_stuck=false; App_SensorCycle_Request(&c,SENSOR_TARGET_BLE);
    r=completeCycle(&c); CHECK(r.valid);
    resetCycle(&c); clock_ms=UINT32_MAX-50U;
    App_SensorCycle_Request(&c,SENSOR_TARGET_CLOUD); r=completeCycle(&c); CHECK(r.valid);
    puts("PASS invalid battery, sensor fault, timeout recovery, and time wrap");
}
static char input[256], last_command[MODEM_COMPONENT_COMMAND_MAX];
static size_t input_size, writes;
static unsigned port_status;
static size_t testReadPort(void *ctx,uint8_t *out,size_t cap) {
    size_t n=input_size<cap?input_size:cap; (void)ctx;
    memcpy(out,input,n); memmove(input,input+n,input_size-n); input_size-=n; return n;
}
static uint32_t tickPort(void *ctx) { (void)ctx; return clock_ms; }
static ble_port_status_t writeBle(void *ctx,uint8_t const *p,size_t n) {
    (void)ctx; CHECK(n<sizeof(last_command)); memcpy(last_command,p,n); last_command[n]=0;
    ++writes; return (ble_port_status_t)port_status;
}
static modem_port_status_t writeModem(void *ctx,uint8_t const *p,size_t n) {
    (void)ctx; CHECK(n<sizeof(last_command)); memcpy(last_command,p,n); last_command[n]=0;
    ++writes; return (modem_port_status_t)port_status;
}
static void feed(char const *line) { input_size=strlen(line); memcpy(input,line,input_size); }
static BlePort bp={NULL,writeBle,testReadPort,tickPort,NULL};
static BleConfig bc={"test-device","123456","test-device","CDAB0000-1234-5678-1234-56789ABCDE00","test","test","test"};
static void readyBle(BleComponent *b,BleRuntime *r) {
    clock_ms=0; writes=0; input_size=0; port_status=0;
    App_BleRuntime_Init(r); BLE_Component_Init(b,&bp,&bc,r->params,7U); b->state=BLE_COMPONENT_READY;
}
static void testBle(void) {
    BleComponent b; BleRuntime r; char buffer[200]; char const *sent; unsigned i;
    readyBle(&b,&r);
    CHECK(strcmp(BLE_Backend_Command(&bc,4,buffer,sizeof(buffer)),"AT+ADE=0\r\n")==0);
    CHECK(!App_BleRuntime_Process(&r,&b,0)); BLE_Component_Process(&b); CHECK(writes==0U);
    App_BleRuntime_OpenWindow(&r,&b,0); (void)App_BleRuntime_Process(&r,&b,0); BLE_Component_Process(&b);
    CHECK(strcmp(last_command,"AT+ADE=1\r\n")==0 && b.advert_pending);
    feed("+OK\r\n"); BLE_Component_Process(&b); CHECK(b.advert_enabled);
    clock_ms=119000; App_BleRuntime_OpenWindow(&r,&b,clock_ms);
    clock_ms=120001; CHECK(!App_BleRuntime_Process(&r,&b,clock_ms) && r.window_open);
    b.connected=b.authenticated=true;
    CHECK(App_BleRuntime_Process(&r,&b,clock_ms));
    CHECK(!App_BleRuntime_Process(&r,&b,clock_ms));
    clock_ms=239000; (void)App_BleRuntime_Process(&r,&b,clock_ms); BLE_Component_Process(&b);
    CHECK(!r.window_open && b.connected && !b.advert_pending);
    feed("+DISCONNECT-0\r\n"); BLE_Component_Process(&b);
    CHECK(!b.connected && b.advert_pending && strcmp(last_command,"AT+ADE=0\r\n")==0);
    feed("+OK\r\n"); BLE_Component_Process(&b); CHECK(!b.advert_enabled);
    puts("PASS default disabled, window restart/expiry, connected session, and disconnect disable");
    readyBle(&b,&r); b.connected=b.authenticated=true;
    CHECK(App_BleRuntime_Process(&r,&b,0));
    App_BleRuntime_Measurement(&r,2509,137,25,8859,3670,true,true);
    CHECK(!App_BleRuntime_Process(&r,&b,100));
    CHECK(BLE_Component_TakeSentReport(&b)==NULL); BLE_Component_Process(&b);
    sent=BLE_Component_TakeSentReport(&b); CHECK(sent && strstr(sent,"\"voltage\":3670"));
    CHECK(strstr(sent,"\"temperature\":25.09") && BLE_Component_TakeSentReport(&b)==NULL);
    r.params[6].value.value.integer=2;
    CHECK(!App_BleRuntime_Process(&r,&b,2000));
    CHECK(!App_BleRuntime_Process(&r,&b,119999));
    CHECK(!App_BleRuntime_Process(&r,&b,120000)); /* BLE不再启动独立周期。 */
    App_BleRuntime_Measurement(&r,2500,1,2,3,0,false,true);
    (void)App_BleRuntime_Process(&r,&b,5100); BLE_Component_Process(&b);
    sent=BLE_Component_TakeSentReport(&b); CHECK(sent && !strstr(sent,"\"voltage\""));
    App_BleRuntime_Measurement(&r,0,0,0,0,0,false,false);
    CHECK(!r.data_pending);
    puts("PASS fresh first sample, no duplicate BLE timer, real battery, invalid omission, and sent notification");
    readyBle(&b,&r); BLE_Component_SetAdvertising(&b,true);
    for(i=0;i<APP_CFG_BLE_ADVERT_ATTEMPTS;++i) {
        BLE_Component_Process(&b); CHECK(b.advert_pending);
        feed("+ERP\r\n"); BLE_Component_Process(&b);
        clock_ms+=APP_CFG_BLE_ADVERT_RETRY_MS;
    }
    CHECK(b.state==BLE_COMPONENT_FAILED);
    readyBle(&b,&r); port_status=BLE_PORT_ERROR; BLE_Component_SetAdvertising(&b,true);
    for(i=0;i<APP_CFG_BLE_ADVERT_ATTEMPTS;++i) { BLE_Component_Process(&b); clock_ms+=APP_CFG_BLE_ADVERT_RETRY_MS; }
    CHECK(b.state==BLE_COMPONENT_FAILED);
    readyBle(&b,&r); BLE_Component_SetAdvertising(&b,true);
    for(i=0;i<APP_CFG_BLE_ADVERT_ATTEMPTS;++i) {
        BLE_Component_Process(&b); CHECK(b.advert_pending);
        clock_ms+=BLE_COMPONENT_TIMEOUT_MS; BLE_Component_Process(&b);
        clock_ms+=APP_CFG_BLE_ADVERT_RETRY_MS;
    }
    CHECK(b.state==BLE_COMPONENT_FAILED && b.failure==BLE_FAILURE_TIMEOUT);
    readyBle(&b,&r); b.tx_head=2; b.tx_tail=1; b.tx_count=1; b.data_sent=true;
    BLE_Component_Start(&b); CHECK(b.tx_head==0 && b.tx_tail==0 && b.tx_count==0 && !b.data_sent);
    puts("PASS bounded AT response/write failures and restart queue reset");
}
extern void BLE_Protocol_Payload(BleComponent *,uint8_t const *,uint16_t);
static void setBlePeriod(BleComponent *b,char const *raw,bool ok) {
    char json[128];
    (void)snprintf(json,sizeof(json),"{\"cmd\":\"set\",\"param\":\"sample_interval\",\"v\":%s}",raw);
    b->tx_count=b->tx_head=b->tx_tail=0;
    BLE_Protocol_Payload(b,(uint8_t const *)json,(uint16_t)strlen(json));
    CHECK(b->tx_count==1U);
    CHECK(strstr(b->tx_queue[0],ok ? "\"ok\":true" : "\"ok\":false"));
}
static void testUnifiedPeriod(void) {
    BleComponent b; BleRuntime r;
    readyBle(&b,&r); b.connected=b.authenticated=true;
    CHECK(strcmp(r.params[6].unit,"min")==0 && r.params[6].minimum==1 && r.params[6].maximum==20);
    store_writes=0; store_status=SVC_OK; strcpy(stored_period,"20");
    setBlePeriod(&b,"2",true);
    CHECK(store_writes==1U && strcmp(stored_period,"2")==0);
    CHECK(App_ReportPeriod_Minutes()==2U && App_ReportPeriod_Milliseconds()==120000U);
    CHECK(r.params[6].value.value.integer==2);
    setBlePeriod(&b,"0",false); setBlePeriod(&b,"21",false);
    setBlePeriod(&b,"2.5",false); setBlePeriod(&b,"2abc",false);
    CHECK(store_writes==1U && App_ReportPeriod_Minutes()==2U);
    store_status=SVC_ERR_STATE; setBlePeriod(&b,"3",false);
    CHECK(r.params[6].value.value.integer==2 && App_ReportPeriod_Minutes()==2U);
    store_status=SVC_OK;
    App_BleRuntime_Init(&r); /* 模拟应用重建，持久参数仍来自Store。 */
    CHECK(App_ReportPeriod_Minutes()==2U);
    CHECK(App_ReportPeriod_SetMinutes(5U)==SVC_OK && App_ReportPeriod_Milliseconds()==300000U);
    strcpy(stored_period,"bad"); CHECK(App_ReportPeriod_Minutes()==APP_CFG_MODEM_TRANS_INTERVAL_DEFAULT);
    strcpy(stored_period,"1440"); CHECK(App_ReportPeriod_Minutes()==APP_CFG_MODEM_TRANS_INTERVAL_DEFAULT);
    strcpy(stored_period,"2");
    puts("PASS BLE protocol changes unified persisted minute period; bounds, malformed values, and store failure");
}
static char report_diag[MODEM_DIAG_LINE_MAX];
static unsigned report_diags;
static char location_diag[MODEM_DIAG_LINE_MAX];
static unsigned location_diags;
/** @brief 捕获发布错误诊断，确认只保留错误文本、没有命令或测量负载。 */
static void captureModemTrace(void *ctx, char const *text) {
    (void)ctx;
    if(strncmp(text,"location ",9U)==0 && strstr(text,"detail=")) {
        size_t i;
        CHECK(strlen(text)<sizeof(location_diag));
        for(i=0U;text[i];++i) { CHECK((unsigned char)text[i]>=32U && (unsigned char)text[i]<127U); }
        strcpy(location_diag,text); ++location_diags;
    }
    if (strstr(text,"runtime publish fail") != NULL) {
        CHECK(strlen(text)<sizeof(report_diag));
        strcpy(report_diag,text); ++report_diags;
        CHECK(strstr(text,"AT+MQTTPUB")==NULL && strstr(text,"temperature")==NULL);
    }
}
static ModemPort mp={NULL,writeModem,testReadPort,tickPort,captureModemTrace};
/** @brief 逐个验证15种合法上传选择、单位、缺失字段及非法值无副作用。 */
static void testReportMask(void) {
    ModemComponent m; ModemConfig cfg={0}; unsigned mask;
    cfg.product_id="test-product"; cfg.device_id="test-device";
    Modem_Component_Init(&m,&mp,&cfg);
    m.data.temperature_cC=-123; m.data.angle_x_cdeg=-3;
    m.data.acc_mg[0]=-1000; m.data.acc_mg[1]=0; m.data.acc_mg[2]=1000;
    m.data.battery_valid=true; m.data.battery_mV=3700;
    strcpy(m.data.tac,"ABCD"); strcpy(m.data.cell_id,"1234");
    m.data.location_valid=true; m.data.lon_e6=123456789; m.data.lat_e6=-12345678;
    for(mask=1;mask<=15;++mask) {
        CHECK(Modem_Component_SetReportMask(&m,(uint16_t)mask) && buildReport(&m));
        CHECK(strstr(m.payload,"\"deviceId\":\"test-device\"") && !strstr(m.payload,"{,") && !strstr(m.payload,",}"));
        CHECK((strstr(m.payload,"signal_quality")!=NULL)==((mask&1U)!=0));
        CHECK((strstr(m.payload,"cell_tac")!=NULL)==((mask&1U)!=0));
        CHECK(!strstr(m.payload,"location_lon") && !strstr(m.payload,"location_lat"));
        CHECK((strstr(m.payload,"\"acc_x\":-1000")!=NULL)==((mask&2U)!=0));
        CHECK((strstr(m.payload,"\"acc_y\":0")!=NULL)==((mask&2U)!=0));
        CHECK((strstr(m.payload,"\"acc_z\":1000")!=NULL)==((mask&2U)!=0));
        CHECK((strstr(m.payload,"\"angle_x\":-0.03")!=NULL)==((mask&4U)!=0));
        CHECK((strstr(m.payload,"\"temperature\":-1.23")!=NULL)==((mask&8U)!=0));
        CHECK((strstr(m.payload,"\"battery_voltage\":3.700")!=NULL)==((mask&8U)!=0));
    }
    CHECK(!Modem_Component_SetReportMask(&m,0) && !Modem_Component_SetReportMask(&m,16));
    CHECK(!Modem_Component_SetReportMask(&m,UINT16_MAX) && m.report_mask==15U);
    m.data.battery_valid=false; m.data.location_valid=false; m.data.tac[0]=m.data.cell_id[0]=0;
    CHECK(buildReport(&m) && !strstr(m.payload,"battery_voltage") && !strstr(m.payload,"location_") && !strstr(m.payload,"cell_"));
    CHECK(Modem_Component_SetReportMask(&m,2U) && buildReport(&m));
    CHECK(strcmp(m.payload,"{\"deviceId\":\"test-device\",\"properties\":{\"acc_x\":-1000,\"acc_y\":0,\"acc_z\":1000}}") == 0);
    puts("PASS all 15 report masks, acceleration mg, negative angles, omission and invalid-mask retention");
}
#if (MODEM_COMPONENT_BACKEND == MODEM_BACKEND_MN316)
static void testModem(void) {
    ModemComponent m; ModemConfig cfg={0}; char saved[MODEM_COMPONENT_PAYLOAD_MAX];
    char command[MODEM_COMPONENT_COMMAND_MAX]; char const *result; bool success;
    clock_ms=0; port_status=0; input_size=writes=0; report_diags=0;
    cfg.product_id="test-product"; cfg.device_id="test-device";
    Modem_Component_Init(&m,&mp,&cfg); buildTopics(&m); finishPlan(&m);
    CHECK(!m.report_requested); m.cell_requested=false;
    m.data.temperature_cC=2509; m.data.battery_valid=true; m.data.battery_mV=3670;
    Modem_Component_RequestReport(&m); Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_SIGNAL && strstr(last_command,"AT+CSQ"));
    feed("+CSQ: 15,99\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.signal_revision==1U && m.data.signal_quality==15);
    Modem_Component_Process(&m); CHECK(m.runtime_op==MODEM_RUNTIME_REPORT);
    strcpy(saved,m.report_payload); strcpy(command,last_command);
    CHECK(strstr(saved,"\"signal_quality\":15") && strstr(saved,"\"battery_voltage\":3.670"));
    CHECK(Modem_Component_TakeReportResult(&m,&success)==NULL);
    m.data.temperature_cC=9900; strcpy(m.payload,"downlink-overwrite");
    CHECK(Modem_Component_SetReportMask(&m,MODEM_REPORT_ENVIRONMENT));
    feed("+CME ERROR:8002\r\n"); Modem_Component_Process(&m);
    result=Modem_Component_TakeReportResult(&m,&success);
    CHECK(result && !success && strcmp(result,saved)==0 && m.report_requested);
    CHECK(report_diags==1 && strstr(report_diag,"+CME ERROR:8002"));
    CHECK(strstr(report_diag,"reason=3") && strstr(report_diag,"attempt=1/4"));
    /* 8002 属于「会话风险」（2026-10-14 新机制）：下一次推进先复核会话状态，而不是直接重发。
     * 状态 5 = 会话仍可用 → 保留链路，后面的重发/信号刷新照旧。 */
    CHECK(m.session_check);
    Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_STATE && strstr(last_command,"AT+MQTTSTAT?"));
    feed("+MQTTSTAT:5\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_READY && !m.session_check);
    Modem_Component_RequestSignal(&m);
    clock_ms+=MODEM_COMPONENT_UPLINK_RETRY_MS; Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_SIGNAL);
    feed("+CSQ: 18,99\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.uplink_retry==1U); /* CSQ成功不能让发布无限重试。 */
    Modem_Component_Process(&m);
    CHECK(strcmp(command,last_command)==0 && strcmp(saved,m.report_payload)==0);
    feed("OK\r\n"); Modem_Component_Process(&m);
    result=Modem_Component_TakeReportResult(&m,&success);
    CHECK(result && success && strcmp(result,saved)==0 && !m.report_requested);
    CHECK(Modem_Component_TakeReportResult(&m,&success)==NULL);
    puts("PASS fresh first-report gate, CSQ refresh, frozen retry payload, and ACK-only success");
    CHECK(Modem_Component_SetReportMask(&m,MODEM_REPORT_ALL));
    Modem_Component_RequestReport(&m); Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_SIGNAL);
    feed("ERROR\r\n"); Modem_Component_Process(&m); CHECK(m.data.signal_quality==99);
    Modem_Component_Process(&m); CHECK(strstr(m.report_payload,"\"signal_quality\":99"));
    CHECK(strstr(m.report_payload,"\"temperature\":99.00"));
    puts("PASS failed CSQ becomes unknown and next report uses new measurement");
    strcpy(saved,m.report_payload);
    { unsigned i;
      for(i=0;i<4;++i) {
        char attempt[32];
        if(i!=0U) {
            clock_ms+=MODEM_COMPONENT_UPLINK_RETRY_MS; Modem_Component_Process(&m);
            CHECK(m.runtime_op==MODEM_RUNTIME_REPORT && strcmp(saved,m.report_payload)==0);
        }
        feed(i==0U?"ERROR\r\n":i==1U?"+CMS ERROR:500\r\n":i==2U?"+MQTTPUB:FAIL\r\n":"+CME ERROR:8002\r\n");
        Modem_Component_Process(&m);
        sprintf(attempt,"attempt=%u/4",i+1U); CHECK(strstr(report_diag,attempt));
        CHECK(strstr(report_diag,i==0U?"ERROR":i==1U?"+CMS ERROR:500":i==2U?":FAIL":"+CME ERROR:8002"));
        CHECK(m.state==(i==3U?MODEM_COMPONENT_FAILED:MODEM_COMPONENT_READY));
        result=Modem_Component_TakeReportResult(&m,&success); CHECK(result && !success && strcmp(result,saved)==0);
      }
    }
    CHECK(report_diags==5U);
    puts("PASS raw CME/CMS/ERROR/FAIL diagnostics, frozen four attempts and terminal reconnect state");
}
/** @brief 在线期会话健康通知（2026-10-14 新增）：LOST 直接重建、RISK 先复核状态。
 *  对应现场：`+MQTTTO:5`（ping 超时）后云平台显示掉线，而设备侧上行还能发、下行静默。 */
static void testSessionCheck(void) {
    ModemComponent m; ModemConfig cfg={0};
    cfg.product_id="test-product"; cfg.device_id="test-device";
    /* ① `+MQTTREC:n` = 模组自己在重连 → 会话已丢，直接判链路失效（不走状态查询） */
    clock_ms=0; port_status=0; input_size=writes=0;
    Modem_Component_Init(&m,&mp,&cfg); buildTopics(&m); finishPlan(&m);
    feed("+MQTTREC:1\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_FAILED && !m.session_check);
    /* ② `+MQTTTO:5` = ping 超时 → 先复核：只有模组报「已连接（5）」才算会话可用 */
    Modem_Component_Init(&m,&mp,&cfg); buildTopics(&m); finishPlan(&m);
    feed("+MQTTTO:5\r\n"); Modem_Component_Process(&m);
    CHECK(m.session_check && m.runtime_op==MODEM_RUNTIME_STATE);
    CHECK(strstr(last_command,"AT+MQTTSTAT?")!=NULL);
    feed("+MQTTSTAT:5\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_READY && !m.session_check);
    /* ③ 在线期收到 `+CME ERROR:8002` 同样触发复核；状态不是 5 → 判会话不可用 */
    feed("+CME ERROR:8002\r\n"); Modem_Component_Process(&m);
    CHECK(m.session_check && m.runtime_op==MODEM_RUNTIME_STATE);
    feed("+MQTTSTAT:3\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_FAILED && !m.session_check);
    puts("PASS online session health: LOST rebuilds, RISK re-checks AT+MQTTSTAT and rebuilds when not 5");
}
#elif (MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C)
/** @brief 建立可测试的 ML307C 在线实例，外部串口由测试替身提供。 */
static void readyMl307c(ModemComponent *m) {
    static ModemConfig const cfg={"broker.test",1883U,"test-product","test-device",
                                  "test-user","test-pass",300U,1200U};
    clock_ms=0; port_status=0; input_size=writes=0; report_diags=0;
    Modem_Component_Init(m,&mp,&cfg); finishPlan(m); m->cell_requested=false;
}
/** @brief 验证度云计划、真实报告冻结/重试、下行邮箱与新 JSON 回复。 */
static void testModem(void) {
    ModemComponent m; ModemBackend const *b=Modem_Backend_Get();
    unsigned i; bool success, sub=false, reset=false;
    char expected[MODEM_COMPONENT_TOKEN_MAX], saved[MODEM_COMPONENT_PAYLOAD_MAX];
    char line[MODEM_COMPONENT_URC_MAX]; char const *result;
    struct ModemCommandRequest request;
    readyMl307c(&m);
    CHECK(b->plan_count==20U && APP_CFG_MODEM_UART_BAUD==115200U);
    CHECK(APP_CFG_MODEM_POWER_CYCLE_ENABLE==0U);
    for(i=0;i<b->plan_count;++i) {
        CHECK(b->plan[i].tolerate==NULL && b->plan[i].post_success_delay_ms==0U);
        if(b->plan[i].op==MODEM_OP_TOPIC_SUB) {
            m.topic_cursor=0U;
            CHECK(b->build(&m,(uint8_t)i,expected,sizeof(expected)));
            CHECK(strstr(m.command,"AT+MQTTSUB=1,") && strstr(m.command,"/command\",1"));
            CHECK(strcmp(expected,"+MQTTSUB:")==0); sub=true;
        }
        if(b->plan[i].op==MODEM_OP_CHANNEL_OPEN) {
            CHECK(b->build(&m,(uint8_t)i,expected,sizeof(expected)));
            CHECK(strcmp(m.command,"AT+RESET")==0); reset=true;
        }
    }
    CHECK(sub && reset);
    puts("PASS ML307C 20-step DTU plan with persisted publication cleanup, command subscription, UART and soft activation");
    CHECK(!m.report_requested);
    m.data.temperature_cC=2509; m.data.battery_valid=true; m.data.battery_mV=3670;
    Modem_Component_RequestReport(&m); Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_SIGNAL && strstr(last_command,"AT+CSQ"));
    feed("+CSQ:15,99\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.data.signal_quality==15); Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_REPORT && strstr(last_command,"AT+SENDR=\"1["));
    strcpy(saved,m.report_payload);
    CHECK(strstr(saved,"\"deviceId\":\"test-device\"") && strstr(saved,"\"battery_voltage\":3.670"));
    feed("OK\r\n"); Modem_Component_Process(&m);
    CHECK(Modem_Component_TakeReportResult(&m,&success)==NULL);
    feed("+SENDR:-1\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(Modem_Component_TakeReportResult(&m,&success)==NULL);
    clock_ms+=MODEM_COMPONENT_TIMEOUT_MS; Modem_Component_Process(&m);
    result=Modem_Component_TakeReportResult(&m,&success);
    CHECK(result && !success && strcmp(result,saved)==0 && m.report_requested);
    m.data.temperature_cC=9900;
    CHECK(Modem_Component_SetReportMask(&m,MODEM_REPORT_ENVIRONMENT));
    clock_ms+=MODEM_COMPONENT_UPLINK_RETRY_MS; Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_REPORT && strcmp(saved,m.report_payload)==0);
    feed("+SENDR:0\r\nOK\r\n"); Modem_Component_Process(&m);
    result=Modem_Component_TakeReportResult(&m,&success);
    CHECK(result && success && strcmp(result,saved)==0 && !m.report_requested);
    puts("PASS ML307C frozen JSON retry; plain OK and negative SENDR cannot report success");
    readyMl307c(&m);
    CHECK(Modem_Component_RequestDiagnostic(&m,"{\"type\":\"fault\"}"));
    Modem_Component_Process(&m);feed("+SENDR:0\r\nOK\r\n");Modem_Component_Process(&m);
    CHECK(!Modem_Component_TakeReportResult(&m,&success));
    CHECK(Modem_Component_TakeDiagnosticResult(&m,&success) && success);
    CHECK(!Modem_Component_TakeDiagnosticResult(&m,&success));
    CHECK(!Modem_Component_TakeReportResult(&m,&success));
    m.data.timestamp_ms=1793500000000ULL;m.data.record_id=55U;
    CHECK(Modem_Component_RequestStoredReport(&m));Modem_Component_Process(&m);
    feed("+SENDR:0\r\nOK\r\n");Modem_Component_Process(&m);
    CHECK(!Modem_Component_TakeDiagnosticResult(&m,&success));
    CHECK(Modem_Component_TakeReportResult(&m,&success) && success);
    puts("PASS diagnostic and history results are disjoint on the same publication slot");

    snprintf(line,sizeof(line),"+RECV,2,\"%s\",{\"id\":\"foreign-channel\",\"command\":\"AT\"}\r\n",
             m.topic[MODEM_TOPIC_COMMAND].name);
    feed(line); while(input_size!=0U) { Modem_Component_Process(&m); }
    CHECK(!Modem_Component_TakeCommand(&m,&request) && !m.reply_pending);
    snprintf(line,sizeof(line),"+RECV,1,\"%s\",{\"id\":\"cmd-ml307\",\"command\":\"AT\"}\r\n",
             m.topic[MODEM_TOPIC_COMMAND].name);
    feed(line);
    /* 模拟分片 RX：单次 Process 最多读取配置预算，长主题和 JSON 需要多拍。 */
    while(input_size!=0U) { Modem_Component_Process(&m); }
    CHECK(Modem_Component_TakeCommand(&m,&request));
    CHECK(strcmp(request.id,"cmd-ml307")==0 && strcmp(request.command,"AT")==0);
    Modem_Component_CompleteCommand(&m,request.id,request.command,"OK\r\n");
    Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_REPLY && strstr(last_command,"AT+SENDR="));
    CHECK(strstr(m.reply_payload,"\"id\":\"cmd-ml307\"") && strstr(m.reply_payload,"OK\\r\\n"));
    feed("+SENDR:0\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(!m.reply_pending);
    puts("PASS ML307C RECV command mailbox and current JSON reply routed by SENDR");
    Modem_Component_RequestReport(&m); Modem_Component_Process(&m);
    feed("ERROR\r\n"); Modem_Component_Process(&m);
    CHECK(m.data.signal_quality==99);
    puts("PASS ML307C failed CSQ replaces stale signal with unknown 99");
}
/** @brief 验证定期复核、重启/网络通知及通道状态校验。 */
static void testSessionCheck(void) {
    ModemComponent m;
    readyMl307c(&m);
    Modem_Component_RequestSessionCheck(&m); Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_STATE && strstr(last_command,"AT+DTUSTATE=1"));
    feed("+DTUSTATE:1,1\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_READY && !m.session_check);
    feed("+NET: \"ERROR\"\r\n"); Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_STATE);
    feed("+DTUSTATE:1,0\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_FAILED);
    readyMl307c(&m); Modem_Component_RequestSessionCheck(&m); Modem_Component_Process(&m);
    feed("+DTUSTATE:2,1\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_FAILED);
    readyMl307c(&m); Modem_Component_RequestSessionCheck(&m); Modem_Component_Process(&m);
    feed("+DTUSTATE:1,-1\r\nOK\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_FAILED);
    readyMl307c(&m);
    feed("+MQTT-CONNECT:2,\"broker.test\",1883\r\n"); Modem_Component_Process(&m);
    CHECK(!m.session_check && m.runtime_op==MODEM_RUNTIME_NONE);
    feed("+MQTT-CONNECT:1,\"broker.test\",1883\r\n"); Modem_Component_Process(&m);
    CHECK(m.runtime_op==MODEM_RUNTIME_STATE);
    clock_ms+=MODEM_COMPONENT_TIMEOUT_MS; Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_FAILED);
    readyMl307c(&m); feed("+VERSION: \"ML307C-GC-RTU-2.1.40\"\r\n"); Modem_Component_Process(&m);
    CHECK(m.state==MODEM_COMPONENT_FAILED);
    Modem_Component_RequestSessionCheck(&m); CHECK(!m.session_check);
    puts("PASS ML307C session poll, NET/version notices, channel isolation, and query timeout");
}
#else
#error "workflow_test supports MN316 or ML307C"
#endif
/** @brief 订阅集合：`command` 必须在；开了「只订 command」开关时其余下行主题不分配订阅序号。
 *  对应 2026-10-14 的用户决定（现场订到第 2 条就被 broker 掐断，见改动日志 `#138`）。 */
static void testSubscribeSet(void) {
    ModemComponent m; ModemConfig cfg={0};
    unsigned idx, subscribed = 0U, published=0U;
    cfg.product_id="test-product"; cfg.device_id="test-device";
    Modem_Component_Init(&m,&mp,&cfg); buildTopics(&m);
    for (idx=0U; idx<(unsigned)MODEM_TOPIC_COUNT; ++idx) {
        if(m.topic[idx].publish_id) {
            ++published;
#if MODEM_COMPONENT_TOPIC_PUBLISH_COMMAND_ONLY != 0U
            CHECK(idx==MODEM_TOPIC_REPORT || idx==MODEM_TOPIC_COMMAND_REPLY);
#endif
        }
        if (m.topic[idx].subscribe_id != 0U) {
            ++subscribed;
#if (MODEM_COMPONENT_TOPIC_SUBSCRIBE_COMMAND_ONLY != 0U)
            CHECK(idx==(unsigned)MODEM_TOPIC_COMMAND);
#endif
        }
    }
    CHECK(subscribed>=1U);
    CHECK(m.topic[MODEM_TOPIC_REPORT].publish_id==1U && m.topic[MODEM_TOPIC_COMMAND_REPLY].publish_id==5U);
#if MODEM_COMPONENT_TOPIC_PUBLISH_COMMAND_ONLY != 0U
    CHECK(published==2U);
#else
    CHECK(published==5U);
#endif
    CHECK(m.topic[MODEM_TOPIC_COMMAND].registered && m.topic[MODEM_TOPIC_COMMAND].subscribe_id!=0U);
    CHECK(strstr(m.topic[MODEM_TOPIC_COMMAND].name,"/command")!=NULL);
#if (MODEM_COMPONENT_TOPIC_SUBSCRIBE_COMMAND_ONLY != 0U)
    CHECK(subscribed==1U);
    puts("PASS subscribe set reduced to the command topic only (others keep subscribe_id 0)");
#else
    puts("PASS command topic is subscribed (command-only switch is off)");
#endif
}
/** @brief 真实Modem历史编排：先存后发，成功自动推进、失败保留、积压每60秒一条。 */
static void testHistoryWorkflow(void) {
    ModemHistory h; ModemComponent m; ModemConfig cfg={0}; HistoryHeadEvt head={0}; ModemMeasurementEvt sample={0};
    char frozen[MODEM_COMPONENT_PAYLOAD_MAX]; uint64_t sample_time=1791865200123ULL;
    cfg.product_id="test-product"; cfg.device_id="test-device";
    Modem_Component_Init(&m,&mp,&cfg); finishPlan(&m); m.cell_requested=false; m.signal_requested=false;
    App_ModemHistory_Init(&h); head.ready=true; App_ModemHistory_Head(&h,&head,0);
    sample.timestamp_ms=sample_time; sample.time_valid=sample.valid=sample.battery_valid=true;
    sample.mode=3; sample.angle_x_cdeg=-3; sample.temperature_cC=2440; sample.battery_mV=3993; sample.acc_mg[2]=991;
    m.data.signal_quality=24; strcpy(m.data.tac,"146c"); strcpy(m.data.cell_id,"250ba81");
    CHECK(App_ModemHistory_Capture(&h,&sample,&m,15U)); CHECK(!App_ModemHistory_Capture(&h,&sample,&m,2U));
    history_accept=false; App_ModemHistory_Process(&h,&m,0); CHECK(!h.append_sent && !m.report_requested);
    history_accept=true; App_ModemHistory_Process(&h,&m,1); CHECK(h.append_sent && h.save_pending && !m.report_requested && submitted_count==1U);
    head.record=submitted_record; head.saved_token=head.record.sequence; head.record.sequence=42U; head.available=true;
    App_ModemHistory_Head(&h,&head,2); CHECK(!h.save_pending && h.available);
    m.data.signal_quality=99; App_ModemHistory_Process(&h,&m,2);
    CHECK(m.report_requested && m.report_frozen && !m.signal_requested);
    CHECK(strstr(m.report_payload,"\"timestamp\":1791865200123") && strstr(m.report_payload,"\"recordId\":\"42\""));
    CHECK(strstr(m.report_payload,"\"signal_quality\":24") && m.data.signal_quality==99 && m.data.timestamp_ms==0U);
    strcpy(frozen,m.report_payload); m.report_requested=false; App_ModemHistory_Published(&h,false,10);
    App_ModemHistory_Process(&h,&m,10009); CHECK(!m.report_requested && h.available);
    App_ModemHistory_Process(&h,&m,10010); CHECK(m.report_requested && strcmp(frozen,m.report_payload)==0);
    m.report_requested=false; App_ModemHistory_Published(&h,true,10020);
    completion_accept=false; App_ModemHistory_Process(&h,&m,10020);
    CHECK(h.complete_sequence==42U && !h.completion_posted && !m.report_requested && completion_requests==0U);
    completion_accept=true; App_ModemHistory_Process(&h,&m,10021);
    CHECK(h.completion_posted && completion_requests==1U && completed_record==42U);
    App_ModemHistory_Process(&h,&m,20021); CHECK(!m.report_requested && completion_requests==1U);
    head.available=false; head.acknowledged=42U; App_ModemHistory_Head(&h,&head,20022);
    CHECK(!h.available && h.complete_sequence==0U);
    m.report_requested=false; m.state=MODEM_COMPONENT_FAILED; head.available=true; head.record.sequence=43U; head.backlog=true;
    App_ModemHistory_Head(&h,&head,70000); App_ModemHistory_Process(&h,&m,70000);
    m.state=MODEM_COMPONENT_READY; App_ModemHistory_ProcessGated(&h,&m,80000,false); CHECK(!m.report_requested);
    App_ModemHistory_Process(&h,&m,80001); CHECK(m.report_requested && strstr(m.report_payload,"\"recordId\":\"43\""));
    CHECK(strstr(m.report_payload,"1791865200123"));
    m.report_requested=false; App_ModemHistory_Published(&h,true,80002); App_ModemHistory_Process(&h,&m,80002);
    CHECK(completed_record==43U && completion_requests==2U);
    head.acknowledged=43U; head.record.sequence=44U; App_ModemHistory_Head(&h,&head,80003);
    App_ModemHistory_Process(&h,&m,90001); CHECK(!m.report_requested);
    App_ModemHistory_Process(&h,&m,90002); CHECK(m.report_requested && strstr(m.report_payload,"\"recordId\":\"44\""));
    m.report_requested=false; App_ModemHistory_Published(&h,true,90003); App_ModemHistory_Process(&h,&m,90003);
    CHECK(completed_record==44U && completion_requests==3U);
    head.available=false; head.backlog=false; head.acknowledged=44U; App_ModemHistory_Head(&h,&head,200004);
    App_ModemHistory_Process(&h,&m,260004); CHECK(!m.report_requested);
    head.available=true; head.record.sequence=45U; head.record.timestamp_ms=sample_time+600000U;
    App_ModemHistory_Head(&h,&head,800004); App_ModemHistory_Process(&h,&m,800004);
    CHECK(m.report_requested && strstr(m.report_payload,"\"recordId\":\"45\"") && strstr(m.report_payload,"1791865800123"));
    puts("PASS immediate first FIFO, gated send, store-before-send, failure retention, durable removal and subsequent 10-second replay");
    m.report_requested=false; m.runtime_op=MODEM_RUNTIME_NONE;
    m.data.record_id=UINT64_MAX; m.data.timestamp_ms=APP_CFG_TIME_MAX_MS-1U;
    m.data.location_valid=true; m.data.lon_e6=-180000000; m.data.lat_e6=-90000000;
    strcpy(m.data.tac,"FFFFFFFF"); strcpy(m.data.cell_id,"FFFFFFFF");
    m.data.acc_mg[0]=-10922; m.data.acc_mg[1]=-10922; m.data.acc_mg[2]=-10922;
    m.data.angle_x_cdeg=m.data.angle_y_cdeg=m.data.angle_z_cdeg=-18000;
    m.data.temperature_cC=-32768; m.data.battery_mV=65535; m.data.battery_valid=true;
    cfg.device_id="12345678901234567890123";
    CHECK(Modem_Component_SetReportMask(&m,15U) && Modem_Component_RequestStoredReport(&m));
    Modem_Component_Process(&m); CHECK(m.runtime_op==MODEM_RUNTIME_REPORT && strlen(last_command)<APP_CFG_MODEM_TX_RING_SIZE);
    CHECK(strstr(m.report_payload,"18446744073709551615"));
    CHECK(!strstr(m.report_payload,"location_lon") && !strstr(m.report_payload,"location_lat"));
    CHECK(strstr(m.report_payload,"cell_tac") && strstr(m.report_payload,"cell_id"));
    puts("PASS full-field maximum-size timestamp/recordId JSON fits backend command and UART queue");
}
/** @brief 真实AT引擎/后端取时，拒绝假成功且不破坏MQTT会话。 */
static void testNetworkTime(void) {
    ModemComponent m; bool success; uint64_t utc=123U; ModemConfig cfg={0};
    cfg.product_id="test-product"; cfg.device_id="test-device";
    clock_ms=0U; port_status=0U; input_size=0U; Modem_Component_Init(&m,&mp,&cfg); finishPlan(&m); m.cell_requested=false;
#if MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C
    { char const *bad[]={"OK\r\n","+UTC: \"-1\"\r\nOK\r\n","+UTC: \"1754463532.1\"\r\nOK\r\n",
        "+UTC: \"1754463532000\"\r\nOK\r\n","+UTC: \"4294967296\"\r\nOK\r\n",
        "+UTC: \"1754463532\"junk\r\nOK\r\n","+UTC: \"1754463532\"\r\n+UTC: \"1754463532\"\r\nOK\r\n","ERROR\r\n"}; unsigned i;
      CHECK(Modem_Component_RequestTime(&m) && !Modem_Component_RequestTime(&m));
      port_status=MODEM_PORT_BUSY; Modem_Component_Process(&m); CHECK(m.time_requested && m.runtime_op==MODEM_RUNTIME_NONE);
      port_status=MODEM_PORT_OK; Modem_Component_Process(&m); CHECK(strcmp(last_command,"AT+UTC\r\n")==0);
      feed("+UTC: \"175446"); Modem_Component_Process(&m); CHECK(!m.time_result_available);
      clock_ms=20U; feed("3532\"\r\n"); Modem_Component_Process(&m); CHECK(!m.time_result_available);
      feed("NOTOK\r\n"); Modem_Component_Process(&m); CHECK(!m.time_result_available);
      clock_ms=100U; feed("OK\r\n"); Modem_Component_Process(&m);
      clock_ms=150U; CHECK(Modem_Component_TakeTimeResult(&m,&success,&utc) && success && utc==1754463532130ULL);
      CHECK(!Modem_Component_TakeTimeResult(&m,&success,&utc));
      for(i=0U;i<sizeof(bad)/sizeof(bad[0]);++i) {
          CHECK(Modem_Component_RequestTime(&m)); Modem_Component_Process(&m); feed(bad[i]); Modem_Component_Process(&m);
          utc=123U; CHECK(Modem_Component_TakeTimeResult(&m,&success,&utc) && !success && utc==123U && Modem_Component_IsReady(&m));
      }
      CHECK(Modem_Component_RequestTime(&m)); Modem_Component_Process(&m); clock_ms+=MODEM_COMPONENT_TIMEOUT_MS;
      Modem_Component_Process(&m); CHECK(Modem_Component_TakeTimeResult(&m,&success,&utc) && !success && Modem_Component_IsReady(&m));
      port_status=MODEM_PORT_ERROR; CHECK(Modem_Component_RequestTime(&m)); Modem_Component_Process(&m);
      CHECK(Modem_Component_TakeTimeResult(&m,&success,&utc) && !success && Modem_Component_IsReady(&m)); port_status=MODEM_PORT_OK;
    }
    puts("PASS actual UTC query: fragmented seconds, final OK, elapsed compensation, malformed/duplicate/range input and nonfatal failures");
    { ModemClock c; unsigned before;
      clock_ms=0U; rtc_sets=0U; rtc_valid=false; rtc_accept=true;
      App_ModemClock_Init(&c); App_ModemClock_Process(&c,&m,clock_ms);
      CHECK(c.status==MODEM_CLOCK_PENDING && m.time_requested);
      Modem_Component_Process(&m); feed("+UTC: \"1754463532\"\r\nOK\r\n"); Modem_Component_Process(&m);
      App_ModemClock_Process(&c,&m,clock_ms); CHECK(rtc_sets==1U && c.status==MODEM_CLOCK_PENDING);
      App_ModemClock_Process(&c,&m,clock_ms); CHECK(c.status==MODEM_CLOCK_SUCCESS && !c.automatic);
      clock_ms+=60000U; App_ModemClock_Process(&c,&m,clock_ms); CHECK(!m.time_requested && rtc_sets==1U);
      CHECK(App_ModemClock_Request(&c,&m) && !App_ModemClock_Request(&c,&m));
      Modem_Component_Process(&m); feed("+UTC: \"0\"\r\nOK\r\n"); Modem_Component_Process(&m);
      App_ModemClock_Process(&c,&m,clock_ms); CHECK(c.status==MODEM_CLOCK_FAILED && rtc_sets==1U && rtc_valid);
      CHECK(App_ModemClock_Request(&c,&m)); Modem_Component_Process(&m);
      feed("+UTC: \"4102444800\"\r\nOK\r\n"); Modem_Component_Process(&m); App_ModemClock_Process(&c,&m,clock_ms);
      CHECK(c.status==MODEM_CLOCK_FAILED && rtc_sets==1U);
      rtc_accept=false; CHECK(App_ModemClock_Request(&c,&m)); Modem_Component_Process(&m);
      feed("+UTC: \"1754463532\"\r\nOK\r\n"); Modem_Component_Process(&m); App_ModemClock_Process(&c,&m,clock_ms);
      CHECK(c.status==MODEM_CLOCK_PENDING && rtc_sets==1U); clock_ms+=APP_CFG_RTC_SET_TIMEOUT_MS;
      App_ModemClock_Process(&c,&m,clock_ms); CHECK(c.status==MODEM_CLOCK_FAILED && rtc_sets==1U); rtc_accept=true;
      App_ModemClock_Init(&c); App_ModemClock_Process(&c,&m,clock_ms); Modem_Component_Process(&m);
      feed("ERROR\r\n"); Modem_Component_Process(&m); App_ModemClock_Process(&c,&m,clock_ms);
      CHECK(c.status==MODEM_CLOCK_FAILED && c.automatic); before=(unsigned)writes;
      clock_ms+=APP_CFG_MODEM_TIME_RETRY_MS-1U; App_ModemClock_Process(&c,&m,clock_ms); CHECK(writes==before && !m.time_requested);
      ++clock_ms; App_ModemClock_Process(&c,&m,clock_ms); CHECK(c.status==MODEM_CLOCK_PENDING && m.time_requested);
      Modem_Component_Start(&m); App_ModemClock_Process(&c,&m,clock_ms); CHECK(c.status==MODEM_CLOCK_FAILED && rtc_sets==1U);
    }
    puts("PASS RTC orchestration: first-online auto, explicit retrigger, old-time preservation, range/busy/timeout and 30-second retry");
#else
    CHECK(!Modem_Component_RequestTime(&m) && !Modem_Component_TakeTimeResult(&m,&success,&utc));
    puts("PASS unsupported backend rejects UTC request without sending or changing runtime state");
#endif
}
#if MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C
/** @brief 从真实UART字节到日志验证定位失败分类、原始行及旧坐标保留。 */
static void testLocationDiagnostics(void) {
    ModemComponent m; unsigned i;
    struct { char const *reply; char const *detail; } const bad[]={
        {"+LBS:\r\n","longitude-field"},
        {"+LBS: \"\",\"31.943966\"\r\n","longitude-field"},
        {"+LBS: \"119.948620\"\r\n","latitude-field"},
        {"+LBS: \"bad\",\"31.943966\"\r\n","longitude-format"},
        {"+LBS: \"119.948620\",\"bad\"\r\n","latitude-format"},
        {"+LBS: \"181\",\"31.943966\"\r\n","longitude-range"},
        {"+LBS: \"119.948620\",\"91\"\r\n","latitude-range"}
    };
    for(i=0U;i<sizeof(bad)/sizeof(bad[0]);++i) {
        readyMl307c(&m); m.data.lon_e6=111000000; m.data.lat_e6=22000000; m.data.location_valid=true; location_diags=0U;
        Modem_Component_RequestLocation(&m); Modem_Component_Process(&m); CHECK(strcmp(last_command,"AT+LBS\r\n")==0);
        feed(bad[i].reply); Modem_Component_Process(&m);
        CHECK(location_diags==1U && strstr(location_diag,bad[i].detail) && strstr(location_diag,"rx_bytes=") && strstr(location_diag,"+LBS:"));
        CHECK(m.data.lon_e6==111000000 && m.data.lat_e6==22000000 && m.data.location_valid && Modem_Component_IsReady(&m));
    }
    readyMl307c(&m); location_diags=0U;
    Modem_Component_RequestLocation(&m); Modem_Component_Process(&m); feed("+CME ERROR: 130\r\n"); Modem_Component_Process(&m);
    CHECK(location_diags==1U && strstr(location_diag,"at-error") && strstr(location_diag,"+CME ERROR: 130") && Modem_Component_IsReady(&m));
    Modem_Component_RequestLocation(&m); Modem_Component_Process(&m); clock_ms+=MODEM_COMPONENT_CONFIG_TIMEOUT_MS; Modem_Component_Process(&m);
    CHECK(strstr(location_diag,"at-timeout") && strstr(location_diag,"rx_bytes=0") && Modem_Component_IsReady(&m));
    Modem_Component_RequestLocation(&m); Modem_Component_Process(&m);
    strcpy(m.response,"AT+MQTTCFG=private-user,private-password\nOK\n"); m.response_len=(uint16_t)strlen(m.response);
    finishRuntime(&m,MODEM_AT_DONE);
    CHECK(strstr(location_diag,"missing-lbs") && !strstr(location_diag,"private-user") && !strstr(location_diag,"private-password"));
    { char raw[160]; memset(raw,'A',sizeof(raw)); strcpy(raw,"+LBS: \""); memset(raw+7,'A',100U); strcpy(raw+107,"\",\"31\"\r\n");
      Modem_Component_RequestLocation(&m); Modem_Component_Process(&m); feed(raw); while(input_size) { Modem_Component_Process(&m); }
      CHECK(strstr(location_diag,"longitude-field") && strstr(location_diag,"...") && strlen(location_diag)<MODEM_DIAG_LINE_MAX); }
    location_diags=0U; Modem_Component_RequestLocation(&m); Modem_Component_Process(&m);
    feed("+LBS: \"119.948620\",\"31.943966\"\r\n"); Modem_Component_Process(&m);
    CHECK(location_diags==0U && m.data.location_valid && m.data.lon_e6==119948620 && m.data.lat_e6==31943966 && !m.location_parse_reason);
    puts("PASS detailed LBS diagnostics: seven parse cases, CME/timeout, bounded raw line, credential exclusion and old-coordinate retention");
}
#endif
#include "modem_startup_verify_test.c"
#include "modem_publish_routes_test.c"
int main(void) {
    testCycle(); testBle(); testUnifiedPeriod(); testReportMask(); testModem(); testSessionCheck(); testSubscribeSet(); testHistoryWorkflow();
#if MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C
    testStartupVerify();
    testPublishRoutes();
#endif
    testNetworkTime();
#if (MODEM_COMPONENT_BACKEND == MODEM_BACKEND_ML307C)
    testLocationDiagnostics();
    puts("workflow tests: 19 groups passed (ML307C)");
#else
    puts("workflow tests: 15 groups passed (MN316)");
#endif
    return 0;
}
