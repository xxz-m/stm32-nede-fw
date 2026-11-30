/** @file svc_ymodem.c
 * @brief Service 字节成帧、握手与超时；F103C8，裸机；按 Forsberg 参考独立实现。
 */
#include "svc_ymodem_internal.h"
#include "bsp.h"
#include <string.h>
YmSession g_ym;
void SVC_Ymodem_Reset(void)
{
    SVC_Update_Abort();
    memset(&g_ym, 0, sizeof(g_ym));
    g_ym.result = SVC_YM_IDLE;
}
uint16_t SVC_Ymodem_Crc16(const uint8_t *data, uint32_t size)
{
    uint16_t crc = 0;
    while (size--) {
        crc ^= (uint16_t)*data++ << 8;
        for (uint32_t i = 0; i < 8U; ++i)
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000U) ? 0x1021U : 0U));
    }
    return crc;
}
int SVC_Ymodem_Active(void)
{
    return g_ym.state >= YM_HEADER && g_ym.state <= YM_END;
}
/** @brief 在接收完整块之前保持 YMODEM 的字节所有权。 */
int SVC_Ymodem_BlockPending(void)
{
    return g_ym.used != 0U;
}
int SVC_Ymodem_Result(void) { return g_ym.result; }
void SVC_Ym_Send(uint8_t byte)
{
    if (!BSP_uartWrite(&byte, 1)) {
        SVC_Update_Abort();
        g_ym.state = YM_IDLE;
        g_ym.result = SVC_TIMEOUT;
    }
}
void SVC_Ym_Fail(int result)
{
    static const uint8_t cancel[] = {YM_CAN, YM_CAN, YM_CAN, YM_CAN};
    SVC_Update_Abort();
    g_ym.state = YM_IDLE;
    g_ym.used = g_ym.needed = 0;
    g_ym.result = result;
    (void)BSP_uartWrite(cancel, sizeof(cancel));
}
void SVC_Ymodem_Start(uint32_t now)
{
    SVC_Ymodem_Reset();
    g_ym.state = YM_HEADER;
    g_ym.result = SVC_YM_RECEIVING;
    g_ym.lastByte = g_ym.lastReply = now;
    SVC_Ym_Send(YM_C);
}
static void retry(void)
{
    uint32_t limit = g_ym.state == YM_HEADER ? APP_CFG_YM_HELLOS : APP_CFG_YM_RETRIES;
    if (++g_ym.retries > limit) { SVC_Ym_Fail(SVC_TIMEOUT); return; }
    SVC_Ym_Send(g_ym.state == YM_HEADER || g_ym.state == YM_END ? YM_C : YM_NAK);
}
int SVC_Ymodem_Input(uint8_t byte, uint32_t now)
{
    if (!SVC_Ymodem_Active() && g_ym.used == 0U &&
        !(g_ym.state == YM_DONE && byte == YM_SOH)) return 0;
    g_ym.lastByte = now;
    if (g_ym.drain) return 1;
    if (g_ym.used == 0U) {
        if (byte == YM_CAN) {
            if (++g_ym.cancels >= 2U) SVC_Ym_Fail(SVC_CANCELLED);
            return 1;
        }
        g_ym.cancels = 0;
        if (byte == YM_EOT) {
            if (g_ym.state == YM_DATA && g_ym.received == g_ym.fileSize) {
                g_ym.state = YM_EOT2; SVC_Ym_Send(YM_NAK);
            } else if (g_ym.state == YM_EOT2 || g_ym.state == YM_END) {
                g_ym.state = YM_END; SVC_Ym_Send(YM_ACK); SVC_Ym_Send(YM_C);
            } else retry();
            g_ym.lastReply = now;
            return 1;
        }
        if (byte != YM_SOH && byte != YM_STX) return 1;
        g_ym.needed = (uint16_t)((byte == YM_SOH ? 128U : APP_CFG_YM_BLOCK) + 5U);
    }
    g_ym.frame[g_ym.used++] = byte;
    if (g_ym.used == g_ym.needed) {
        uint16_t size = g_ym.needed - 5U;
        uint8_t *f = g_ym.frame;
        g_ym.used = g_ym.needed = 0;
        uint16_t crc = (uint16_t)((uint16_t)f[size + 3U] << 8 | f[size + 4U]);
        if ((uint8_t)(f[1] ^ f[2]) != 0xFFU || SVC_Ymodem_Crc16(f + 3, size) != crc) {
            if (SVC_Ymodem_Active()) retry();
        } else SVC_Ym_Packet(f[1], f + 3, size);
        /* Flash 擦写可能花费时间，以完成时刻启动下一等待窗口。 */
        g_ym.lastReply = BSP_millis();
    }
    return 1;
}
void SVC_Ymodem_Poll(uint32_t now)
{
    if (g_ym.used && now - g_ym.lastByte >= APP_CFG_YM_FRAME_MS) {
        g_ym.used = g_ym.needed = 0;
        g_ym.drain = 1;
    }
    if (g_ym.drain) {
        /* NOTE (截断帧)：先等线路静默，不能把残留数据里的 EOT 当成结束。 */
        if (now - g_ym.lastByte >= APP_CFG_YM_FRAME_MS + APP_CFG_YM_DRAIN_MS) {
            g_ym.drain = 0;
            g_ym.lastReply = now;
            if (SVC_Ymodem_Active()) retry();
        }
        return;
    }
    uint32_t interval = g_ym.state == YM_HEADER ? APP_CFG_YM_HELLO_MS : APP_CFG_YM_REPLY_MS;
    if (SVC_Ymodem_Active() && !g_ym.used && now - g_ym.lastReply >= interval) {
        g_ym.lastReply = now;
        retry();
    }
}
