/* 主机验证真实诊断组包/发送终态，复用ML307C串口模型，不冒充平台ACK。 */
#define main previousWorkflowMain
#include "workflow_test.c"
#undef main
#include "modem_fault.h"
static BspFaultRecord fault_record;
static bool fault_pending;
static unsigned fault_reports;
bool BSP_faultRead(BspFaultRecord *out,bool pending) { (void)pending;if(!fault_pending) { return false; }*out=fault_record;return true; }
void BSP_faultReported(uint32_t seq) { CHECK(seq==fault_record.sequence);++fault_reports;fault_pending=false; }
void BSP_faultCheckpoint(uint32_t owner,uint32_t signal,uint32_t stage,uint64_t seq) { (void)owner;(void)signal;(void)stage;(void)seq; }
int main(void) {
    ModemComponent m;ModemConfig cfg;char device[32];uint32_t attempted=0U;bool ok;
    readyMl307c(&m);cfg=*m.config;memset(device,'D',31U);device[31]='\0';cfg.device_id=device;m.config=&cfg;memset(&fault_record,0xFF,sizeof(fault_record));fault_record.sequence=0xFFFFFFFFU;
    memset(fault_record.module,'A',sizeof(fault_record.module));fault_record.module[23]='\0';
    memset(fault_record.build,'a',sizeof(fault_record.build));fault_record.build[31]='\0';fault_pending=true;rtc_valid=false;
    App_ModemFault_Try(&m,&attempted);CHECK(attempted==fault_record.sequence && m.report_requested);
    CHECK(strstr(m.report_payload,"\"type\":\"fault\"") && !strstr(m.report_payload,"timestamp") && !strstr(m.report_payload,"properties") && !strstr(m.report_payload,"recordId"));
    Modem_Component_Process(&m);feed("+SENDR:0\r\nOK\r\n");Modem_Component_Process(&m);
    CHECK(!Modem_Component_TakeReportResult(&m,&ok));App_ModemFault_Consume(&m,attempted);CHECK(fault_reports==1U && !fault_pending);
    fault_pending=true;App_ModemFault_Try(&m,&attempted);CHECK(!m.report_requested);
    attempted=0U;rtc_valid=true;App_ModemFault_Try(&m,&attempted);CHECK(strstr(m.report_payload,"timestamp"));
    Modem_Component_Stop(&m);App_ModemFault_Consume(&m,attempted);CHECK(fault_pending && fault_reports==1U);
    puts("PASS real diagnostic JSON maximum fields, no fake UTC/measurement record, one request per round, isolated result and retained cancellation");return 0;
}
