/* 主机测试层：执行真实I2C关闭实现，STM32F103/QV的最小HAL边界模型。
 * 检查无器件配置释放接口、拒绝事务和恢复，不能代替实板STOP电流验收。 */
#include "bsp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"I2C OFF FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
#define BSP_H
#include "bsp_i2c.h"
#define __I2C_H__
#define __STM32F1xx_HAL_H
typedef struct { uint32_t Pin,Mode,Pull; } GPIO_InitTypeDef;
typedef struct { void *Instance; } I2C_HandleTypeDef;
static unsigned controller,gpioB,irq_off,pending_clear,deinits,pin_changes;
static bool i2c_clock=true,gpio_clock;
#define I2C1 (&controller)
#define GPIOB (&gpioB)
#define GPIO_PIN_6 (1U<<6U)
#define GPIO_PIN_7 (1U<<7U)
#define GPIO_MODE_ANALOG 0U
#define GPIO_NOPULL 0U
#define I2C1_EV_IRQn 1U
#define I2C1_ER_IRQn 2U
static I2C_HandleTypeDef hi2c1={I2C1};
#define __HAL_RCC_I2C1_CLK_DISABLE() ((void)(i2c_clock=false))
#define __HAL_RCC_GPIOB_CLK_ENABLE() ((void)(gpio_clock=true))
static void HAL_NVIC_DisableIRQ(unsigned irq) { irq_off |= irq; }
static void NVIC_ClearPendingIRQ(unsigned irq) { pending_clear |= irq; }
static unsigned HAL_I2C_DeInit(I2C_HandleTypeDef *handle) {
    CHECK(handle==&hi2c1 && irq_off==3U); ++deinits; controller=0U; return 0U;
}
static void HAL_GPIO_Init(unsigned *port,GPIO_InitTypeDef const *config) {
    CHECK(port==GPIOB && gpio_clock && config->Pin==(GPIO_PIN_6|GPIO_PIN_7));
    CHECK(config->Mode==GPIO_MODE_ANALOG && config->Pull==GPIO_NOPULL); ++pin_changes;
}
void BSP_printLine(char const *s) { CHECK(strstr(s,"disabled")); }
#include "../../bsp/bsp_i2c_disabled.c"
#define STORE_INTERNAL_H
#include "svc_log.h"
void SVC_Log_Write(char const *s) { (void)s; CHECK(false); }
void SVC_Log_Printf(svc_log_lvl_t level,char const *s,...) { (void)level; (void)s; CHECK(false); }
#include "../../app/store_scan.c"
static void sink(void) { CHECK(false); }
int main(void) {
    uint8_t data[]={1U,2U,3U};
    gpioB=0x0302U; controller=1U;
    CHECK(BSP_i2cInit()==BSP_OK && !i2c_clock && !controller && irq_off==3U && pending_clear==3U);
    CHECK(gpioB==0x0302U && deinits==1U && pin_changes==1U);
    puts("PASS real disabled BSP releases CubeMX I2C, IRQ/pending/clock and only PB6/PB7 modes");
    BSP_i2cSetSink(sink);
    CHECK(BSP_i2cMemReadIt(0xA0U,0U,data,3U)==BSP_ERR_IO && data[0]==1U);
    CHECK(BSP_i2cMemWriteIt(0xA0U,0U,data,3U)==BSP_ERR_IO);
    CHECK(BSP_i2cProbe(0xA0U,2U)==BSP_ERR_IO && BSP_i2cBusRecover()==BSP_ERR_IO);
    CHECK(!BSP_i2cIsBusy() && BSP_i2cLastStatus()==BSP_ERR_IO && !i2c_clock && deinits==1U);
    CHECK(!BSP_i2cErrorCount() && !BSP_i2cRecoverCount() && !BSP_i2cXferCount());
    puts("PASS unavailable read/write/probe/recover cannot restart I2C or notify a fabricated result");
    CHECK(BSP_i2cInit()==BSP_OK && !i2c_clock && gpioB==0x0302U);
    puts("PASS repeated disabled initialization preserves unrelated power-control outputs");
    CHECK(!App_Store_ScanRequest() && !App_Store_ScanBusy()); App_Store_ScanProcess();
    puts("PASS actual Store rejects unavailable I2C scan without queuing work or reporting an empty bus");
    puts("I2C disabled tests: 4 groups passed"); return 0;
}
