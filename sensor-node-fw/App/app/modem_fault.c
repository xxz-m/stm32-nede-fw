/* App层：只利用已有联网窗口发送至properties/report，不占历史recordId。 */
#include "modem_fault.h"
#include "bsp.h"
#include "svc_log.h"
#include <stdio.h>
void App_ModemFault_Try(ModemComponent *c,uint32_t *attempted) {
    BspFaultRecord r; char json[768],timestamp[48]={0};uint64_t utc;int n;unsigned i;
    if(*attempted || !BSP_faultRead(&r,true) || !Modem_Component_IsIdle(c)) { return; }
    if(BSP_rtcNowMs(&utc)) { (void)snprintf(timestamp,sizeof(timestamp),",\"timestamp\":%llu",(unsigned long long)utc); }
    for(i=0U;i<sizeof(r.module)-1U && r.module[i];++i) {
        unsigned ch=(unsigned char)r.module[i];
        if(!((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='_'||ch=='-'||ch=='.')) { r.module[i]='_'; }
    }
    n=snprintf(json,sizeof(json),"{\"deviceId\":\"%s\",\"type\":\"fault\"%s,\"fault\":{\"id\":%lu,\"reason\":%lu,\"flags\":%lu,\"uptime\":%lu,\"owner\":%lu,\"signal\":%lu,\"stage\":%lu,\"pc\":\"%08lX\",\"lr\":\"%08lX\",\"sp\":\"%08lX\",\"exc\":\"%08lX\",\"cfsr\":\"%08lX\",\"hfsr\":\"%08lX\",\"dfsr\":\"%08lX\",\"afsr\":\"%08lX\",\"reset\":\"%08lX\",\"bfar\":\"%08lX\",\"mmfar\":\"%08lX\",\"record\":\"%llu\",\"module\":\"%.23s\",\"line\":%lu,\"build\":\"%.31s\",\"regs\":[%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu]}}",
        c->config->device_id,timestamp,(unsigned long)r.sequence,(unsigned long)r.reason,(unsigned long)r.flags,(unsigned long)r.uptime,(unsigned long)r.owner,(unsigned long)r.signal,(unsigned long)r.stage,
        (unsigned long)r.pc,(unsigned long)r.lr,(unsigned long)r.sp,(unsigned long)r.exc_return,(unsigned long)r.cfsr,(unsigned long)r.hfsr,(unsigned long)r.dfsr,(unsigned long)r.afsr,(unsigned long)r.reset,(unsigned long)r.bfar,(unsigned long)r.mmfar,
        (unsigned long long)(((uint64_t)r.sequence_hi<<32U)|r.sequence_lo),r.module,(unsigned long)r.line,r.build,
        (unsigned long)r.registers[0],(unsigned long)r.registers[1],(unsigned long)r.registers[2],(unsigned long)r.registers[3],(unsigned long)r.registers[4],(unsigned long)r.registers[5],(unsigned long)r.registers[6],(unsigned long)r.registers[7]);
    if(n>0 && (size_t)n<sizeof(json) && Modem_Component_RequestDiagnostic(c,json)) {
        *attempted=r.sequence;
        LOG_I("fault: diagnostic queued id=%lu reason=%lu owner=%lu stage=%lu",(unsigned long)r.sequence,(unsigned long)r.reason,(unsigned long)r.owner,(unsigned long)r.stage);
    }
}
void App_ModemFault_Consume(ModemComponent *c,uint32_t attempted) {
    bool success;
    if(!Modem_Component_TakeDiagnosticResult(c,&success)) { return; }
    if(success) { BSP_faultReported(attempted);LOG_I("fault: diagnostic sent id=%lu; local record cleared",(unsigned long)attempted); }
    else { LOG_W("fault: diagnostic retained id=%lu",(unsigned long)attempted); }
}
