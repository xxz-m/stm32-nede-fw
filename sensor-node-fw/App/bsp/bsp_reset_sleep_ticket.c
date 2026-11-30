/* BSP层：休眠票固定布局/CRC校验，纯C，可由主机验证；STM32F103。 */
#include "bsp_reset_sleep_internal.h"
#include <stddef.h>
#define RESET_SLEEP_MAGIC 0x53504C32UL
_Static_assert(sizeof(BspResetSleepTicket)==80U,"backup ticket must fit 40 registers");
static uint32_t checksum(BspResetSleepTicket const *t) {
    uint8_t const *p=(uint8_t const *)t;uint32_t crc=0xFFFFFFFFUL;size_t i;unsigned b;
    for(i=0U;i<offsetof(BspResetSleepTicket,crc);++i) {
        crc^=p[i];for(b=0U;b<8U;++b) { crc=(crc>>1U)^(0xEDB88320UL&(0U-(crc&1U))); }
    }
    return ~crc;
}
void BSP_resetTicketSeal(BspResetSleepTicket *t) { t->magic=RESET_SLEEP_MAGIC;t->crc=checksum(t); }
bool BSP_resetTicketValid(BspResetSleepTicket const *t) {
    uint16_t const off_b=(1U<<1U)|(1U<<9U);
    return t->magic==RESET_SLEEP_MAGIC && (t->flags&~3U)==RESET_SLEEP_VERSION && t->crc==checksum(t) &&
        t->deadline>=t->started && t->deadline-t->started>=APP_CFG_STOP_MIN_MS &&
        t->deadline-t->started<=APP_CFG_RESET_SLEEP_MAX_MS && !(t->odr[1]&off_b) &&
        (t->odr[1]&(1U<<8U)) && !(t->odr[2]&(1U<<1U));
}
bool BSP_resetTicketTimeValid(BspResetSleepTicket const *t,uint64_t now) {
    /* 只接受同一RTC时间轴；过期很久的残票不能影响普通启动。 */
    return now>=t->started && now-t->started<=APP_CFG_RESET_SLEEP_MAX_MS+60000ULL;
}
