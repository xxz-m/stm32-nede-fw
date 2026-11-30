# App QP/C 6.9.1 + QV 集成说明

本说明只针对 `app/`。默认独立验证从 `0x08000000` 启动；产品 IAP 地址只通过构建脚本的 `--iap` 显式启用。工程入口、输出和验收见 `README.md`。

## 来源和边界

框架来源为 `E:/stm32/sensor-node-fw/sensor-node-fw`，读取 `App/app` 装配/信号/优先级、AO、`App/service/svc_log.*`、BSP 异步串口与恢复脚本组织方式。QP 目录整体复制，保留许可、版本与 AC6/GCC 兼容 NOTE；没有修改 QP 内核/端口。源工程保持只读，不复制其业务配置、凭据、历史文档或其它硬件模块。

新 App 以 STM32CubeMX 6.15.0 / STM32Cube FW_F1 V1.8.7 独立生成 F103C8 的 Core、HAL/CMSIS、xB 启动和 Keil 工程；没有从 RCT6 工程继承容量或向量。QP 许可说明见 `Qpc/README.md`，厂商库许可证保留在 Drivers 各组件。

## 接入点

1. `main.c` USER CODE 1 在 HAL 开启时基前调用 `BSP_vectorInit()`，按本次构建基地址设置 VTOR。
2. CubeMX 自己完成时钟、GPIO、DMA、USART 初始化。HAL 时基是 TIM1，生成的 TIM 回调递增 HAL tick。
3. USER CODE 2 执行 `QF_init() → BSP_init() → App_start() → QF_run()`。BSP 在 QV 初始化重设优先级后，重新设置 UART/DMA=5、TIM1/SysTick=15，将 SysTick 配为100 Hz。
4. `app.c` 集中定义 AO 优先级和静态队列。SCL3300 独立版启动 Node、Heartbeat、Sensor（4/3/2），USART2 由 Sensor 独占。先构造全部启用的 AO，再调用 QACTIVE_START、注册 BSP 通知、开放 I/O。无动态内存或事件池。
5. `SysTick_Handler` USER CODE 调用 `QF_TICK_X`，不递增 HAL tick；HAL TIM1保持1 kHz。`QV_onIdle()` 只使用端口 `QV_CPU_SLEEP()`。
6. USART2 USER CODE 前置 IDLE，DMA6 USER CODE 前置整圈积压检查；HAL 自己完成标准 HT/TC/错误分派。所有自研 UART HAL 回调在 `App/bsp/bsp.c`，通过注册 sink 投递合并静态事件，10 ms AO 定时器负责丢通知后备与有界恢复。
7. SPI1 使用 BSP 唯一的 DMA 事务引擎（模式 0、2.25 MHz、RX 通道 2/TX 通道 3、普通模式、IRQ 优先级 5）。`.ioc` 禁止生成 SPI1/DMA2/DMA3 handler 及 HAL IRQ 调用，三个强定义在 `bsp_spi.c`。SPI1 IRQ 处理错误。DMA ISR 维护完成或错误状态并通知，AO 检查两路计数及 TXE/BSY 后释放 PA4/CS。
8. PB0/DRDY=EXTI0上升沿，PB1/INT2和PB10/INT1使用双边沿EXTI以兼容INT_POL；生成handler调用HAL_GPIO_EXTI_IRQHandler，唯一HAL_GPIO_EXTI_Callback在bsp.c，转给BSP注册sink。DMA与EXTI都合并为Sensor事件；10ms定时器只作后备。QF_init后复核SPI/DMA2/3/EXTI0/1/15_10优先级均5。外部同步接口仅配置芯片寄存器，不改变GPIO方向。
9. ADXL355统一为drv_adxl355.c/.h一组驱动，头文件集中寄存器定义/配置/公开API，实现文件按职责分节并以static封装内部函数；库不引用QP/HAL，单实例归Sensor AO。请求仅入队一个操作，Step有界推进，结果显式TakeResult；完整配置在standby下写入并读回，热更新HPF不清FIFO。详细寄存器表/API契约和故障码维护在README。

