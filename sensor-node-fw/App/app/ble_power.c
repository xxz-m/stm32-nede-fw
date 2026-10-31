/* App层：蓝牙按键唤醒、无连接空闲关电；STM32F103/QV，不改变系统时基。
 * 连接期间不插入关电；未接模组或损坏帧仅有界等待，不永久保留供电。 */
#include "ble_power.h"
#include "bsp.h"
#include "svc_log.h"
void App_BlePower_On(BlePower *p, BleComponent *c, BlePort *port, BleConfig const *config, BleRuntime *r) {
    p->draining=false;
    if(p->on) { return; }
    void (*trace)(void *,char const *)=port->trace;
    BSP_bleUartInit(port,(bsp_uart_id_t)APP_CFG_BLE_UART_ID);
    port->trace=trace;
    BLE_Component_Init(c,port,config,r->params,7U);
    r->session_ready=false; r->data_pending=false;
    p->on=true; p->started_ms=BSP_uptimeMs();
    LOG_I("ble: power on, configuring");
}
void App_BlePower_Process(BlePower *p, BleComponent *c, BleRuntime *r, bool exhausted) {
    uint32_t now=BSP_uptimeMs(); bool force;
    if(!p->on) { return; }
    if(BLE_Component_IsConnected(c)) { p->draining=false; return; }
    if(r->window_open) {
        if(!exhausted && (r->window_counting ||
           (uint32_t)(now-p->started_ms)<APP_CFG_BLE_POWER_START_TIMEOUT_MS)) { return; }
        r->window_open=false;
        LOG_W("ble: startup budget exhausted");
    }
    if(!p->draining) { p->draining=true; p->drain_ms=now; }
    BLE_Component_SetAdvertising(c,false);
    force=(uint32_t)(now-p->drain_ms)>=APP_CFG_BLE_POWER_DRAIN_MS;
    if((force || BLE_Component_IsIdle(c)) && BSP_bleTryPowerOff(force)) {
        BLE_Component_Stop(c); r->session_ready=false; r->data_pending=false;
        r->window_counting=false; p->on=false; p->draining=false;
        LOG_I("ble: power off%s",force?" (drain timeout)":"");
    }
}
