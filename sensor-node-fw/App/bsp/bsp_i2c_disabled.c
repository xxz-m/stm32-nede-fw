/* BSP层：当前SPI存储板的I2C关闭实现，STM32F103RCT6 / QV。
 * 用户确认PB6/PB7无I2C器件；释放CubeMX的启动初始化，不影响GPIOB其它引脚。
 * 原I2C实现保留在bsp_i2c.c，APP_CFG_I2C_ENABLE=1时重新启用。 */
#include "bsp.h"
#include "i2c.h"
#include "stm32f1xx_hal.h"

#if APP_CFG_I2C_ENABLE == 0U
/** @brief 初始化阶段释放I2C、IRQ和时钟，两个未用脚切模拟；不在STOP中强清BUSY。 */
bsp_status_t BSP_i2cInit(void) {
    GPIO_InitTypeDef gpio={0};
    HAL_NVIC_DisableIRQ(I2C1_EV_IRQn); HAL_NVIC_DisableIRQ(I2C1_ER_IRQn);
    if(hi2c1.Instance==I2C1) { (void)HAL_I2C_DeInit(&hi2c1); }
    __HAL_RCC_I2C1_CLK_DISABLE();
    NVIC_ClearPendingIRQ(I2C1_EV_IRQn); NVIC_ClearPendingIRQ(I2C1_ER_IRQn);
    __HAL_RCC_GPIOB_CLK_ENABLE();
    gpio.Pin=GPIO_PIN_6|GPIO_PIN_7; gpio.Mode=GPIO_MODE_ANALOG; gpio.Pull=GPIO_NOPULL;
    HAL_GPIO_Init(GPIOB,&gpio);
    BSP_printLine("i2c    : disabled (SPI storage only)");
    return BSP_OK;
}
/** @brief 禁用状态不登记回调，不会产生完成事件。 */
void BSP_i2cSetSink(BspI2cSink sink) { (void)sink; }
/** @brief 无可用I2C后端，明确拒绝写请求而不访问外设。 */
bsp_status_t BSP_i2cMemWriteIt(uint8_t addr,uint8_t mem,uint8_t const *buf,uint16_t len) {
    (void)addr; (void)mem; (void)buf; (void)len; return BSP_ERR_IO;
}
/** @brief 无可用I2C后端，拒绝读请求并保持调用方缓冲不变。 */
bsp_status_t BSP_i2cMemReadIt(uint8_t addr,uint8_t mem,uint8_t *buf,uint16_t len) {
    (void)addr; (void)mem; (void)buf; (void)len; return BSP_ERR_IO;
}
/** @brief 禁用状态不存在在途传输。 */
bool BSP_i2cIsBusy(void) { return false; }
/** @brief 不伪报事务成功；禁用状态返回不可用。 */
bsp_status_t BSP_i2cLastStatus(void) { return BSP_ERR_IO; }
/** @brief 禁用状态不进行探测，不隐式恢复I2C时钟。 */
bsp_status_t BSP_i2cProbe(uint8_t addr,uint32_t timeout) {
    (void)addr; (void)timeout; return BSP_ERR_IO;
}
/** @brief 禁用状态不产生总线脉冲或重新初始化。 */
bsp_status_t BSP_i2cBusRecover(void) { return BSP_ERR_IO; }
/** @brief 无可用后端时诊断计数保持零。 */
uint32_t BSP_i2cErrorCount(void) { return 0U; }
/** @brief 无可用后端时不会执行总线恢复。 */
uint32_t BSP_i2cRecoverCount(void) { return 0U; }
/** @brief 无可用后端时不会执行总线事务。 */
uint32_t BSP_i2cXferCount(void) { return 0U; }
#endif
