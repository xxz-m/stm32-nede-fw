/** @file bsp_flash.c
 * @brief BSP Flash 擦写与边界；F103C8，裸机；沿用原项目保护逻辑。
 */
#include "bsp.h"
#include "app_config.h"
#include "stm32f1xx_hal.h"

_Static_assert(IAP_APP_END % IAP_PAGE_SIZE == 0U &&
               IAP_META_BASE - IAP_APP_END == 2U * IAP_PAGE_SIZE,
               "IAP layout must reserve two aligned configuration pages");

/** @brief 返回当前可写分区的开区间上界；Boot 和设备配置页不可擦写。 */
static uint32_t writableEnd(uint32_t address)
{
    if (address >= IAP_APP_BASE && address < IAP_APP_END) {
        return IAP_APP_END;
    }
    if (address >= IAP_META_BASE && address < IAP_FLASH_END) {
        return IAP_FLASH_END;
    }
    return 0U;
}
const void *BSP_flashRead(uint32_t address, uint32_t size)
{
    if (address < IAP_APP_BASE || address >= IAP_FLASH_END || size > IAP_FLASH_END - address)
        return 0;
    return (const void *)(uintptr_t)address;
}
int BSP_bootWriteProtected(void)
{
    /* NOTE (F1)：每个低有效 WRP 位保护四个 1 KiB 页，低四位对应页 0～15。 */
    return (FLASH->WRPR & 0x0FUL) == 0U;
}
int BSP_flashErase(uint32_t address, uint32_t pages)
{
    FLASH_EraseInitTypeDef erase = {0};
    uint32_t error = 0;
    uint32_t end = writableEnd(address);
    if (end == 0U || address % IAP_PAGE_SIZE != 0U || pages == 0U ||
        pages > (end - address) / IAP_PAGE_SIZE) return 0;
    erase.TypeErase = FLASH_TYPEERASE_PAGES;
    erase.PageAddress = address;
    erase.NbPages = pages;
    if (HAL_FLASH_Unlock() != HAL_OK) return 0;
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_PGERR | FLASH_FLAG_WRPERR);
    HAL_StatusTypeDef result = HAL_FLASHEx_Erase(&erase, &error);
    (void)HAL_FLASH_Lock();
    if (result != HAL_OK) return 0;
    for (uint32_t p = address; p < address + pages * IAP_PAGE_SIZE; p += 4U)
        if (*(const volatile uint32_t *)(uintptr_t)p != 0xFFFFFFFFUL) return 0;
    return 1;
}
int BSP_flashProgram(uint32_t address, const uint8_t *data, uint32_t size, uint32_t end)
{
    if (address >= end || end > writableEnd(address) ||
        (address & 1U) != 0U || size == 0U || size > end - address ||
        ((size + 1U) & ~1UL) > end - address) return 0;
    if (HAL_FLASH_Unlock() != HAL_OK) return 0;
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_PGERR | FLASH_FLAG_WRPERR);
    int ok = 1;
    for (uint32_t i = 0; i < size; i += 2U) {
        uint16_t value = data[i] | (uint16_t)((i + 1U < size ? data[i + 1U] : 0xFFU) << 8);
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, address + i, value) != HAL_OK ||
            *(const volatile uint16_t *)(uintptr_t)(address + i) != value) { ok = 0; break; }
    }
    (void)HAL_FLASH_Lock();
    return ok;
}
