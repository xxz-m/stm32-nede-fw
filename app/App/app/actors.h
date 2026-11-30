/** @file actors.h
 * @brief 四个 AO 的构造/句柄及通知接口，启动统一由app.c执行；F103C8/QV，无 HAL 类型。
 */
#ifndef ACTORS_H
#define ACTORS_H
#include "qpc.h"
extern QActive *const AO_Node;
extern QActive *const AO_Heartbeat;
extern QActive *const AO_Rs485;
extern QActive *const AO_Sensor;
/** @brief 构造Node及其时间事件；事件队列和QACTIVE_START由app.c统一装配。 */
void Node_ctor(void);
/** @brief 在装配阶段构造AO和时间事件，清零心跳序号/上次故障总数；尚不启动队列。 */
void Heartbeat_ctor(void);
/** @brief 构造通信AO和时间事件，复位暂停/通知合并状态。 */
void Rs485_ctor(void);
/** @brief 构造Sensor及时间事件，建立驱动实例，等待后续事件推进初始化。 */
void Sensor_ctor(void);
/** @brief 合并DMA/EXTI通知，只投递Sensor事件；驱动解码在AO上下文执行。 */
void Sensor_spiSink(void);
/** @brief TIM2 采样时基到期通知，ISR 只投递采样事件。 */
void Sensor_sampleSink(void);
/** @brief RS485 完整段通知，只投递接收事件，解析在 AO 上下文。 */
void Sensor_rxSink(void);
/** @brief ISR 只投合并就绪通知；周期事件补偿通知队列满。 */
void Node_rxSink(void);
/** @brief 合并通信就绪通知并投递给RS485 AO；队列满时由周期事件兜底。 */
void Rs485_readySink(void);
#endif
