/* 主机验证实际AO_Ble、广播协议与电源编排；BSP替身不证明电气功耗。 */
#define main workflowRegressionMain
#include "workflow_test.c"
#undef main
#include "../../app/ble.c"
static bool powered,uart_idle=true,config_resolved=true;
static unsigned ons,offs,first_samples;
#if APP_CFG_STOP_ENABLE != 0U
static QActive testSystem;
QActive * const AO_System=&testSystem;
static AppPowerVoteEvt lastVote;
static union { uint64_t align; uint8_t bytes[64]; } eventBlock;
void BSP_powerCancel(void) {}
void *testEventAllocate(size_t size,QSignal sig) {
    QEvt *e=(QEvt *)eventBlock.bytes; CHECK(size<=sizeof(eventBlock)); memset(e,0,size); e->sig=sig; return e;
}
bool testEventPost(QActive *ao,QEvt const *e) {
    CHECK(ao==AO_System);
    if(e->sig==SYS_POWER_VOTE_SIG) { lastVote=*(AppPowerVoteEvt const *)e; } return true;
}
static void checkSleep(bool expected) {
    AppPowerRequestEvt e={{SYS_POWER_PREPARE_SIG,0U,0U},5U};
    (void)active(&l_ble,&e.super); CHECK(lastVote.epoch==5U && lastVote.ready==expected);
    CHECK((l_ble.processEvt.ctr==0U)==expected);
}
#else
#define checkSleep(expected) ((void)0)
#endif
void SVC_Log_Write(char const *text) { (void)text; }
void BSP_systemReset(void) { CHECK(false); }
bool App_Store_ConfigResolved(void) { return config_resolved; }
bool Modem_RequestReport(void) { ++first_samples; return true; }
void BSP_bleUartInit(BlePort *port,bsp_uart_id_t id) {
    CHECK(id==BSP_UART_2); *port=bp; powered=true; ++ons; input_size=0U;
}
bool BSP_bleUartIdle(void) { return uart_idle && input_size==0U; }
bool BSP_bleTryPowerOff(bool force) {
    if(!force && !BSP_bleUartIdle()) { return false; }
    powered=false; ++offs; input_size=0U; return true;
}
uint32_t BSP_bleUartRxCount(void) { return 0U; }
uint32_t BSP_bleUartTxCount(void) { return 0U; }
uint32_t BSP_bleUartOverflow(void) { return 0U; }
uint32_t BSP_bleUartErrorCount(void) { return 0U; }
static void event(unsigned sig) { QEvt e={(QSignal)sig,0U,0U}; (void)active(&l_ble,&e); }
static void bleTick(void) { clock_ms+=APP_CFG_BLE_PROCESS_PERIOD_MS; event(BLE_PROCESS_SIG); }
static void advance(uint32_t ms) {
    uint32_t start=clock_ms; while((uint32_t)(clock_ms-start)<ms) { bleTick(); }
}
static void boot(void) {
    memset(&l_ble,0,sizeof(l_ble)); clock_ms=0U; input_size=0U; writes=0U; port_status=0U;
    config_resolved=uart_idle=true; Ble_ctor(); Ble_start();
    CHECK(!powered && !l_ble.power.on && l_ble.component.state==BLE_COMPONENT_STOPPED);
    checkSleep(true);
}
/** @brief 逐条响应真实配置命令；固定MAC响应供后端解析。 */
static void configure(void) {
    unsigned i;
    for(i=0;i<300U && !l_ble.runtime.window_counting;++i) {
        BleComponent *c=&l_ble.component;
        if(c->command_pending || c->advert_pending) {
            if(c->backend_step==15U) { feed("+MAC:11:22:33:44:55:66\r\n"); }
            else { feed("+OK\r\n"); }
        }
        bleTick();
    }
    CHECK(l_ble.component.state==BLE_COMPONENT_READY && l_ble.component.advert_enabled);
    CHECK(l_ble.runtime.window_counting && powered);
}
int main(void) {
    unsigned base; uint32_t start;
    CHECK(workflowRegressionMain()==0); boot(); base=ons; advance(1000U); CHECK(ons==base && !powered);
    event(SYS_BLE_ADVERT_REQUEST_SIG); CHECK(powered && ons==base+1U); configure();
    start=l_ble.runtime.window_started_ms; CHECK(start>APP_CFG_BLE_STARTUP_DELAY_MS);
    clock_ms=start+119900U; bleTick(); CHECK(!l_ble.runtime.window_open && powered);
    bleTick(); CHECK(l_ble.component.advert_pending);
    feed("+OK\r\n"); bleTick(); CHECK(!powered && !l_ble.power.on);
    puts("PASS cold idle off, actual configuration, full 120s after advertising ACK and clean power off");
    event(SYS_BLE_ADVERT_REQUEST_SIG); configure(); base=ons;
    advance(100000U); event(SYS_BLE_ADVERT_REQUEST_SIG); CHECK(ons==base);
    l_ble.component.connected=l_ble.component.authenticated=true; bleTick(); CHECK(first_samples==1U);
    checkSleep(false);
    advance(120100U); CHECK(powered && !l_ble.runtime.window_open && l_ble.component.connected);
    feed("+DISCONNECT-0\r\n"); bleTick(); feed("+OK\r\n"); bleTick(); CHECK(!powered);
    checkSleep(true);
    puts("PASS repeated button reuses power, first sample, connected window expiry and disconnect shutdown");
    event(SYS_BLE_ADVERT_REQUEST_SIG); configure();
    l_ble.runtime.window_open=false; uart_idle=false; bleTick(); CHECK(powered);
    advance(APP_CFG_BLE_POWER_DRAIN_MS+100U); CHECK(!powered); uart_idle=true;
    event(SYS_BLE_ADVERT_REQUEST_SIG); advance(APP_CFG_BLE_POWER_START_TIMEOUT_MS+3000U); CHECK(!powered);
    puts("PASS bounded UART drain and absent-module startup failure; later button can wake again");
    boot(); config_resolved=false; event(SYS_BLE_ADVERT_REQUEST_SIG);
    advance(APP_CFG_BLE_POWER_START_TIMEOUT_MS+APP_CFG_BLE_POWER_DRAIN_MS+200U); CHECK(!powered);
    puts("PASS unresolved configuration also has bounded powered duration");
    puts("ble power tests: 4 groups passed"); return 0;
}
