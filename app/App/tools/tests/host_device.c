/** @file host_device.c
 * @brief 本机配置页模型：保留已完成的半字，可注入擦写故障或掉电。
 */
#include "bsp.h"

#if APP_CFG_DEVICE_PROTOCOL
#include "svc_device_store.h"
#include <string.h>
#define API __declspec(dllexport)

static uint16_t pages[2][SVC_DEVICE_RECORD_WORDS];
static uint16_t value;
static uint8_t page;
static uint8_t word;
static bool pending;
static bool erase;
static bool fail;

/** @brief 模拟恢复 MCU 易失状态，已完成的 Flash 数据保留。 */
void HostFlash_powerCycle(void)
{
    pending = false;
    fail = false;
}

/** @brief 测试夹具初始化，清除两页。 */
API void host_flash_blank(void)
{
    memset(pages, 0xff, sizeof(pages));
    HostFlash_powerCycle();
}

/** @brief 下一笔操作轮询失败，模拟控制器写入错误。 */
API void host_flash_fail(void)
{
    fail = true;
}

/** @brief 读取指定页半字。 */
uint16_t BSP_configFlashRead(uint8_t index, uint8_t offset)
{
    return pages[index][offset];
}

/** @brief 延迟到 Poll 才完成页擦除。 */
bool BSP_configFlashErase(uint8_t index)
{
    page = index;
    erase = true;
    pending = true;
    return true;
}

/** @brief 延迟到 Poll 才完成半字编程。 */
bool BSP_configFlashProgram(uint8_t index, uint8_t offset, uint16_t data)
{
    page = index;
    word = offset;
    value = data;
    erase = false;
    pending = true;
    return true;
}

/** @brief 模拟控制器结果，编程只能将位从 1 改为 0。 */
int BSP_configFlashPoll(void)
{
    if (!pending || fail)
    {
        pending = false;
        fail = false;
        return -1;
    }
    pending = false;
    if (erase)
    {
        memset(pages[page], 0xff, sizeof(pages[page]));
    }
    else
    {
        pages[page][word] &= value;
    }
    return 1;
}
#endif
