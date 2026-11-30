/** @file app.c
 * @brief App层统一装配：AO优先级、静态队列与直接启动；STM32F103C8/QP 6.9.1 QV。
 */
#include "app.h"
#include "actors.h"
#include "bsp.h"
#include "svc_log.h"

/** @brief QP断言入口，由BSP实现；装配参数错误时保留现场供调试器检查。 */
void Q_onAssert(char const *const module, int loc);
Q_DEFINE_THIS_MODULE("app")

/* AO调度等级：数值越大越优先；由本装配文件统一规定，与NVIC中断优先级无关。 */
#define APP_NODE_PRIO       4U /* 调试命令及升级协调，优先处理控制事件。 */
#define APP_HEARTBEAT_PRIO  3U /* 心跳/故障统计，避免持续收数导致饥饿。 */
#define APP_SENSOR_PRIO     2U /* 采样及停采，升级时先于RS485排空处理。 */
#define APP_RS485_PRIO      1U /* 完整段回发/发送排空，每次有界处理。 */

/* 每个AO独立使用队列存储，统一在此装配；static保证整个运行期地址有效。 */
static QEvt const *l_nodeQueue[APP_CFG_AO_QUEUE_SIZE];
static QEvt const *l_heartbeatQueue[APP_CFG_AO_QUEUE_SIZE];
#if !APP_CFG_DEVICE_PROTOCOL && !APP_CFG_SCL3300_PROTOCOL
static QEvt const *l_rs485Queue[APP_CFG_AO_QUEUE_SIZE];
#endif
#if APP_CFG_ACCEL_ENABLE
static QEvt const *l_sensorQueue[APP_CFG_AO_QUEUE_SIZE];
#endif

const uint32_t App_firmwareVersion = APP_CFG_FW_VERSION;

/**
 * @brief main在QF_init/BSP_init之后调用一次，返回后进入QF_run调度循环。
 * @details 构造全部启用的AO -> 直接QACTIVE_START -> 注册BSP通知 -> 开放UART接收。
 *          QACTIVE_START参数依次为：AO、优先级、队列、队列槽数、栈地址、栈大小、初始参数。
 *          QV使用共享栈，因此栈地址/大小为0；本工程不传递初始转换参数。
 *          START会执行初始转换；普通事件由QF_run在当前处理返回后按就绪优先级调度。
 *          APP_CFG_ACCEL_ENABLE控制Sensor是否装配；心跳开关仅控制文本，不停止故障统计。
 */
void App_start(void)
{
    /* 1. 先建立实例、状态机和时间事件，避免初始转换引用尚未构造的其他AO。 */
    Node_ctor();
    Heartbeat_ctor();
#if !APP_CFG_DEVICE_PROTOCOL && !APP_CFG_SCL3300_PROTOCOL
    Rs485_ctor();
#endif
#if APP_CFG_ACCEL_ENABLE
    Sensor_ctor();
#endif

    /* 2. 在一处直接启动全部AO；等级由上方宏决定，调用先后不决定运行优先级。 */
    QACTIVE_START(AO_Node, APP_NODE_PRIO,
                  l_nodeQueue, Q_DIM(l_nodeQueue),
                  (void *)0, 0U, (QEvt *)0);

    QACTIVE_START(AO_Heartbeat, APP_HEARTBEAT_PRIO,
                  l_heartbeatQueue, Q_DIM(l_heartbeatQueue),
                  (void *)0, 0U, (QEvt *)0);

#if APP_CFG_ACCEL_ENABLE
    QACTIVE_START(AO_Sensor, APP_SENSOR_PRIO,
                  l_sensorQueue, Q_DIM(l_sensorQueue),
                  (void *)0, 0U, (QEvt *)0);
#endif

#if !APP_CFG_DEVICE_PROTOCOL && !APP_CFG_SCL3300_PROTOCOL
    QACTIVE_START(AO_Rs485, APP_RS485_PRIO,
                  l_rs485Queue, Q_DIM(l_rs485Queue),
                  (void *)0, 0U, (QEvt *)0);
#endif

    /* 3. 所有队列就绪后接入通知；ISR只投递事件，由拥有者AO处理业务。 */
    BSP_uartRxSetSink(Node_rxSink);
#if APP_CFG_SCL3300_PROTOCOL
    /* SCL3300 协议模式下 USART2 归 Sensor 独占：它收发协议帧。 */
    BSP_rs485SetSink(Sensor_rxSink);
#elif APP_CFG_DEVICE_PROTOCOL
    BSP_rs485SetSink(Sensor_spiSink);
#else
    BSP_rs485SetSink(Rs485_readySink);
#endif
#if APP_CFG_ACCEL_ENABLE
    BSP_spiSetSink(Sensor_spiSink);
#endif
#if APP_CFG_SCL3300_ACTIVE
    BSP_sampleTimerSetSink(Sensor_sampleSink);
#endif

    /* 4. 最后开放UART接收，防止中断通知未构造/未启动的AO。 */
    BSP_startIO();
    LOG_I("app: version=%lu cpu=72000000 qp=100Hz hal=1000Hz", (unsigned long)App_firmwareVersion);
#if APP_CFG_DEVICE_PROTOCOL
    LOG_I("actors: node heartbeat sensor; uart1=115200 uart2=device config");
#else
    LOG_I("actors: node heartbeat rs485; sensor=%u; uart1=115200 uart2=%lu auto-direction",
          (unsigned)APP_CFG_ACCEL_ENABLE, (unsigned long)APP_CFG_RS485_BAUD);
#endif
}
