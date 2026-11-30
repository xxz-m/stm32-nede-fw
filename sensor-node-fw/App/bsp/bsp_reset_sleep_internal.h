/* BSP内部：后备DR3..DR42共80字节，不占用RTC的DR1/DR2。 */
#ifndef BSP_RESET_SLEEP_INTERNAL_H
#define BSP_RESET_SLEEP_INTERNAL_H
#include "bsp_reset_sleep.h"
#include "app_config.h"
/* 版本2的期限采用LSI时间轴，旧LSE票不能用于本版的复位休眠。 */
enum { RESET_SLEEP_VERSION=0x0200U, RESET_SLEEP_REPORT=1U, RESET_SLEEP_SCHEDULE=2U };
typedef struct {
    uint32_t magic,flags;
    uint64_t started,deadline;
    uint32_t uptime,report_deadline,config[8];
    uint16_t odr[4];
    uint32_t slept,crc;
} BspResetSleepTicket;
void BSP_resetTicketSeal(BspResetSleepTicket *t);
bool BSP_resetTicketValid(BspResetSleepTicket const *t);
bool BSP_resetTicketTimeValid(BspResetSleepTicket const *t,uint64_t now);
void BSP_resetTicketLoad(BspResetSleepTicket *t);
void BSP_resetTicketSave(BspResetSleepTicket const *t);
void BSP_resetTicketClear(void);
void BSP_resetSleepSavePins(BspResetSleepTicket *t);
void BSP_resetSleepRestorePins(BspResetSleepTicket const *t);
bool BSP_resetSleepSoftwareWatchdog(void);
#endif
