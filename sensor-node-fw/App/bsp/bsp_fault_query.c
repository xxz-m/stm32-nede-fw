/* BSP层：正常上下文的只读故障格式化；STM32F103/QV，禁止异常中调用。 */
#include "bsp_fault_internal.h"
#include "bsp.h"
#include <stdio.h>
bool BSP_faultQuery(unsigned page,char *out,size_t cap) {
    BspFaultRecord r; int n;
    if(!BSP_faultRead(&r,false)) { n=snprintf(out,cap,"+FAULT:EMPTY\r\nOK\r\n"); }
    else switch(page) {
        case 0: n=snprintf(out,cap,"+FAULT:%lu,reason=%lu,flags=%lu,uptime=%lu,owner=%lu,sig=%lu,stage=%lu,overwritten=%lu\r\nOK\r\n",(unsigned long)r.sequence,(unsigned long)r.reason,(unsigned long)r.flags,(unsigned long)r.uptime,(unsigned long)r.owner,(unsigned long)r.signal,(unsigned long)r.stage,(unsigned long)BSP_faultRetained.state.overwritten); break;
        case 1: n=snprintf(out,cap,"+FAULT:pc=%08lX,lr=%08lX,sp=%08lX,exc=%08lX,cfsr=%08lX,hfsr=%08lX,dfsr=%08lX,afsr=%08lX\r\nOK\r\n",(unsigned long)r.pc,(unsigned long)r.lr,(unsigned long)r.sp,(unsigned long)r.exc_return,(unsigned long)r.cfsr,(unsigned long)r.hfsr,(unsigned long)r.dfsr,(unsigned long)r.afsr); break;
        case 2: n=snprintf(out,cap,"+FAULT:bfar=%08lX,mmfar=%08lX,reset=%08lX,module=%.23s,line=%lu,record=%lu:%lu\r\nOK\r\n",(unsigned long)r.bfar,(unsigned long)r.mmfar,(unsigned long)r.reset,r.module,(unsigned long)r.line,(unsigned long)r.sequence_hi,(unsigned long)r.sequence_lo); break;
        case 3: n=snprintf(out,cap,"+FAULT:build=%.31s,r0=%08lX,r1=%08lX,r2=%08lX,r3=%08lX,r12=%08lX,xpsr=%08lX\r\nOK\r\n",r.build,(unsigned long)r.registers[0],(unsigned long)r.registers[1],(unsigned long)r.registers[2],(unsigned long)r.registers[3],(unsigned long)r.registers[4],(unsigned long)r.registers[7]); break;
        default: return false;
    }
    return n>=0 && (size_t)n<cap;
}
void BSP_faultPrintBoot(void) {
    char line[192]; unsigned i;
    for(i=0U;i<4U;++i) { if(BSP_faultQuery(i,line,sizeof(line))) { BSP_print(line); } }
}
