/*============================================================================
 * battery_gpio_test.c —— 主机验证层：真实 BSP/Driver 的 Q5 电池开关回归
 * 目标硬件：STM32F103 + Q5/Q9；QV；寄存器模型不代替实板电气验证。
 *===========================================================================*/
#include "bsp.h"
#include "drv_battery.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define BSP_H
#define __MAIN_H
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "GPIO FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

typedef struct { uint32_t CR1, CR2, SR, DR, SMPR1, SMPR2, SQR1, SQR2, SQR3; } TestAdc;
typedef struct { uint32_t CFGR; } TestRcc;
typedef struct { uint32_t ODR; } GPIO_TypeDef;
typedef struct { uint32_t Pin, Mode, Pull, Speed; } GPIO_InitTypeDef;
static TestAdc adc;
static TestRcc rcc;
static GPIO_TypeDef gpioC;
static uint32_t clock_ms, pc0_mode, pc1_mode, sequence, last_write;
static bool clock_enabled, stuck, zero_battery;
static unsigned battery_reads, reference_reads;
#define GPIOC (&gpioC)
#define ADC1 (&adc)
#define RCC (&rcc)
#define GPIO_PIN_0 1U
#define GPIO_PIN_1 2U
#define GPIO_PIN_SET 1U
#define GPIO_PIN_RESET 0U
#define GPIO_MODE_ANALOG 0U
#define GPIO_MODE_OUTPUT_PP 1U
#define GPIO_NOPULL 0U
#define GPIO_SPEED_FREQ_LOW 0U
#define ADC_CR2_ADON (1U << 0)
#define ADC_CR2_CAL (1U << 2)
#define ADC_CR2_RSTCAL (1U << 3)
#define ADC_CR2_EXTSEL (7U << 17)
#define ADC_CR2_EXTTRIG (1U << 20)
#define ADC_CR2_SWSTART (1U << 22)
#define ADC_CR2_TSVREFE (1U << 23)
#define ADC_SR_EOC (1U << 1)
#define ADC_SMPR1_SMP10 7U
#define ADC_SMPR1_SMP17 (7U << 21)
#define RCC_CFGR_ADCPRE (3U << 14)
#define RCC_CFGR_ADCPRE_DIV4 (1U << 14)
#define MODIFY_REG(reg, clear, set) ((reg) = ((reg) & ~(clear)) | (set))
#define __HAL_RCC_GPIOC_CLK_ENABLE() ((void)(clock_enabled = true))
#define __HAL_RCC_ADC1_CLK_ENABLE() ((void)0)
#define __HAL_RCC_ADC1_FORCE_RESET() ((void)memset(&adc, 0, sizeof(adc)))
#define __HAL_RCC_ADC1_RELEASE_RESET() ((void)0)

uint32_t BSP_uptimeMs(void) { return clock_ms; }
static void HAL_GPIO_WritePin(GPIO_TypeDef *port, uint32_t pin, unsigned value) {
    CHECK(clock_enabled && port == GPIOC && pin == GPIO_PIN_1);
    if (value) { port->ODR |= pin; } else { port->ODR &= ~pin; }
    last_write = ++sequence;
}
static void HAL_GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef const *config) {
    CHECK(port == GPIOC && config->Pull == GPIO_NOPULL);
    if (config->Pin == GPIO_PIN_1) {
        CHECK(last_write == sequence && config->Mode == GPIO_MODE_OUTPUT_PP);
        pc1_mode = config->Mode;
    } else { CHECK(config->Pin == GPIO_PIN_0); pc0_mode = config->Mode; }
    ++sequence;
}
#include "../../bsp/bsp_adc.c"

/** @brief 按 Q5 电路判定使能；持续开启模式只用于排障。 */
static void expectGate(bool enabled) {
    bool expected = enabled || APP_CFG_BATTERY_GATE_HOLD_ON != 0U;
    CHECK(pc1_mode == GPIO_MODE_OUTPUT_PP);
    CHECK(((gpioC.ODR & GPIO_PIN_1) != 0U) == expected);
    CHECK(pc0_mode == GPIO_MODE_ANALOG);
}
/** @brief 推进真实驱动，模拟校准完成和 ADC 转换，逐笔检查采样时开关。 */
static void step(void) {
    clock_ms += APP_CFG_SCL3300_PROCESS_PERIOD_MS;
    adc.CR2 &= ~(ADC_CR2_RSTCAL | ADC_CR2_CAL);
    if (l_state == ADC_CONVERT && !stuck) {
        if (adc.SQR3 == BSP_ADC_BATTERY) {
            expectGate(true); ++battery_reads; adc.DR = zero_battery ? 0U : 2606U;
        } else {
            CHECK(adc.SQR3 == BSP_ADC_VREFINT);
            expectGate(false); ++reference_reads; adc.DR = 1489U;
        }
        adc.SR |= ADC_SR_EOC;
    }
    DRV_Battery_Process();
    adc.SR &= ~ADC_SR_EOC; /* 模拟读取 DR 清除 EOC 的硬件副作用。 */
}
static void complete(void) {
    unsigned i;
    for (i = 0; i < 100U && !DRV_Battery_IsDone(); ++i) { step(); }
    CHECK(DRV_Battery_IsDone()); expectGate(false);
    CHECK((adc.CR2 & (ADC_CR2_ADON | ADC_CR2_TSVREFE)) == 0U);
}
int main(void) {
    DrvBatterySample sample;
    unsigned i;
    CHECK(DRV_Battery_Init() == DRV_OK); expectGate(false);
    for (i = 0; i < 10U; ++i) { step(); }
    CHECK(l_calibrated);
    CHECK(DRV_Battery_StartSample() == DRV_OK); expectGate(true); complete();
    CHECK(DRV_Battery_GetSample(&sample) == DRV_OK && sample.voltage_mV == 4200U);
    CHECK(battery_reads == 4U && reference_reads == 4U);
    puts("PASS real BSP/Driver: Q5 active high, output latch before mode, reference phase off, 4200mV");
    CHECK(DRV_Battery_StartSample() == DRV_OK); expectGate(true);
    DRV_Battery_Cancel(); expectGate(false);
    CHECK(DRV_Battery_StartSample() == DRV_OK); stuck = true; complete();
    CHECK(DRV_Battery_GetSample(&sample) == DRV_ERR_TIMEOUT); stuck = false;
    zero_battery = true; sample.voltage_mV = 1234U;
    CHECK(DRV_Battery_StartSample() == DRV_OK); complete();
    CHECK(DRV_Battery_GetSample(&sample) == DRV_ERR_BUS && sample.voltage_mV == 1234U);
    CHECK(strcmp(DRV_Battery_GetDiagnostic().reason, "battery_zero") == 0);
    printf("PASS real BSP/Driver: cancel/timeout/zero result cleanup; HOLD_ON=%u\n", APP_CFG_BATTERY_GATE_HOLD_ON);
    puts("battery GPIO tests: 2 groups passed");
    return 0;
}
