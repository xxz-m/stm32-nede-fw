/** @file bsp.h
 * @brief BSP 公共聚合接口；F103C8、QP/C QV；不暴露 HAL 或应用类型。
 */
#ifndef BSP_H
#define BSP_H
#include "app_config.h"
#include <stdint.h>
#include <stdbool.h>
#define BSP_TICKS_PER_SEC APP_CFG_QP_HZ
typedef void (*BspSink)(void);
typedef struct
{
    uint16_t size; /**< 当前段有效字节数。 */
    uint8_t data[APP_CFG_RS485_FRAME_SIZE]; /**< 完整二进制段，允许00/FF，不按字符串解释。 */
} BspFrame;
typedef struct
{
    uint32_t rxFrames; /**< 已封段接收数量。 */
    uint32_t rxBytes; /**< 成功封段的有效接收字节数。 */
    uint32_t txFrames; /**< UART TC完成的发送段数。 */
    uint32_t txBytes; /**< UART TC完成的发送字节数。 */
    uint32_t rxDrops; /**< 接收超长/拥塞/恢复导致的丢弃段数。 */
    uint32_t txDrops; /**< 发送队列拒绝/恢复导致的丢弃段数。 */
    uint32_t errors; /**< 串口/DMA及接收游标异常累计数。 */
} BspRs485Stats;
/** @brief 在 HAL/外设初始化前设置 App 的向量表。 */
void BSP_vectorInit(void);
/** @brief 初始化 QP 时基和 BSP 状态，接收由装配点最后开启。 */
void BSP_init(void);
/** @brief 单调毫秒，仅清醒运行，不引入 STOP。 */
uint32_t BSP_uptimeMs(void);
/** @brief 读取HAL毫秒与TIM1的1MHz子计数，返回uint32微秒，自然回绕约71.6分钟。 */
uint32_t BSP_uptimeUs(void);
/** @brief 微秒级忙等（上限 1 ms）；只用于片选等短间隔，不用它代替事件推进。 */
void BSP_delayUs(uint16_t us);
/** @brief 初始化 TIM2 采样时基（不启动）；TIM2 由 BSP 独占，不在 .ioc 里。 */
void BSP_sampleTimerInit(void);
/** @brief 按 hz 启动采样时基，每次到期调用一次 sink；非法频率返回 false。 */
bool BSP_sampleTimerStart(uint32_t hz);
/** @brief 停止采样时基并清掉待处理的更新标志。 */
void BSP_sampleTimerStop(void);
/** @brief 注册时基到期通知；回调在 ISR 上下文，只允许投事件。 */
void BSP_sampleTimerSetSink(BspSink sink);
/** @brief 注册就绪通知，BSP 不认识任何 AO。 */
void BSP_uartRxSetSink(BspSink sink);
/** @brief 注册RS485就绪通知，由App在开放接收前完成接线。 */
void BSP_rs485SetSink(BspSink sink);
/** @brief 开放接收前重设 USART2 波特率；失败返回 false。 */
bool BSP_rs485SetBaud(uint32_t baud);
/** @brief 系统普通复位，用于地址/波特率回填完成之后。 */
void BSP_systemReset(void);
/** @brief AO 装配完成后才允许接收与通知。 */
void BSP_startIO(void);
/** @brief USART1 非阻塞读出一个字节。 */
bool BSP_uartRead(uint8_t *byte);
/** @brief 原子入队一段 ASCII；不足时整条丢弃并计数。 */
bool BSP_logTryWrite(const char *text);
/** @brief 与移植日志服务兼容的入队接口。 */
void BSP_logWrite(const char *text);
/** @brief 调试输出排空状态及累计丢弃数量。 */
bool BSP_debugIdle(void);
/** @brief 返回因调试发送队列空间不足丢弃的累计整条文本数。 */
uint32_t BSP_logDropped(void);
/** @brief SPI1全双工DMA单事务异步接口；缓冲由BSP复制，不在调用方等待。 */
void BSP_spiInit(void);
/** @brief 注册SPI/传感器EXTI的合并通知函数；通知不携带解析后的样本。 */
void BSP_spiSetSink(BspSink sink);
/** @brief 复制size字节并启动全双工DMA；先装RX再装TX，true接受，false未启动。 */
bool BSP_spiStart(const uint8_t *tx, uint16_t size);
/** @return 0仍在传输，1已复制结果，-1出错；CS只在末位完成后释放。 */
int BSP_spiTake(uint8_t *rx, uint16_t size);
/** @brief AO上下文取消并恢复SPI配置，释放片选。 */
void BSP_spiCancel(void);
/** @brief 只读PB0的DRDY电平，不在ISR中访问传感器协议。 */
bool BSP_accelDataReady(void);
/** @brief SPI1错误IRQ及DMA完成/错误IRQ只记录状态并通知。 */
void BSP_spiIRQ(void);
/** @brief 只处理两路完成/错误标志并通知AO，最终BSY检查和释放片选留给Take。 */
void BSP_spiDmaIRQ(void);
/** @brief EXTI回调仅通知Sensor，不读取寄存器或解析。 */
void BSP_accelIRQ(uint16_t pin);
/** @brief 非阻塞读取一个完整接收段，数据按值交接。 */
bool BSP_rs485Read(BspFrame *frame);
/** @brief 整段复制到 DMA 发送队列，忙时不等待。 */
bool BSP_rs485Write(const uint8_t *data, uint16_t size);
/** @brief AO上下文查询是否可入队一段，满时延后重试，不增加丢弃计数。 */
bool BSP_rs485CanWrite(void);
/** @brief AO 周期推进错误恢复及发送，不在 ISR 中等待。 */
void BSP_rs485Poll(void);
/** @brief 暂停新接收并排空既有发送，供升级收尾。 */
void BSP_rs485Quiesce(void);
/** @brief 解除暂停；无在途发送时登记重启接收请求，后续Poll执行。 */
void BSP_rs485Resume(void);
/** @brief 返回无在途发送、无排队发送且无待恢复动作的排空状态。 */
bool BSP_rs485Idle(void);
/** @brief 短临界区内复制通信累计统计快照，避免ISR更新造成字段不一致。 */
void BSP_rs485Stats(BspRs485Stats *stats);
/** @brief USART2 IRQ USER CODE 前置入口，完整处理 IDLE 包括整缓冲边界。 */
void BSP_rs485IdleIRQ(void);
/** @brief DMA RX IRQ 前置检测，双标志积压时拒绝损坏接收段。 */
void BSP_rs485DmaRxIRQ(void);
/** @brief 收尾及回复已排空后写一次性请求并软件复位。 */
void BSP_bootRequestUpgrade(void);
/** @brief 在开放串口DMA之前应用已校验的 USART2 波特率，单位 bps。 */
bool BSP_deviceBaud(uint32_t baud);
/** @brief 配置回填发完或故障收尾后请求普通 MCU 复位。 */
void BSP_deviceReset(void);
/** @brief 屏蔽或恢复新命令接收，发送队列继续工作；屏蔽时丢弃残留接收段。 */
void BSP_rs485BlockCommands(bool blocked);
/** @brief 暂缓启动新的 TX DMA，保留待发队列及在途帧。由 AO 成对开启和解除。 */
void BSP_rs485HoldTx(bool held);
/** @brief SCL3300 采集期间周期性暂停新帧发送，等待停止命令。 */
void BSP_rs485SetStopWindows(bool enabled);
/** @brief 在采样事件中及时推进窗口到期，减小恢复发送的延迟。 */
void BSP_rs485PollStopWindow(void);
/** @brief 丢弃尚未发起 DMA 的发送段，保留在途段到 UART TC。 */
void BSP_rs485DiscardQueuedTx(void);
/** @brief 允许在已排队的最后一段 UART TC 中断中立即恢复命令接收。 */
void BSP_rs485ReceiveAfterTx(void);
/** @brief 登记取消RS485在途和排队发送，下一次Poll执行恢复。 */
void BSP_rs485Abort(void);
/** @brief 返回USART线上移位是否完成，供取消DMA后的总线收尾使用。 */
bool BSP_rs485WireIdle(void);
/** @brief 读取独立版配置页的半字，页号0/1，word为半字偏移。 */
uint16_t BSP_configFlashRead(uint8_t page, uint8_t word);
/** @brief 发起配置页擦除，true表示已提交硬件，完成情况由Poll查询。 */
bool BSP_configFlashErase(uint8_t page);
/** @brief 发起配置页半字写入，word为半字偏移，value为原始值。 */
bool BSP_configFlashProgram(uint8_t page, uint8_t word, uint16_t value);
/** @brief 查询在途配置擦写；0忙，1完成，-1失败。 */
int BSP_configFlashPoll(void);
#endif
