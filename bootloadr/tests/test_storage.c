/** @file test_storage.c
 * @brief 原始 C 服务与 BSP Flash 的 Windows 模拟端口；仅测试，不链接固件。
 * @note VirtualAlloc 模拟真实地址，HAL 注入擦写故障；不模拟执行 Cortex-M 跳转。
 */
#include <windows.h>
#undef ERROR
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "stm32f1xx_hal.h"
#include "../App/bsp/bsp_flash.c"
#include "../App/service/svc_image.c"
#include "../App/service/svc_update.c"
#include "../App/service/svc_ymodem.c"
#include "../App/service/svc_ymodem_file.c"
#include "../App/service/svc_iap_control.c"
#include "../App/app/app_boot.c"
#define API __declspec(dllexport)
static uint8_t tx[65536];
static uint32_t tx_size, now;
static int erase_calls, program_calls, fail_erase, fail_program, jump_calls, request;
static uint32_t first_erase;
uint32_t BSP_millis(void) { return now; }
int BSP_uartRead(uint8_t *byte) { (void)byte; return 0; }
int BSP_uartWrite(const void *bytes, uint16_t size) {
    assert(tx_size + size <= sizeof(tx));
    memcpy(tx + tx_size, bytes, size); tx_size += size; return 1;
}
int BSP_bootConsumeRequest(void) { int value = request; request = 0; return value; }
void BSP_bootJump(void) { ++jump_calls; }
HAL_StatusTypeDef HAL_FLASH_Unlock(void) { return HAL_OK; }
HAL_StatusTypeDef HAL_FLASH_Lock(void) { return HAL_OK; }
HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *e, uint32_t *error) {
    ++erase_calls;
    if (erase_calls == 1) first_erase = e->PageAddress;
    if (erase_calls == fail_erase) return HAL_ERROR;
    assert(e->PageAddress >= IAP_APP_BASE && e->PageAddress + e->NbPages * IAP_PAGE_SIZE <= IAP_FLASH_END);
    memset((void *)(uintptr_t)e->PageAddress, 0xff, e->NbPages * IAP_PAGE_SIZE);
    *error = 0xffffffff; return HAL_OK;
}
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uint32_t address, uint64_t data) {
    ++program_calls;
    if (program_calls == fail_program) return HAL_ERROR;
    assert(type == FLASH_TYPEPROGRAM_HALFWORD && address >= IAP_APP_BASE && address + 2U <= IAP_FLASH_END);
    uint16_t *p = (uint16_t *)(uintptr_t)address;
    if (*p != 0xffff) return HAL_ERROR;
    *p = (uint16_t)data; return HAL_OK;
}
API void host_reset(int fresh, int boot_request) {
    static int allocated;
    if (!allocated) {
        assert(VirtualAlloc((void *)IAP_BOOT_BASE, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == (void *)IAP_BOOT_BASE);
        assert(VirtualAlloc((void *)0x40020000, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == (void *)0x40020000);
        allocated = 1;
    }
    if (fresh) {
        memset((void *)IAP_BOOT_BASE, 0xa6, 0x4000);
        memset((void *)IAP_APP_BASE, 0xff, IAP_FLASH_END - IAP_APP_BASE);
        memset((void *)IAP_APP_END, 0x35, IAP_PAGE_SIZE);
        memset((void *)(IAP_APP_END + IAP_PAGE_SIZE), 0x6a, IAP_PAGE_SIZE);
    }
    FLASH->WRPR = 0xfffffff0;
    memset(&g_ym, 0, sizeof(g_ym)); g_ym.result = SVC_YM_IDLE;
    SVC_Update_Abort(); now = tx_size = 0;
    erase_calls = program_calls = fail_erase = fail_program = jump_calls = 0;
    first_erase = 0; request = boot_request; App_bootStart();
}
API void host_feed(const uint8_t *bytes, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i) App_bootInput(bytes[i]);
}
API void host_tick(uint32_t elapsed) { now += elapsed; App_bootPoll(); }
API uint32_t host_output(uint8_t *bytes) { uint32_t size = tx_size; memcpy(bytes, tx, size); tx_size = 0; return size; }
API int host_valid(void) { return SVC_Update_Valid(); }
API int host_result(void) { return SVC_Ymodem_Result(); }
API int host_erases(void) { return erase_calls; }
API int host_writes(void) { return program_calls; }
API int host_jumps(void) { return jump_calls; }
API uint32_t host_first_erase(void) { return first_erase; }
API void host_fail(int erase, int program) { fail_erase = erase; fail_program = program; }
API void host_corrupt(uint32_t address) { assert(address >= IAP_APP_BASE && address < IAP_FLASH_END); *(uint8_t *)(uintptr_t)address ^= 1; }
API int host_boot_intact(void) {
    for (uint32_t i = IAP_BOOT_BASE; i < IAP_APP_BASE; ++i) if (*(uint8_t *)(uintptr_t)i != 0xa6) return 0;
    return 1;
}
/** @brief 注入模拟设备配置页的记录。 */
API void host_set_config(uint8_t page, const uint8_t *record)
{
    assert(page < 2U);
    memcpy((void *)(uintptr_t)(IAP_APP_END + page * IAP_PAGE_SIZE), record, SVC_IAP_CONFIG_SIZE);
}

/** @brief 验证整页内容在更新、取消和故障注入后均得到保留。 */
API int host_config_intact(void)
{
    const uint8_t *first = (const uint8_t *)IAP_APP_END;
    const uint8_t *second = first + IAP_PAGE_SIZE;
    for (uint32_t i = 0; i < IAP_PAGE_SIZE; ++i) {
        if (first[i] != 0x35U || second[i] != 0x6aU) {
            return 0;
        }
    }
    return 1;
}
API void host_copy(uint32_t address, uint8_t *target, uint32_t size) {
    assert(address >= IAP_BOOT_BASE && address < IAP_FLASH_END && size <= IAP_FLASH_END - address);
    memcpy(target, (void *)(uintptr_t)address, size);
}
API int host_bounds(void) {
    const uint8_t data[3] = {1, 2, 3};
    int erases = erase_calls;
    int writes = program_calls;
    return !BSP_flashErase(IAP_BOOT_BASE, 1) && !BSP_flashErase(IAP_FLASH_END, 1) &&
           !BSP_flashErase(IAP_APP_BASE, 0xffffffff) &&
           !BSP_flashErase(IAP_APP_END - IAP_PAGE_SIZE, 2) &&
           !BSP_flashErase(IAP_APP_END, 1) &&
           !BSP_flashErase(IAP_META_BASE - IAP_PAGE_SIZE, 1) &&
           !BSP_flashProgram(IAP_BOOT_BASE, data, 2, IAP_APP_END) &&
           !BSP_flashProgram(IAP_APP_END - 2, data, 3, IAP_APP_END) &&
           !BSP_flashProgram(IAP_APP_END - 2, data, 3, IAP_META_BASE) &&
           !BSP_flashProgram(IAP_APP_END, data, 2, IAP_FLASH_END) &&
           !BSP_flashProgram(IAP_META_BASE - 2, data, 2, IAP_FLASH_END) &&
           erase_calls == erases && program_calls == writes;
}
