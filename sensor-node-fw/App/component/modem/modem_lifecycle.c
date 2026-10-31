/* Component层：计划关电的有限收尾与会话撤销；纯C/Port，适用所有模组后端。 */
#include "modem_component.h"
void Modem_Component_SetDraining(ModemComponent *c,bool draining) {
    c->draining=draining;
    if(draining) {
        c->signal_requested=false; c->cell_requested=false; c->location_requested=false;
        c->session_check=false;
    }
}
bool Modem_Component_IsIdle(ModemComponent const *c) {
    return c->runtime_op==MODEM_RUNTIME_NONE && !c->time_requested && !c->report_requested && !c->reply_pending &&
        !c->downlink_pending && !c->urc_ready && c->urc_len==0U && c->line_len==0U && c->at.phase==MODEM_AT_IDLE;
}
void Modem_Component_Stop(ModemComponent *c) {
    if(c->report_requested || c->runtime_op==MODEM_RUNTIME_REPORT) {
        c->report_success=false; c->report_result_available=true;
    }
    if(c->time_requested || c->runtime_op==MODEM_RUNTIME_TIME) {
        c->time_success=false; c->time_result_available=true;
    }
    c->state=MODEM_COMPONENT_IDLE; ModemAt_Reset(&c->at);
    c->runtime_op=MODEM_RUNTIME_NONE; c->reply_pending=c->downlink_pending=false;
    c->report_requested=c->report_frozen=false;
    c->signal_requested=c->cell_requested=c->location_requested=c->time_requested=c->session_check=false;
    c->line_len=c->urc_len=0U; c->line_overflow=c->urc_ready=false;
    c->response_len=0U; c->draining=false;
    c->startup_check=c->startup_response_overflow=false;
    c->publish_prune_mask=0U;
}
