/* 主机验证层：真实Sensor AO与批采样；STM32F103/QV，器件边界由workflow模型替换。 */
#define main workflowRegressionMain
#define DRV_Sensor_SetAwake unusedModelAwake
#include "workflow_test.c"
#undef DRV_Sensor_SetAwake
#undef main
void DRV_Sensor_SetAwake(bool value);
#include "../../app/sensor.c"
static QActive testNode,testBleActor,testModemActor,testSystem;
QActive * const AO_Node=&testNode,*const AO_Ble=&testBleActor,*const AO_Modem=&testModemActor,*const AO_System=&testSystem;
static bool asleep;
static unsigned delivered;
static unsigned activityPosts;
static AppPowerVoteEvt lastVote;
static union { uint64_t align; uint8_t bytes[256]; } block;
void BSP_powerCancel(void) {}
void DRV_Sensor_SetAwake(bool value) { asleep=!value; }
bool DRV_Sensor_IsSleeping(void) { return asleep; }
drv_status_t DRV_Sensor_Init(void) { return DRV_OK; }
uint8_t DRV_Sensor_Mode(void) { return APP_CFG_SCL3300_MODE; }
drv_status_t DRV_Battery_Init(void) { return DRV_OK; }
bool App_Store_ConfigResolved(void) { return true; }
uint8_t App_MeasurementConfig_Mode(void) { return APP_CFG_SCL3300_MODE; }
uint16_t App_MeasurementConfig_ReportMask(void) { return 15U; }
void SVC_Log_Write(char const *text) { (void)text; }
void *testEventAllocate(size_t size,QSignal sig) {
    QEvt *e=(QEvt *)block.bytes; CHECK(size<=sizeof(block)); memset(e,0,size); e->sig=sig; return e;
}
bool testEventPost(QActive *ao,QEvt const *e) {
    if(ao==AO_System && e->sig==SYS_POWER_ACTIVITY_SIG) { ++activityPosts; }
    if(ao==AO_System && e->sig==SYS_POWER_VOTE_SIG) { lastVote=*(AppPowerVoteEvt const *)e; }
    if(ao==AO_Node && e->sig==SYS_NODE_MEASUREMENT_SIG) { CHECK(((NodeMeasurementEvt const *)e)->snapshot.valid); ++delivered; }
    return true;
}
static void processIdle(bool sampling) {
    QEvt e={SENSOR_PROCESS_SIG,0U,0U}; clock_ms+=20U;
    if(sampling) { (void)Sensor_state_Sampling(&l_sensor,&e); } else { (void)Sensor_state_Idle(&l_sensor,&e); }
}
int main(void) {
    QEvt entry={Q_ENTRY_SIG,0U,0U},sample={SYS_SENSOR_SAMPLE_CLOUD_SIG,0U,0U};
    QEvt empty={0U,0U,0U},init={Q_INIT_SIG,0U,0U};
    AppPowerRequestEvt prep={{SYS_POWER_PREPARE_SIG,0U,0U},9U}; unsigned budget;
    Sensor_ctor(); Sensor_start(); CHECK(l_sensor.processEvt.ctr && activityPosts==0U);
    (void)Sensor_state_Idle(&l_sensor,&prep.super); CHECK(!lastVote.ready);
    processIdle(false); CHECK(asleep && !l_sensor.processEvt.ctr);
    (void)Sensor_state_Idle(&l_sensor,&prep.super); CHECK(lastVote.ready && lastVote.epoch==9U);
    (void)Sensor_state_Sampling(&l_sensor,&entry);
    (void)Sensor_state_Sampling(&l_sensor,&sample); CHECK(l_sensor.processEvt.ctr && l_sensor.cycle.pending);
    { unsigned posts=activityPosts,ctr=l_sensor.processEvt.ctr;
      (void)Sensor_state_Sampling(&l_sensor,&empty); (void)Sensor_state_Sampling(&l_sensor,&init);
      CHECK(activityPosts==posts && l_sensor.processEvt.ctr==ctr && l_sensor.cycle.pending); }
    (void)Sensor_state_Sampling(&l_sensor,&prep.super); CHECK(!lastVote.ready && l_sensor.processEvt.ctr);
    for(budget=0;budget<1000U && !delivered;++budget) { processIdle(true); }
    CHECK(delivered==1U);
    for(budget=0;budget<100U && l_sensor.processEvt.ctr;++budget) { processIdle(true); }
    CHECK(!l_sensor.processEvt.ctr && asleep);
    (void)Sensor_state_Sampling(&l_sensor,&sample); CHECK(l_sensor.processEvt.ctr);
    puts("PASS STOP actual Sensor AO: init/sleep tail retained, pending sample veto, completed batch+sleep stop timer, new request restarts");
    puts("Sensor idle tests: 1 group passed"); return 0;
}
