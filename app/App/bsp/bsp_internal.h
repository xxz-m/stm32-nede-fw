/** @file bsp_internal.h
 * @brief BSP 内部接线；F103C8、QV；仅 BSP 文件可包含 HAL。
 */
#ifndef BSP_INTERNAL_H
#define BSP_INTERNAL_H
#include "bsp.h"
#include "stm32f1xx_hal.h"
extern UART_HandleTypeDef huart1, huart2;
extern DMA_HandleTypeDef hdma_usart2_rx, hdma_usart2_tx;
/** @brief 保存并恢复原中断屏蔽，仅保护有界缓冲操作。 */
static inline uint32_t BSP_lock(void)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    return mask;
}

/** @brief 恢复先前PRIMASK，保留调用前已有的中断屏蔽状态。 */
static inline void BSP_unlock(uint32_t mask)
{
    __set_PRIMASK(mask);
}

/** @brief 复位USART1接收/日志环与故障状态；此时尚不开启接收。 */
void BSP_debugInit(void);
/** @brief 清串口溢出标志并装载单字节中断接收，启动失败登记恢复请求。 */
void BSP_debugStart(void);
/** @brief 接收字节存入静态环，立即重装接收并通知Node，不在ISR组行。 */
void BSP_debugRxIRQ(void);
/** @brief UART TC后释放本批日志缓冲并启动下一连续块，保持环形队列所有权。 */
void BSP_debugTxIRQ(void);
/** @brief ISR只登记调试口恢复并通知，HAL恢复留给AO上下文。 */
void BSP_debugErrorIRQ(void);
/** @brief 清空RS485收发槽、统计和暂停/故障状态，尚不开启接收。 */
void BSP_rs485Init(void);
/** @brief 开启USART2接收与循环DMA并使能IDLE；失败时登记有界恢复请求。 */
void BSP_rs485Start(void);
/** @brief HT/TC中断只收取有效接收增量；发送/暂停/恢复期间不接受本地回显。 */
void BSP_rs485RxIRQ(void);
/** @brief UART TC后释放发送槽，恢复接收并通知AO，防止本地回显循环回发。 */
void BSP_rs485TxIRQ(void);
/** @brief 记录错误并停止接收，当前半段标为无效，后续Poll统一恢复。 */
void BSP_rs485ErrorIRQ(void);
#endif
