/* Driver层：W25Q32JV B9/AB非阻塞事务，STM32F103共享SPI，内核无关。
 * 来源：Winbond W25Q32JV Power-down/Release章节；等待1ms覆盖tDP/tRES1。
 * 不以软件DONE代替物理BUSY；不在深睡态读状态，软件复位先AB恢复。 */
#include "drv_w25q32_power.h"
#include "drv_w25q32.h"
#include "bsp.h"
typedef enum { F_UP, F_WAKE_WAIT, F_AWAKE, F_CHECK, F_DOWN, F_SLEEP_WAIT, F_SLEEP, F_FAULT } PowerPhase;
static struct { PowerPhase phase; bool idle,pending; uint32_t since; } l_power;
void W25_Power_Init(void) {
    l_power.phase=F_UP; l_power.idle=false; l_power.pending=false; l_power.since=BSP_uptimeMs();
}
void W25_Power_Idle(bool idle) { l_power.idle=idle; }
void W25_Power_Work(void) {
    l_power.idle=false;
    if(l_power.phase==F_FAULT || (l_power.phase==F_UP && !l_power.pending)) {
        l_power.phase=F_UP; l_power.since=BSP_uptimeMs();
    }
}
bool W25_Power_Sleeping(void) { return l_power.phase==F_SLEEP; }
/** @brief 一步只推进一条SPI指令；失败静止到新作业，不后台无限重试。 */
int W25_Power_Process(bool job_busy, bool job_pending) {
    drv_status_t st;
    uint32_t now=BSP_uptimeMs();
    if(l_power.pending) {
        if(!DRV_W25Q32_IoResult(&st)) { return 0; }
        l_power.pending=false;
        if(st!=DRV_OK) { l_power.phase=F_FAULT; return -1; }
        if(l_power.phase==F_UP) { l_power.phase=F_WAKE_WAIT; l_power.since=now; }
        else if(l_power.phase==F_DOWN) { l_power.phase=F_SLEEP_WAIT; l_power.since=now; }
        else if((DRV_W25Q32_IoData()[0]&1U)==0U) { l_power.phase=F_DOWN; }
        return 0;
    }
    if(l_power.phase==F_WAKE_WAIT || l_power.phase==F_SLEEP_WAIT) {
        if((uint32_t)(now-l_power.since)<APP_CFG_FLASH_POWER_WAIT_MS) { return 0; }
        l_power.phase=l_power.phase==F_WAKE_WAIT?F_AWAKE:F_SLEEP;
    }
    if(l_power.phase==F_FAULT) { return -1; }
    if(l_power.phase==F_SLEEP) {
        if(l_power.idle && !job_busy) { return 0; }
        l_power.phase=F_UP; l_power.since=now;
    }
    if(l_power.phase==F_AWAKE) {
        if(!l_power.idle || job_busy) { return 1; }
        l_power.phase=F_CHECK; l_power.since=now;
    }
    if(l_power.phase==F_CHECK || l_power.phase==F_DOWN) {
        /* 尚未发B9时，新请求可以直接取消休眠；已经在途的B9先收回再AB。 */
        if(!l_power.idle || job_busy) { l_power.phase=F_AWAKE; return 1; }
        if((uint32_t)(now-l_power.since)>=APP_CFG_FLASH_ERASE_TIMEOUT_MS) {
            l_power.phase=F_FAULT; return -1;
        }
    }
    if(job_pending) { return 1; }
    if(l_power.phase==F_UP && (uint32_t)(now-l_power.since)>=APP_CFG_FLASH_ERASE_TIMEOUT_MS) {
        l_power.phase=F_FAULT; return -1;
    }
    st=DRV_W25Q32_IoStart(l_power.phase==F_UP?0xABU:l_power.phase==F_CHECK?0x05U:0xB9U,
                         0U,false,0,l_power.phase==F_CHECK?1U:0U);
    if(st==DRV_OK) { l_power.pending=true; }
    else if(st!=DRV_ERR_BUSY) { l_power.phase=F_FAULT; return -1; }
    return 0;
}
