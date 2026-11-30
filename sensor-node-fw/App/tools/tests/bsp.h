/* 测试替身：BSP 边界，主机 NOR/SPI 模拟；不包含 HAL/QP，不用于固件构建。 */
#ifndef TEST_BSP_H
#define TEST_BSP_H
#include <stdint.h>
#include <stdbool.h>
#include "app_config.h"
typedef enum { BSP_OK, BSP_ERR_PARAM, BSP_ERR_BUSY, BSP_ERR_TIMEOUT, BSP_ERR_IO } bsp_status_t;
#include "bsp_spi.h"
#include "bsp_adc.h"
#include "bsp_gpio.h"
#include "bsp_rtc.h"
#include "bsp_power.h"
#include "bsp_fault.h"
#include "bsp_reset_sleep.h"
#ifndef TEST_RESET_SLEEP_REAL
#define BSP_resetSleepPrepare(d) ((void)(d),false)
#define BSP_resetSleepSchedule(d,e) ((void)(d),(void)(e))
#define BSP_resetSleepResume(d,e) ((void)(d),(void)(e),false)
#define BSP_resetSleepButton() false
#endif

#include "app_health.h"
#ifndef TEST_FAULT_REAL
/* 旧业务回归隔离新增硬件；看门狗/现场本身由fault_test独立执行真实实现。 */
#define App_Health_Request(e,o,n,l) ((void)(o),(void)(n),(void)(l),false)
#define App_Health_CanSleep Test_healthCanSleep
static inline bool Test_healthCanSleep(void) { return true; }
#define BSP_faultCheckpoint(o,s,p,r) ((void)(o),(void)(s),(void)(p),(void)(r))
#define BSP_faultHealthy() ((void)0)
#define BSP_watchdogRunning() false
#define BSP_watchdogHealthy() true
#define BSP_watchdogFeed() ((void)0)
#ifdef TEST_MODEM_POWER
#define BSP_faultCooldownMs Test_faultCooldownMs
uint32_t Test_faultCooldownMs(uint32_t period);
#else
#define BSP_faultCooldownMs(p) ((void)(p),0U)
#endif
#ifndef TEST_FAULT_RECORDS
#define BSP_faultClear() ((void)0)
#define BSP_faultQuery(p,o,c) (false)
#define BSP_faultRead(o,p) (false)
#define BSP_faultReported(s) ((void)(s))
#endif
#endif

#ifdef TEST_MODEM_POWER
#include "bsp_modem_uart.h"
#endif
#ifdef TEST_BLE_POWER
#include "bsp_ble_uart.h"
void BSP_systemReset(void);
#endif
#define BSP_TICKS_PER_SEC (100U)
uint32_t BSP_uptimeMs(void);
bsp_status_t BSP_i2cProbe(uint8_t address, uint32_t timeout);
/* SCL3300 追踪（APP_CFG_SCL3300_TRACE=1U 时 drv_scl3300.c 会调用它们）的替身：
 * 真机是阻塞串口输出，主机测试必须显式提供定义，否则 -Werror 下报隐式声明。 */
void BSP_print(char const *str);
void BSP_printU32(uint32_t value);
void BSP_printLine(char const *str);
#endif
