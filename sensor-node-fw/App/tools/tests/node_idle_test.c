/* 主机验证层：实际Node AT行处理与睡眠准备；STM32F103/QV，UART发送边界模型。 */
#include "bsp.h"
#include "app_command.h"
#include "app_register.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"NODE STOP FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static uint8_t input[128]; static unsigned used,position,replies;
static uint32_t now;
static bool tx_idle=true;
void BSP_uartRxPut(uint8_t b) { CHECK(used<sizeof(input)); input[used++]=b; }
bool BSP_uartRxGet(uint8_t *b) { if(position==used) { position=used=0U; return false; } *b=input[position++]; return true; }
#include "../../app/node.c"
static QActive testSystem;
QActive * const AO_System=&testSystem;
static AppPowerVoteEvt lastVote;
static union { uint64_t align; uint8_t bytes[64]; } block;
uint32_t BSP_uptimeMs(void) { return now; }
bool BSP_uartIdle(void) { return tx_idle && used==0U; }
void BSP_powerCancel(void) {}
void BSP_print(char const *text) { (void)text; }
void BSP_printU32(uint32_t v) { (void)v; }
void BSP_printLine(char const *text) { (void)text; }
void SVC_Log_Write(char const *text) { if(strstr(text,"OK")) { ++replies; tx_idle=false; } }
void SVC_Log_Printf(svc_log_lvl_t l,char const *s,...) { (void)l;(void)s; }
bool App_Register_Dispatch(AppCommandRequest const *r,AppRegisterSnapshot const *s,AppCommandResult *out) { (void)r;(void)s;(void)out;return false; }
bool App_Command_Dispatch(AppCommandRequest const *r,AppCommandResult *out) { (void)r; strcpy(out->raw,"OK\r\n"); return true; }
void *testEventAllocate(size_t size,QSignal sig) {
    QEvt *e=(QEvt *)block.bytes; CHECK(size<=sizeof(block)); memset(e,0,size); e->sig=sig; return e;
}
bool testEventPost(QActive *ao,QEvt const *e) {
    if(ao==AO_System && e->sig==SYS_POWER_VOTE_SIG) { lastVote=*(AppPowerVoteEvt const *)e; } return true;
}
static void receive(char const *s) {
    QEvt e={NODE_RX_BYTE_SIG,0U,0U}; while(*s) { BSP_uartRxPut((uint8_t)*s++); }
    (void)Node_state_Active(&l_node,&e);
}
int main(void) {
    AppPowerRequestEvt prep={{SYS_POWER_PREPARE_SIG,0U,0U},12U};
    Node_ctor(); now=120000U; receive("AT+"); CHECK(l_node.lineLen==3U);
    (void)Node_state_Active(&l_node,&prep.super); CHECK(!lastVote.ready && l_node.lineLen==3U);
    now+=100U; (void)Node_state_Active(&l_node,&prep.super); CHECK(lastVote.ready && !l_node.lineLen);
    receive("AT\r\n"); CHECK(replies==1U && !l_node.lineLen);
    now+=100U; (void)Node_state_Active(&l_node,&prep.super); CHECK(!lastVote.ready);
    tx_idle=true; (void)Node_state_Active(&l_node,&prep.super); CHECK(lastVote.ready);
    puts("PASS actual Node: recent-input veto, expired-window partial line cleared, complete AT response drains before sleep");
    puts("Node idle tests: 1 group passed"); return 0;
}
