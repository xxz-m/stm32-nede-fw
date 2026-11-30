/** @file svc_ymodem_internal.h
 * @brief Service 内部接收状态；F103C8，裸机；仅同模块文件使用。
 */
#ifndef SVC_YMODEM_INTERNAL_H
#define SVC_YMODEM_INTERNAL_H
#include "svc_ymodem.h"
#include "svc_update.h"
enum { YM_SOH = 1, YM_STX = 2, YM_EOT = 4, YM_ACK = 6, YM_NAK = 21,
       YM_CAN = 24, YM_C = 67 };
typedef enum { YM_IDLE, YM_HEADER, YM_DATA, YM_EOT2, YM_END, YM_DONE } YmState;
typedef struct {
    YmState state;
    int result;
    uint8_t frame[APP_CFG_YM_BLOCK + 5U], previous[APP_CFG_YM_BLOCK];
    uint16_t used, needed, previousSize;
    uint8_t expected, previousNumber, cancels, retries, drain;
    uint32_t fileSize, received, lastByte, lastReply;
} YmSession;
extern YmSession g_ym;
/** @brief 输出控制字，端口失败时使当前安装事务失效。 */
void SVC_Ym_Send(uint8_t byte);
/** @brief 中止会话并保留可查询的错误码。 */
void SVC_Ym_Fail(int result);
/** @brief 处理已通过 CRC 的完整数据包。 */
void SVC_Ym_Packet(uint8_t number, const uint8_t *data, uint16_t size);
#endif
