/** @file app_signals.h
 * @brief App 信号按 AO 分段；F103C8/QV，每段32个。
 */
#ifndef APP_SIGNALS_H
#define APP_SIGNALS_H
#include "qpc.h"
enum AppSignals
{
    NODE_SIG_BASE = Q_USER_SIG, /**< Node信号段起点，等于QP首个用户信号。 */
    NODE_RX_SIG = NODE_SIG_BASE, /**< 调试字节已到达，由ISR合并通知Node。 */
    NODE_TICK_SIG, /**< Node的10ms后备事件，推进收字节及升级收尾。 */
    NODE_COMM_IDLE_SIG, /**< RS485确认既有发送排空，通知Node继续升级收尾。 */
    NODE_SIG_END = NODE_SIG_BASE + 32, /**< Node信号段上界，预留32个编号。 */
    HEARTBEAT_SIG_BASE = NODE_SIG_END, /**< 心跳信号段起点。 */
    HEARTBEAT_TICK_SIG = HEARTBEAT_SIG_BASE, /**< 心跳周期到期，读取统计并按配置打印。 */
    HEARTBEAT_PAUSE_SIG, /**< 进入暂停态并撤销周期定时器。 */
    HEARTBEAT_RESUME_SIG, /**< 恢复运行态并重新装载周期事件。 */
    HEARTBEAT_SIG_END = HEARTBEAT_SIG_BASE + 32, /**< 心跳信号段上界，预留32个编号。 */
    RS485_SIG_BASE = HEARTBEAT_SIG_END, /**< 通信信号段起点。 */
    RS485_READY_SIG = RS485_SIG_BASE, /**< 接收段/发送完成等通信状态有更新。 */
    RS485_TICK_SIG, /**< 10ms通信后备事件，推进恢复和发送。 */
    RS485_QUIESCE_SIG, /**< 升级前停止新接收，等待既有TX队列排空。 */
    RS485_RESUME_SIG, /**< 收尾超时后恢复通信。 */
    RS485_SIG_END = RS485_SIG_BASE + 32, /**< 通信信号段上界，预留32个编号。 */
    SENSOR_SIG_BASE = RS485_SIG_END, /**< 采样信号段起点。 */
    SENSOR_TICK_SIG = SENSOR_SIG_BASE, /**< 10ms驱动超时/初始化和打印后备事件。 */
    SENSOR_SPI_SIG, /**< SPI DMA/传感器EXTI合并通知，驱动仍由AO推进。 */
    SENSOR_SAMPLE_SIG, /**< TIM2 采样时基到期，发起一组采样。 */
    SENSOR_RX_SIG, /**< RS485 收到完整段，交给协议会话解析。 */
    SENSOR_PAUSE_SIG, /**< 暂停采样并取消在途SPI事务。 */
    SENSOR_RESUME_SIG, /**< 重新初始化传感器并恢复采样。 */
    SENSOR_SIG_END = SENSOR_SIG_BASE + 32, /**< 采样信号段上界，预留32个编号。 */
    MAX_SIG = SENSOR_SIG_END /**< 所有应用信号上界。 */
};
#endif
