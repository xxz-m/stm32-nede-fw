/** @file app_boot.c
 * @brief App 层启动决策、IAP485 命令及 YMODEM 分流；STM32F103C8，裸机。
 */
#include "app_boot.h"
#include "app_config.h"
#include "service.h"
#include "svc_iap_control.h"
#include "bsp.h"
#include <string.h>

static uint8_t l_address;
static uint8_t l_frame[SVC_IAP_REQUEST_SIZE];
static uint8_t l_used;
static uint32_t l_lastByte;
static int l_stay;
static int l_valid;
static uint32_t l_start;

/** @brief 拒绝无效镜像，只有确认帧发完才执行跳转。 */
static void runImage(uint8_t *reply)
{
    int valid = SVC_Update_Valid();
    reply[3] = valid ? SVC_OK : SVC_BAD_STATE;
    SVC_IapWriteU32(reply + 4U, valid ? SVC_Update_Header()->version : 0U);
    uint8_t size = SVC_IapFinishFrame(reply, 8U);
    if (BSP_uartWrite(reply, size) && valid) {
        BSP_bootJump();
    }
}

/** @brief 按命令生成定长回复；查询不改变正常启动期限。 */
static void command(uint8_t code, uint32_t now)
{
    uint8_t reply[SVC_IAP_REPLY_MAX] = {l_address, SVC_IAP_GROUP, code};
    uint8_t size = 4U;
    switch (code) {
    case SVC_IAP_ENTER:
        l_stay = 1;
        break;
    case SVC_IAP_RECEIVE:
        l_stay = 1;
        size = SVC_IapFinishFrame(reply, size);
        if (BSP_uartWrite(reply, size)) {
            SVC_Ymodem_Start(now);
        }
        return;
    case SVC_IAP_STATUS: {
        int valid = SVC_Update_Valid();
        const IapImageHeader *header = SVC_Update_Header();
        reply[3] = (uint8_t)SVC_Ymodem_Result();
        reply[4] = (uint8_t)valid;
        SVC_IapWriteU32(reply + 5U, valid ? header->version : 0U);
        SVC_IapWriteU32(reply + 9U, valid ? header->image_crc : 0U);
        size = 13U;
        break;
    }
    case SVC_IAP_RUN:
        runImage(reply);
        return;
    case SVC_IAP_INFO:
        reply[3] = APP_CFG_IAP_CONTROL_VERSION;
        reply[4] = (uint8_t)SVC_Update_Valid();
        reply[5] = (uint8_t)BSP_bootWriteProtected();
        SVC_IapWriteU32(reply + 6U, IAP_APP_MAX);
        SVC_IapWriteU32(reply + 10U, IAP_BOARD_ID);
        size = 14U;
        break;
    default:
        return;
    }
    size = SVC_IapFinishFrame(reply, size);
    (void)BSP_uartWrite(reply, size);
}

/** @brief CRC 失败后寻找后续帧头，最后一字节也可能是下一帧地址。 */
static void resync(void)
{
    uint8_t offset = 1U;
    while (offset < SVC_IAP_REQUEST_SIZE - 1U && l_frame[offset + 1U] != SVC_IAP_GROUP) {
        ++offset;
    }
    l_used = (uint8_t)(SVC_IAP_REQUEST_SIZE - offset);
    memmove(l_frame, l_frame + offset, l_used);
}

void App_bootStart(void)
{
    SVC_Ymodem_Reset();
    l_stay = BSP_bootConsumeRequest();
    l_used = 0U;
    l_valid = SVC_Update_Valid();
    l_address = SVC_IapAddress(BSP_flashRead(IAP_APP_END, SVC_IAP_CONFIG_SIZE),
                               BSP_flashRead(IAP_APP_END + IAP_PAGE_SIZE, SVC_IAP_CONFIG_SIZE),
                               APP_CFG_IAP_DEFAULT_ADDRESS);
    l_start = BSP_millis();
}

void App_bootPoll(void)
{
    uint32_t now = BSP_millis();
    if (!l_stay && l_valid && now - l_start >= APP_CFG_BOOT_WAIT_MS) {
        BSP_bootJump();
    }
    SVC_Ymodem_Poll(now);
}

void App_bootInput(uint8_t byte)
{
    uint32_t now = BSP_millis();
    if (SVC_Ymodem_Active() || SVC_Ymodem_BlockPending()) {
        (void)SVC_Ymodem_Input(byte, now);
        l_used = 0U;
        return;
    }
    if (now - l_lastByte >= APP_CFG_IAP_CONTROL_GAP_MS) {
        l_used = 0U;
    }
    l_lastByte = now;
    if (l_used == 1U && byte != SVC_IAP_GROUP) {
        /* NOTE (地址 01)：区分 01 03 控制帧和 01 00 YMODEM 结束头重传。 */
        if (l_frame[0] == 0x01U && byte == 0x00U && SVC_Ymodem_Input(l_frame[0], now)) {
            (void)SVC_Ymodem_Input(byte, now);
            l_used = 0U;
            return;
        }
        l_used = 0U;
    }
    l_frame[l_used++] = byte;
    if (l_used == SVC_IAP_REQUEST_SIZE) {
        uint8_t code = SVC_IapCommand(l_frame, l_address);
        if (code == 0U) {
            resync();
        } else {
            l_used = 0U;
            command(code, now);
        }
    }
}

void App_bootRun(void)
{
    App_bootStart();
    for (;;) {
        uint8_t byte;
        App_bootPoll();
        if (BSP_uartRead(&byte)) {
            App_bootInput(byte);
        }
    }
}
