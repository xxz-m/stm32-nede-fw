/* Driver层：SCL3300-D01批间Power Down与唤醒，STM32F103/QV调用方。
 * 来源：Murata Doc.4921 Rev.2 表15、6.5；唤醒后必须走正常启动序列。
 * 独立缓冲只在主驱动没有在途帧时取得SPI所有权，不丢弃DMA结果。 */
#include "drv_scl3300_power.h"
#include "app_config.h"
#include "bsp.h"
#include <string.h>
typedef enum { P_AWAKE, P_QUIET, P_DOWN, P_UP, P_WAIT } PowerState;
static struct {
    PowerState state;
    bool want, pending, woke, sleeping;
    uint32_t since;
    uint8_t tx[4], rx[4];
} l_power;
/** @brief 软件复位也可能遇到仍在Power Down的传感器。 */
void SCL_Power_Init(void) {
    memset(&l_power,0,sizeof(l_power)); l_power.state=P_UP;
}
void SCL_Power_Want(bool awake) { l_power.want=awake; }
bool SCL_Power_Awake(void) { return l_power.state==P_AWAKE; }
bool SCL_Power_Sleeping(void) { return l_power.state==P_QUIET && l_power.sleeping; }
bool SCL_Power_TakeWoke(void) { bool value=l_power.woke; l_power.woke=false; return value; }
/** @brief 一次调用最多发出或收回一帧；失败后静止到下一次采样请求。 */
bool SCL_Power_Process(bool can_switch) {
    bsp_status_t st;
    uint32_t now=BSP_uptimeMs();
    if(l_power.pending) {
        if(!BSP_spiResult(BSP_SPI_SENSOR,&st)) { return false; }
        l_power.pending=false; l_power.since=now;
        if(st!=BSP_OK) { l_power.state=P_QUIET; l_power.sleeping=false; return false; }
        if(l_power.state==P_DOWN) { l_power.state=P_QUIET; l_power.sleeping=true; }
        else { l_power.state=P_WAIT; }
        return false;
    }
    if(l_power.state==P_WAIT) {
        if((uint32_t)(now-l_power.since)<APP_CFG_SCL3300_WAKE_WAIT_MS) { return false; }
        l_power.state=P_AWAKE; l_power.woke=true; l_power.sleeping=false;
    }
    if(l_power.state==P_AWAKE) {
        if(l_power.want || !can_switch) { return true; }
        l_power.state=P_DOWN; l_power.since=now;
    }
    if(l_power.state==P_QUIET) {
        if(!l_power.want) { return false; }
        l_power.state=P_UP; l_power.since=now;
    }
    /* 排队等总线时的新采样可以撤销尚未发出的休眠，已发出的帧必须先收回。 */
    if(l_power.state==P_DOWN && l_power.want) { l_power.state=P_AWAKE; return true; }
    if(!can_switch || BSP_spiIsBusy()) { return false; }
    /* 手册给定完整帧，末字节为CRC；从掉电态唤醒等价于写Mode1。 */
    l_power.tx[0]=0xB4U; l_power.tx[1]=0U;
    l_power.tx[2]=l_power.state==P_DOWN?4U:0U;
    l_power.tx[3]=l_power.state==P_DOWN?0x6BU:0x1FU;
    st=BSP_spiTransferStart(BSP_SPI_SENSOR,l_power.tx,l_power.rx,4U);
    if(st==BSP_OK) { l_power.pending=true; }
    else if(st!=BSP_ERR_BUSY) { l_power.state=P_QUIET; l_power.sleeping=false; }
    return false;
}
