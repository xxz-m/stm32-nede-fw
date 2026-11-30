/** @file svc_ymodem.h
 * @brief Service 标准 YMODEM-CRC 单文件接收；F103C8，裸机轮询，独立实现。
 */
#ifndef SVC_YMODEM_H
#define SVC_YMODEM_H
#include <stdint.h>
enum { SVC_YM_RECEIVING = 100, SVC_YM_IDLE = 101 };
/** @brief 复位 RAM 会话，不修改 Flash；启动时由 App 装配调用。 */
void SVC_Ymodem_Reset(void);
/** @brief 开始新批次并请求 CRC 模式，不擦除 Flash。 */
void SVC_Ymodem_Start(uint32_t now);
/** @brief 输入一个字节；活动会话或最终头重传返回 1，否则交给命令解析。 */
int SVC_Ymodem_Input(uint8_t byte, uint32_t now);
/** @brief 推进超时、丢包重试及部分帧静默排空，不忙等。 */
void SVC_Ymodem_Poll(uint32_t now);
/** @brief 查询会话是否仍在接收。 */
int SVC_Ymodem_Active(void);
/** @brief YMODEM 正在读取剩余块字节，包含已安装后的结束头重传。 */
int SVC_Ymodem_BlockPending(void);
/** @brief 最近批次结果；0 为 Flash 校验及提交成功。 */
int SVC_Ymodem_Result(void);
/** @brief CRC16-XMODEM；初值 0，线上高字节在前。 */
uint16_t SVC_Ymodem_Crc16(const uint8_t *data, uint32_t size);
#endif
