/** @file bsp_boot_request.c
 * @brief BSP 升级请求端；F103C8，裸机可复用；项目独立实现。
 * @note 供未来正式 App 的 BSP 独立编译，不能跨固件调用 Bootloader 函数地址。
 */
#include "bsp.h"
#include "app_config.h"
#include "stm32f1xx_hal.h"
void BSP_bootRequestUpgrade(void)
{
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_RCC_BKP_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess();
    /* NOTE (交接)：只写已登记的 DR1，禁止复位备份域而丢失请求或 RTC。 */
    BKP->DR1 = IAP_BOOT_REQUEST;
    HAL_PWR_DisableBkUpAccess();
    __DSB();
    NVIC_SystemReset();
}
