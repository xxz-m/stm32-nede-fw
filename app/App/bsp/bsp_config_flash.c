/** @file bsp_config_flash.c
 * @brief BSP 层独立版片内配置页擦写，STM32F103C8 / QV。
 */
#include "bsp_internal.h"

#if APP_CFG_DEVICE_PROTOCOL || (APP_CFG_SCL3300_PROTOCOL && !APP_CFG_IAP_ENABLE)
static uint32_t l_operation;

_Static_assert(APP_CFG_APP_BASE + APP_CFG_APP_SIZE == APP_CFG_DEVICE_CONFIG_BASE, "config_overlaps_app");
_Static_assert(APP_CFG_DEVICE_CONFIG_BASE % APP_CFG_DEVICE_CONFIG_PAGE == 0, "config_page_alignment");
_Static_assert(APP_CFG_DEVICE_CONFIG_BASE + 2U * APP_CFG_DEVICE_CONFIG_PAGE == 0x08010000UL,
               "config_outside_flash");

/** @brief 只把页号与半字偏移映射到独立版两个配置页。 */
static uint32_t wordAddress(uint8_t page, uint8_t word)
{
    return APP_CFG_DEVICE_CONFIG_BASE + (uint32_t)page * APP_CFG_DEVICE_CONFIG_PAGE + 2U * word;
}

/** @brief 读取已分配的配置页；非法页号返回擦除值。 */
uint16_t BSP_configFlashRead(uint8_t page, uint8_t word)
{
    return page < 2U ? *(volatile const uint16_t *)(uintptr_t)wordAddress(page, word) : UINT16_MAX;
}

/** @brief 确认FPEC空闲后解锁并清旧标志；不在软件中等待BSY。 */
static bool prepare(uint8_t page)
{
    if (page >= 2U || l_operation || (FLASH->SR & FLASH_SR_BSY) ||
        HAL_FLASH_Unlock() != HAL_OK)
    {
        return false;
    }
    FLASH->SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
    return true;
}

/** @brief 发起单页擦除，禁止进入整片擦除或选项字节流程。 */
bool BSP_configFlashErase(uint8_t page)
{
    if (!prepare(page))
    {
        return false;
    }
    l_operation = FLASH_CR_PER;
    SET_BIT(FLASH->CR, FLASH_CR_PER);
    FLASH->AR = wordAddress(page, 0U);
    SET_BIT(FLASH->CR, FLASH_CR_STRT);
    return true;
}

/** @brief 发起一个半字的编程；配置业务期间采集已停，避免同Bank擦写影响采样。 */
bool BSP_configFlashProgram(uint8_t page, uint8_t word, uint16_t value)
{
    if (!prepare(page))
    {
        return false;
    }
    l_operation = FLASH_CR_PG;
    SET_BIT(FLASH->CR, FLASH_CR_PG);
    *(volatile uint16_t *)(uintptr_t)wordAddress(page, word) = value;
    return true;
}

/** @brief 硬件结束后确认EOP/错误并锁回FPEC，交给Service做读回。 */
int BSP_configFlashPoll(void)
{
    if (!l_operation)
    {
        return -1;
    }
    uint32_t status = FLASH->SR;
    if (status & FLASH_SR_BSY)
    {
        return 0;
    }
    CLEAR_BIT(FLASH->CR, l_operation);
    FLASH->SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
    (void)HAL_FLASH_Lock();
    l_operation = 0;
    return (status & FLASH_SR_EOP) && !(status & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)) ? 1 : -1;
}
#endif
