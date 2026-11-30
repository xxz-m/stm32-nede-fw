/** @file bsp.h
 * @brief BSP 聚合接口；F103C8，裸机；仅此层接触 HAL/CMSIS 与寄存器。
 */
#ifndef BSP_H
#define BSP_H
#include <stdint.h>
/** @brief 注册生成代码初始化的 USART2 句柄，供 RS485 升级收发。 */
void BSP_bootInit(void *uart);
/** @brief 读取单调毫秒。 */
uint32_t BSP_millis(void);
/** @brief 有界轮询一个串口字节；无数据返回 0。 */
int BSP_uartRead(uint8_t *byte);
/** @brief 有界发送控制字或 ASCII 回复，返回是否发送完整。 */
int BSP_uartWrite(const void *bytes, uint16_t size);
/** @brief 读取受约束 Flash 地址；越界返回空指针。 */
const void *BSP_flashRead(uint32_t address, uint32_t size);
/** @brief 只允许擦除 App 与元数据页，擦后逐字确认。 */
int BSP_flashErase(uint32_t address, uint32_t pages);
/** @brief 半字写入并读回；奇数末字节补 FF，限制在调用方指定的 App 或元数据范围。 */
int BSP_flashProgram(uint32_t address, const uint8_t *data, uint32_t size, uint32_t end);
/** @brief 检测页 0～15 硬件 WRP，不修改选项字节。 */
int BSP_bootWriteProtected(void);
/** @brief 读取并消费 BKP_DR1 的一次性升级请求。 */
int BSP_bootConsumeRequest(void);
/** @brief 业务收尾及串口回复发送完成后，登记升级请求并复位；未来 App 须独立编译此实现。 */
void BSP_bootRequestUpgrade(void);
/** @brief 清理中断/外设，交接到已经由服务层校验的 App。 */
void BSP_bootJump(void);
#endif