10. `App/app/sensor.c` 集中构造唯一 Sensor AO，在文件内通过宏选择 V0.4 命令采集、旧高速自动上报或低速 ASCII 验证。V0.4 主状态机、配置、回包、采集按节组织。上电报告后待命，采集期间由 DRDY/INT/DMA 推进 FIFO，10 ms 时间事件负责后备及 Flash 分步提交。采集期间 AO 在波形帧之间处理复位寄存器，周期性暂缓新的 TX DMA 以预留接收时间。UART TC 结束在途帧后才开放接收，复位回填也以 TC 为完成依据。USART1 为 115200，USART2 的 `.ioc` 为 460800，V0.4 在开启 RX DMA 前应用配置波特率。微秒快照沿用 HAL TIM1，时间戳根据所选 ODR 的名义周期重建，详见 README。
11. SCL3300 版由 `App/app/sensor_scl3300.c` 实现 Sensor AO，独占 USART2 二进制协议收发。TIM2 采样事件启动首帧，SPI DMA 事件推进其余帧，10 ms 时间事件保留后备推进。BSP 初始化时屏蔽 PB0/PB1/PB10 的 ADXL355 通知中断。SPI CRC8 和 RS485 CRC16 使用半字节查表，周期心跳和采集统计使用 `LOG_I_FIELDS` 直接组装数值字段，降低日志格式化占用的调度时间。
12. Sensor AO 持有 `sensor_scl3300_monitor` 的布防、待触发、上报、排空和再布防状态。有限监听上报与问询共用定长补零。UART TC 通过 Sensor 事件推进排空，10 ms 事件提供后备，数据队列空后才发监听完成状态。停止时保留在途帧，丢弃未发波形，发完状态 `02` 后恢复普通命令接收。
13. `sensor_scl3300_config` 在 Sensor AO 中管理配置事务。上电先读 `svc_device_store` 的双页记录，再配置 USART2 并按保存的模式初始化传感器。配置期间屏蔽新命令，10 ms 事件分步推进页擦除、半字编程与读回，模式修改在读回芯片 CMD 后开始保存。通信配置回填完成以 UART TC 和发送计数共同确认，正常完成后复位。配置页限独立版使用。

应用与服务层不包含 HAL/CMSIS，BSP 不包含应用 AO 头。全层只共享配置宏和无硬件类型的 BSP 接口。调试输出经 `svc_log` 入 USART1 中断发送环，TC 完成前不复用发送数据。GCC 的 `_sbrk` 明确拒绝分配，AC6 使用零堆 MicroLIB。

## 再生成与恢复

先在 `app.ioc` 修改硬件配置，再用 CubeMX Generate Code。不要手改生成代码中的外设初始化。生成后在工作区根目录运行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File app/App/tools/apply_qp_to_keil.ps1
```

Python 实现幂等执行以下工作：AC6/MicroLIB/QV 宏、自动发现各层源文件与头目录、QP 排除 QK/QXK、默认独立链接配置、After Build、USER CODE 接线、中文源码 BOM。工具测试目录始终排除，避免 fake HAL/QP 头污染真实固件。保留空 `MDK-ARM/project.uvmpw`；`.uvoptx` 和 `.uvguix.*` 由 µVision 维护，不进版本管理。

本机 CubeMX CLI 会生成重复 `Application/User` 组并把绝对路径错误拼入相对引用；恢复脚本从实际 Core 文件重建该组，不修改 HAL/CMSIS 生成内容。After Build 的 Stop on Exit Code 使用 `>=1`（XML值2），值1实际代表 `>=0`，会把成功命令计作构建错误。

已实际执行一次再生成和恢复，早期Core全部C/H字节与生成前一致；本轮高速配置再生成仅允许USART2波特率跟随.ioc变化，其余生成区仍与既有基线一致；连续恢复两次工程字节一致。`check_project.py` 检查引用、BOM、CRLF、层依赖、恢复幂等及源 QP 一致性。该入口还自动运行`check_readability.py`检查App自研四层的语句/分支结构、变量声明、枚举和函数说明；每次修改后仍须按流程人工通读命名、边界与注释内容。有新增层目录时，脚本按 app/app_command/service/driver/component/bsp 自动发现 C 和头文件。

## 两种构建及验证边界

默认 Keil 与命令行无 `--iap` 使用 62 KiB 程序区、末尾 2 KiB 配置、20 KiB RAM，IAP BOOT 不可用。显式 IAP 使用 47 KiB App、1 KiB 元数据和 BKP 请求复位。内存脚本、VTOR 与 `APP_CFG_IAP_ENABLE` 由同一次构建选项配套选择。

本机测试用最小假 HAL 寄存器与 IRQ 输入，编译生产 BSP 的接收缓冲/串口代码、真实 Service、三个 AO 和真实 QP 调度；未复制生产算法成 Python 模型。另用现有 Bootloader 原始 C 的 Flash/YMODEM 模拟端口验证 IAP 与 SWD 元数据。模拟不覆盖 Cortex-M 指令执行、NVIC时序、电气、真实 DMA 或 BKP/复位。正式实板状态统一登记 `README.md`。

ADXL355扩展增加真实SPI DMA BSP、Driver、Sensor AO和格式化测试；只在模拟端口注入DMA标志/寄存器响应/DRDY/错误，生产SPI状态和有符号转换共用。原串口回归使用ACCEL_ENABLE=0保持独立断言，另以ACCEL_ENABLE=1分别构建低速ASCII和高速FIFO的独立/IAP模拟，验证四AO整链路。手册来源、供电澄清、错误码、资源和实际验证记录统一维护README，不复制图片或PDF到工程。
