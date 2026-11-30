# QP/C 6.9.1（QV 内核）接入说明

2026-10-31（#176，用户调整）：历史首条立即FIFO，后续从上一条发布终态起每10秒一条；有历史、采样/保存或发送完成待持久确认时保持在线。清空并确认后按最后一次发布成功后的10秒通信窗口及0D期限收尾；补传120秒无发布进展则保留记录、有界下线。取代旧的“60秒补传、首条10秒后可关电”口径，见 [[14-低功耗方案#7.9 历史10秒补传、清空后下线（2026-10-31）]]。

2026-10-31（#175）：用户确认当前板不使用I2C，默认APP_CFG_I2C_ENABLE=0；BSP新增互斥的bsp_i2c_disabled.c释放CubeMX启动I2C，关闭IRQ/时钟、PB6/PB7模拟。原bsp_i2c.c及IOC保留，宏1可恢复；Core/Drivers/Qpc不改，时钟故障回退不重新启用已禁用I2C。恢复脚本自动加入BSP组，116引用/缺失0；当前L1 0 error/0 warning，Flash132832 B/RAM33176 B、BIN132840 B。验证见第14篇§3.7。

2026-10-31（#174）：在#173基线上增加System/BSP只读拒睡诊断，未新增生产源或IRQ，工程仍115引用/缺失0。启动增加`diag_ms=10000`，已有清醒期System检查每10秒输出`power: wait`；STOP不新建定时器，宏`APP_CFG_STOP_DIAG_ENABLE=0`关闭。当前Keil全量0 error/0 warning，Flash138948 B/RAM33200 B、BIN138952 B；用户反馈约15mA的根因尚待新日志，判读见第14篇§3.6。再生成流程不变。

2026-10-31（#173）：新增BSP内部`bsp_power_io.c/h`，只在原STOP准入通过后保存GPIO与外设门控、切换睡眠配置，醒后在有界主时钟恢复前还原；未知已配置输出/上下拉输入、SWD/RTC/按键/电源/片选保持。静态时钟/引脚配置仍由`.ioc`定义，本轮只增加运行期STOP配置，不手改Core/Drivers/Qpc或IOC。新增源码已通过`apply_qp_to_keil.ps1`自动加入BSP组，115引用/缺失0；Keil全量0 error/0 warning，Flash138204 B/RAM33184 B、BIN138208 B。`APP_CFG_STOP_IO_ENABLE=0`用于同板对照回退；再生成后仍运行恢复脚本及第14篇§3.5回归。

2026-10-29（#172，用户确认）：APP_CFG_STOP_DEBUG_WINDOW_ENABLE默认0，无任务且原准入满足即STOP；置1恢复开机/PB15唤醒120秒调试窗口，时长宏保留。仅App配置和System逻辑，无IRQ/IOC/集成结构改变。默认0全量L1 0 error/0 warning，Flash136456 B/RAM33128 B、BIN136464 B，L3 114引用/缺失0；主机stop_test.ps1及-DebugWindow均通过4协调/6硬件/1 Node/6队列组。新默认BIN尚未烧录，验收见第14篇§7.8。

2026-10-29（#171，用户确认）：启动只读Flash恢复由SPI DMA完成通知加速，替代旧纯轮询约定。`.ioc`显式启用DMA1_Channel2/3 IRQ优先级5，关闭自动handler生成；入口在bsp_spi_transfer.c，BSP_spiInit重申优先级/使能，App注入Store_spiSink。Core/Qpc不改，RX完成/TX或RX错误只投事件，Sensor仍轮询；原10ms后备、100Hz QP/1kHz HAL保持。生产880扇区模型历史50430→2026ms（非实板），L1 0 error/0 warning、Flash136444 B/RAM33128 B、BIN136448 B；L3 114引用/缺失0、XML/CRLF合法，新增测试BOM1。CubeMX再生成必须保留两IRQ优先级5且不生成重复handler，执行恢复脚本及第14篇§7.7回归；本轮未对工作区再生成Core。

2026-10-29（#170）：认证只读核验按实机CME4反馈/手册示例改为AT+MQTTAUTH=1?；历史启动前及待通知不声明空闲，新增受限频率准备日志。测试history_test.ps1新增-Stop，真实Store冷启动模型尊重撤销定时器。无新增生产源或硬件配置，L3 114引用/缺失0、XML/CRLF/BOM符合；当前L1 0 error/0 warning，Flash135696 B/RAM33112 B、BIN135704 B。实机观察只属于旧#169，#170尚未烧录，验收见第14篇§7.6。

2026-10-29（#169）：发布集合精简为槽1/report和槽5/command/reply，ML307C新增内部SCAN/PRUNE/VERIFY动作，核验11步/完整迁移20步；无新增生产源文件，测试新增modem_publish_routes_test.c不进入MDK。当前全量L1 0 error/0 warning，Flash135468 B/RAM33112 B、BIN135472 B；L3 114引用/缺失0、XML/CRLF合法，新测试中文BOM补1。Core/Drivers/Qpc/IOC/IRQ/时基不改，验收见第14篇§7.5与#169。

2026-10-29（#168）：App首条立即FIFO、后续60秒，4G关电准备历史/本批保存，冷RTC例外先联网校时；无新增源文件/集成配置。当前全量L1：0 error/0 warning，Flash134664 B/RAM33104 B、BIN134672 B；L3 114引用/缺失0、XML/CRLF/BOM符合。以下旧构建尺寸为历史；验收见第14篇§7.4与#168。

2026-10-29（#167）：ML307C新增内部`modem_ml307c_verify.*`及`modem_ml307c_verify_parse.c`，恢复脚本自动纳入Component分组，114引用/缺失0。默认先只读核验持久配置并等通道1在线，一致时跳过配置写入/RESET；失败回退原17步，开关为`APP_CFG_MODEM_STARTUP_VERIFY_ENABLE`。按用户确认正常在线10秒，0D及有界收尾保留。未改Core/Drivers/Qpc/IOC/IRQ/时钟，参数与历史格式不变；验证见第14篇及#167。 当前L1 Flash134096 B/RAM33096 B、BIN134104 B，0 error/0 warning；初次沙箱内armasm启动因DLL重定位失败，沙箱外重新全量编译通过。

## 当前48MHz/STOP接入（2026-10-28，#163）

2026-10-28 #166：周期恢复后的联网预算已修正为先更新电源单调时间再Wake，避免OFF停轮询后用睡前旧时刻建立预算；主机验到下一拍及600ms启动/AT推进。当前L1 Flash127224 B/RAM33096 B，BIN127232 B，0 error/0 warning；以下#165/#164尺寸为历史，本次不改集成配置/Qpc/RTC，实板周期与STOP验收继续见第14篇。

2026-10-28 #165：修复清醒Activity向所有低优先级AO反复广播RESUME导致的队列放大；加入每AO待发/在途位和消费确认，满队列有界重试、确认齐全才允许下一次准备。准备消息改为独立分配/有界投递，部分失败取消，Qpc不改、生产队列未扩大。新增`stop_queue_test.c`按QV最大优先级及实际容量建模，修复前复现Sensor9位置满后的`qf_actq:110`；修复后6组通过，包括100次活动、100次唤醒、满队列恢复/准备与时钟故障回退。最新L1 Flash127212 B/RAM33096 B、BIN127216 B，0 error/0 warning；#164及下方尺寸为历史。运行第14篇§3.4及新队列用例后重新烧录验收。

2026-10-28 #164修正启动顺序：用户实板#163触发`qf_time:400`。QP在ENTRY之前会以0号事件查询父状态，新增电源包装器原先错误地在查询中启动过程定时器。当前四个AO对内部查询/INIT/EXIT只委托原状态，不执行额外电源逻辑；ENTRY及外部业务事件保持原设计。主机替身补0号查询和arm前置条件后，修复前复现Store`sig=196 ctr=1 first=1`，修复后通过。Qpc及48MHz/STOP配置不改；新L1 Flash126720 B/RAM33088 B、BIN126728 B，0 error/0 warning。重新烧录实板确认`actors`与`boot ok`后继续第14篇验收。

用户明确授权并先更新AGENTS §5.2：QV空闲钩子可调用BSP睡眠入口；Qpc源码保持不动，不新增调度器。新增`app_power.*`、`system_power.*`、`bsp_power.*`及`bsp_clock.c`自动纳入工程，共112引用/缺失0。System收集带epoch的AO投票，BSP只持有许可/截止点；按需撤销时间事件，最终在QV原子空闲上下文通过QP公共API及硬件复核后STOP。

实际用本机STM32CubeMX在临时工程生成并比对，回填`SystemClock_Config`的PLL×6/Flash等待1、GPIO初始化和引脚宏；原USER CODE逐块保留。`.ioc`为48MHz/ADC除4、PB15双边沿及RTC_Alarm优先级5；必须保留`SH.GPXTI15.0=GPIO_EXTI15`和`ConfNb=1`。两唤醒IRQ禁用自动handler生成，由BSP提供强入口，已在第二次干净生成中确认无重复ISR。Core仅含CubeMX生成差异，自研睡眠代码全部在App。

再生成后运行`powershell -NoProfile -ExecutionPolicy Bypass -File sensor-node-fw/App/tools/apply_qp_to_keil.ps1`，核对XML/CRLF/BOM和112引用，再做Keil全量编译及第14篇§3.4回归。SysTick运行100Hz、TIM1运行1kHz，STOP时暂停；唤醒有界恢复48MHz并补偿单调毫秒，不补发睡眠QP节拍。`APP_CFG_STOP_ENABLE=0`为48MHz普通WFI回退，两配置均实编译0 error/0 warning；最终BIN为默认1。未烧录/测电流。

2026-10-17阶段B（#159）：新增`App/app/ble_power.*`、`App/driver/drv_scl3300_power.*`和`drv_w25q32_power.*`，恢复脚本自动收录，无需手改工程组。当前108引用/缺失0，中文C/H/PS1补BOM；Core/Drivers/Qpc、IOC/IRQ/SysTick/TIM1均未改，MCU继续WFI。Sensor停采态仍用原20ms节拍取回在途SPI并进入睡眠；Ble空闲关闭PB1，BSP隔离PA2/3，按键恢复引脚/波特率/接收和sink。CubeMX再生成后仍执行恢复脚本、Keil L1及`workflow_test.ps1 -Backend ML307C -Devices`，实际结果见#159及第14篇；这不是STOP接入。

2026-10-17 PB8 EN（#157）：用户确认当前ML307C-DTU 6脚EN直连PB8/`NB_RESET`，低/悬空通电、高断电。`.ioc`登记PB8=`GPIO_Output`、`MODEM_CORE_EN`、初始`GPIO_PIN_SET`，BSP启动先PB9高再PB8低，关闭先EN高再PB9低；不手改现有Core生成GPIO，BSP在4G收发启用前接管。将来CubeMX再生成应保留PB8初始高，不增加默认复位脉冲；历史旧板PB8不配置说明不用于当前板。运行恢复脚本保持CRLF/105引用/缺失0，再做Keil L1及`workflow_test.ps1 -Backend ML307C -Power`。MCU WFI、IRQ和时基不变。

> **2026-09-20 业务串口对调 + 实例参数化**：按实机接线，**BLE 改走 `USART2`（PA2/PA3）、4G 模组走 `USART3`（PB10/PB11）**。两个业务端口的实例不再硬编码在 BSP 里，改为装配时注入：`APP_CFG_BLE_UART_ID` / `APP_CFG_MODEM_UART_ID` → `BSP_bleUartInit(port, id)` / `BSP_modemUartInit(port, id)`，HAL 公共回调按 `huart->Instance` 翻成 `bsp_uart_id_t` 后分派。另：补上 **USART1 接收错误恢复**（原先 ORE 后不再重装，会静默失收），并把两个模组的电源使能配成推挽输出拉高——BLE 的 `VG6_EN`(PB1) 与 4G 的 `MN316_EN`(PB9)；4G 的复位脚 `NB_RESET`(PB8) 按用户决定保持悬空。4G 侧随后开回（**MN316**，AT 口 9600），即本轮发布态为 BLE + 4G 双开。
>
> **2026-09-14 通信组件接入**：工程新增 `App/component/` 与 `AO_Ble`。`apply_qp_to_keil.ps1` 会递归发现 Component 的源码和头目录并建立 `Component` 分组；当时 VG6328 配在 USART3/PB10/PB11，IRQ 优先级 5（**该接线已被 2026-09-20 的对调取代**）。新增文件或 CubeMX 再生成后仍按第十章运行恢复脚本。

本工程是在 **STM32CubeMX 生成的基础工程**（`sensor-node-fw.ioc`，MCU = STM32F103RCT6，LQFP64）之上，接入 **QP/C 6.9.1** 实时事件框架（**QV 协作式内核**）的集成示例。本文件记录接入了什么、怎么接的、以及你打开 Keil 之后需要确认什么。

## 一、采用的方案（按你的选择）

| 项 | 选择 |
|---|---|
| 内核 | **QV**（非抢占、协作式、单栈） |
| SysTick | **方案 A**：HAL 时基挪到 TIM1，SysTick 只给 QP 做时钟节拍（100 Hz） |
| 编译器 | **ARM Compiler 6 / armclang**（工程里已置 `uAC6=1`） |
| 板载外设 | USART1 调试（PA9/PA10，115200）+ BLE `USART2`（PA2/PA3，115200）+ 4G `USART3`（PB10/PB11，MN316 档 9600）；BLE 电源使能 `VG6_EN`(PB1)、4G 电源使能 `MN316_EN`(PB9)、4G 复位 `NB_RESET`(PB8，悬空) |

## 二、目录结构（哪些是 CubeMX 管的，哪些不是）

```
sensor-node-fw/
├── sensor-node-fw.ioc        <- CubeMX 工程文件（本次只改了 USART1 中断优先级：0 -> 5）
├── Core/                     <- CubeMX 管理（只在 USER CODE 区里加了 QP 代码）
│   ├── Inc/  main.h, usart.h, stm32f1xx_hal_conf.h, ...
│   └── Src/  main.c, stm32f1xx_it.c, usart.c, stm32f1xx_hal_timebase_tim.c, ...
├── Drivers/                  <- CubeMX 管理（STM32F1 HAL + CMSIS，未改动）
├── Qpc/                      <- QP/C 6.9.1 源码（platform + QV 端口），见 Qpc/README.md
├── App/                      <- 自研代码，按分层建目录（CubeMX 不管理）
│   ├── app/      应用层：装配点、全局配置、五个 AO（node/sensor/heartbeat/ble/modem）、统一命令执行
│   ├── app_command/ 可移植命令模型：来源、SvcAtCmd、关联 ID、统一结果
│   ├── service/  服务层：AT、异步日志、滤波、CRC-16 组帧/解析
│   ├── driver/   器件驱动层：传感器统一接口（当前为仿真数据源）
│   ├── component/ 可移植通信组件：ble/（VG6328）与 modem/（三后端 + AT 引擎）
│   ├── bsp/      板级支持层：QP 钩子/节拍 + USART1 收发/异步队列 + BLE/4G 端口（实例注入）
│   └── tools/    工程与验证脚本：apply_qp_to_keil.ps1、smoke_build.ps1
├── ThirdParty/               <- 第三方库（<库名>/{inc,src,LICENSE,README.md}），见其 README.md
└── MDK-ARM/
    └── sensor-node-fw.uvprojx <- 文件组 / 宏 / include / uAC6 由 App/tools/apply_qp_to_keil.ps1 自动重建
```

**重要**：`App/` 和 `Qpc/` 里的代码都是新增文件，CubeMX 重新生成代码时不会碰它们；`Core/` 里只在 `USER CODE BEGIN/END` 区里加了代码，重新生成也会保留。

## 三、接入点（QP 是怎么跑起来的）

1. `Core/Src/main.c`
   - `USER CODE BEGIN 2`：`QF_init(); BSP_init(); App_start();`
   - `USER CODE BEGIN 3`：`(void)QF_run();` —— QV 内核的事件循环，不返回。
2. `Core/Src/stm32f1xx_it.c`
   - `SysTick_Handler()` 的 `USER CODE BEGIN SysTick_IRQn 1`：`QF_TICK_X(0U, (void *)0);`
3. `App/bsp/bsp.c`
   - `BSP_init()`：用 `HAL_SYSTICK_Config(SystemCoreClock / 100)` 配置 **100 Hz** 的 QP 节拍（因为 HAL 时基已经挪到 TIM1，HAL_Init 不会启动 SysTick）；启动 UART 中断接收；打印启动横幅。
   - 不参与 AO 装配；USART1 接收通过 `BSP_uartRxSetSink()` 注册回调。
   - QP 钩子：`QF_onStartup()`、`QF_onCleanup()`、`QV_onIdle()`（里面只有 `QV_CPU_SLEEP()`，即 PRIMASK → WFI → 开中断）、`Q_onError()` / `Q_onAssert()`。
   - `HAL_UART_RxCpltCallback()` 位于 `bsp_uart.c`：重新武装接收并调用已注册的 sink；`Node_uartRxIsrSink()` 再把字节写入环形缓冲并投递事件。同文件的 `HAL_UART_TxCpltCallback()` / `HAL_UART_ErrorCallback()` 按 `huart->Instance` 分派给 BLE / 4G 端口，并**已补上 USART1 出错后的接收恢复**（2026-09-20）。
4. `App/app/node.c`
   - `Node` 是 AT-only 单状态 AO：收到 `NODE_RX_BYTE_SIG` 后抽干环形缓冲，解析为 `SvcAtCmd`，构造串口来源的 `AppCommandRequest`，调用 `App_Command_Dispatch()`，再把 `AppCommandResult.raw` 写入异步日志队列。
5. `App/app/app.c`
   - `App_start()` 注册 UART sink，构造并启动各 AO（本轮 node/sensor/heartbeat/ble 四个，modem 随 `APP_CFG_MODEM_ENABLE=0` 消失）；随后投递 `SYS_SENSOR_START_SIG`，让仿真采样上电自动运行。

## 四、中断优先级规则（务必记住）

- QP 在 Cortex-M3 上用 **BASEPRI**（`QF_BASEPRI = 0x3F`）做临界区，F1 有 4 位优先级，因此 **`QF_AWARE_ISR_CMSIS_PRI = 3`**：抢占优先级数值 **≥ 3** 的中断才能被 QP 屏蔽，也只有这些中断**允许调用 QP API（发事件等）**。
- CubeMX 里 NVIC 分组已是 `NVIC_PRIORITYGROUP_4`（4 位抢占 / 0 位子优先级），正确。
- USART1 的中断优先级已从 0 改成 **5**（`.ioc` 与 `usart.c` 同步修改），这样 UART 中断发事件是合法的。
- 另外，`QF_init()` 里的 `QV_init()` 会在启动时**把所有中断优先级统一刷成 3**（官方"安全值"）。之后你若手动改优先级，请保持 **≥ 3**。

> [!important] I2C1 中断不走 `.ioc`（2026-09-27 起）
> 参数存储用的 `I2C1_EV_IRQn` / `I2C1_ER_IRQn`（抢占优先级 **5**）**没有**写进 `.ioc`，改由
> `App/bsp/bsp_i2c.c` 负责：`BSP_i2cInit()` 调 `HAL_NVIC_SetPriority/EnableIRQ()`，
> 并在同一文件里给出 `I2C1_EV_IRQHandler` / `I2C1_ER_IRQHandler` 的强定义（覆盖启动文件的 `[WEAK]` 向量）。
>
> 这样做的原因：**不想为了一个外设再多一次「改 `.ioc` → GENERATE CODE → 跑恢复脚本」的流程**。
> `App/bsp/` 不受 CubeMX 管理，所以这份配置同样不会被再生成覆盖，也不会与生成代码重复定义。
>
> ⚠ 两条纪律：① 若将来在 CubeMX 里勾选了 I2C1 的 Event/Error 中断，**必须删掉 `bsp_i2c.c` 里的
> 两个 handler**，否则链接期 `multiply defined`；② `BSP_i2cInit()` 必须在 `QF_init()` 之后运行
> （当前由 `BSP_init()` 调用），否则优先级会被 `QV_init()` 改成 3——仍可用，但与你看到的不一致。

## 五、时钟与节拍

| 时钟源 | 用途 | 频率 |
|---|---|---|
| SysTick | QP 时钟节拍（`QF_TICK_X`，tick rate 0） | 100 Hz（`BSP_TICKS_PER_SEC`） |
| TIM1 | HAL 时基（`HAL_IncTick`，`HAL_Delay`/超时用） | 1 kHz |

注意：因为 TIM1 的 1 ms 中断一直在跑，`QV_onIdle()` 里的 WFI 最多只能睡 1 ms 就会被唤醒。想做深睡眠（STOP 模式 + 关 TIM1）需要额外的低功耗设计，可以后面再做。

## 六、为 AC6 对 QP/C 6.9.1 端口做的兼容性修改

QP/C 6.9.1 的 `arm-cm` 端口是 ARM Compiler 5 时代的代码，直接用 armclang 编译会失败。共改了 4 处（全部在 `Qpc/port/qv/inc/` 下，且有注释标明）：

| 文件 | 原来（AC5） | 现在（AC5/AC6/GCC 通用） |
|---|---|---|
| `qep_port.h` | `#define Q_NORETURN __declspec(noreturn) void` | AC6/GCC 用 `__attribute__((noreturn))`，AC5 仍用 `__declspec` |
| `qf_port.h` | `register unsigned volatile __regBasePri __asm("basepri")` | 改用 CMSIS 的 `__get_BASEPRI()` / `__set_BASEPRI()` |
| `qf_port.h` | `__asm("isb")` | AC6/GCC 用 `__asm volatile ("isb")` |
| `qf_port.h` | `QF_LOG2` 用 `__clz()` | AC6/GCC 用 `__builtin_clz()` |
| `qv_port.h` | `__wfi()`、`__asm("dsb")` | 改用 CMSIS `__WFI()` / `__asm volatile ("dsb")` |

另外 `qf_port.h` 顶部加了 `#include "cmsis_compiler.h"`，让端口不再依赖 AC5 的寄存器变量语法。

## 七、验证情况（重要）

**已验证**：本机没找到 Keil（未在常见路径发现 `UV4.exe`/`armclang`），所以用 STM32CubeCLT 自带的 `arm-none-eabi-gcc` 做了完整的编译 + 链接烟测：

- 82 个源文件（Core + App + HAL + QP platform/QV 端口）全部编译通过：**0 error / 0 warning**；
- 完整链接成功（所有符号都能解析，说明 QP 钩子、HAL 回调、中断入口都接全了）；
- 镜像规模：Flash ≈ **44.7 KB** / 256 KB，RAM ≈ **0.5 KB** / 48 KB。

> 注意：烟测用的 GCC 与你要用的 AC6 不是同一个编译器，但它能验证语法、类型、符号接线，也顺带验证了上面那批 AC6 兼容改动（因为这些改动同时兼容 GCC）。**最终请在 Keil 里用 AC6 编译确认一遍。**

## 八、打开 Keil 后的检查清单

1. 打开 `MDK-ARM/sensor-node-fw.uvprojx`。工程已置 `uAC6=1`，若你的 MDK 里 AC6 版本不同，µVision 会提示选择编译器版本，选 AC6 即可。
2. **启动文件**：工程用的是 CubeMX 生成的 `startup_stm32f103xe.s`（armasm 语法，由 Arm 的传统汇编器处理）。如果 MDK 报启动文件汇编错误，说明你的安装缺少传统 armasm，需要换用 armclang 语法的启动文件（或安装 AC5 兼容组件）。
3. **Flash 下载算法**：CubeMX 生成的工程里 `<FlashDriverDll>` 是空的，第一次打开请到 `Options for Target → Debug/Utilities → Settings → Flash Download` 里确认有 `STM32F10x_512`（256 KB 档）。
4. **宏定义**：`C/C++ → Define` 应为 `USE_HAL_DRIVER,STM32F103xE,QV_PRJ`。
5. **头文件路径**：应包含 `../App/app`、`../App/bsp`、`../Qpc/platform/inc`、`../Qpc/port/qv/inc`（脚本按磁盘实际目录自动重建，通常无需手改）。
6. 编译后下载运行，串口 115200 应看到标准横幅、`actors` 与 `boot ok`，默认无1Hz采样与2s心跳；4G首次上线或分钟周期到期先采后发，模组确认后打印`cloud> sent`；发送`AT`加CR/LF应收到`OK`，按键还需验证120s蓝牙广播窗口。

## 九、后续可以继续加的东西

- **加业务 AO**：在 `App/app/` 新增 AO，在 `app_signals.h` / `app_prio.h` 登记，并由 `App_start()` 装配；队列归 AO 自己持有。
- **QS 软件跟踪**：把 `Qpc/spy` 加进工程（需要 curl `Q_SPY` 宏 + `qs_port.h`），能让 QView/QSPY 直接看到状态机跳转；当前版本没开，串口被应用自己用了。
- **深睡眠**：STOP 模式 + 关掉 TIM1 时基 + RTC/EXTI 唤醒，配合 `QV_onIdle()` 实现电池供电节点。
- **切换到 QK/QXK**：仓库里带了 `Qpc/platform/src/qk.c`、`qxk*.c`，但它们是 AC5 内联汇编写法（`__asm void PendSV_Handler(void)` 等），**AC6 下不能直接编译**；要换内核建议改用官方 QP/C 7.x/8.x 的 armclang 端口。

## 十、CubeMX 重新生成代码后怎么办（重要）

**设计原则：所有手写代码都放在 CubeMX 不管理的地方。** CubeMX 只会重写它自己生成的 `Core/`、`Drivers/` 和 `MDK-ARM/<工程>.uvprojx`，永远不会删 `App/`（应用层）和 `Qpc/`（QP/C 源码）这两个文件夹。

| 改动 | 位置 | CubeMX 再生成后 |
|---|---|---|
| `QF_init / BSP_init / App_start / QF_run` | `Core/Src/main.c` 的 USER CODE 区 | ✅ 保留（`.ioc` 里 `KeepUserCode=true`） |
| `QF_TICK_X()` | `Core/Src/stm32f1xx_it.c` 的 USER CODE 区 | ✅ 保留 |
| USART1 中断优先级 = 5 | **`.ioc` 配置**（`usart.c` 会被重写） | ✅ 保留（`.ioc` 已存 5，再生成时自动写回 5） |
| 业务串口的**线速率** | `App/bsp/bsp_ble_uart.c` / `bsp_modem_uart.c` 的 `*UartInit()` | ✅ 保留（`App/` 不受管理）——**故意不写 `.ioc`**：实例是装配信息、会对调，速率必须由占用该实例的端口在运行时写入。再生成后 `usart.c` 里的值（USART2/USART3 都是 115200 默认）**不代表最终生效值**，以启动日志打印的实际值为准 |
| HAL 时基 = TIM1、NVIC 分组 4 | `.ioc` 配置 | ✅ 保留 |
| 全部应用代码（bsp、node、事件、状态机） | `App/` | ✅ CubeMX 不碰这两个文件夹 |
| QP/C 6.9.1 源码与 QV 端口 | `Qpc/` | ✅ CubeMX 不碰 |
| 调试器、Flash 下载算法 | `MDK-ARM/<工程>.uvoptx`（µVision 维护） | ✅ 不受影响（你的工程里已经是 ST-Link + `STM32F10x_512`） |
| **Keil 工程里的文件组 / `QV_PRJ` 宏 / 三条 include 路径 / `uAC6`** | `MDK-ARM/<工程>.uvprojx` | ❌ **会被重置**（ST 社区已确认 CubeMX 会丢掉手工添加的文件与分组） |

所以再生成之后，**只差把工程引用补回去**这一步，已经准备好幂等脚本：

```
powershell -NoProfile -ExecutionPolicy Bypass -File App\tools\apply_qp_to_keil.ps1
```

它会补回：`<uAC6>1</uAC6>`、`QV_PRJ` 宏、`../App/app`、`../App/bsp`、`../Qpc/platform/inc`、`../Qpc/port/qv/inc` 等头文件路径，以及 `App` / `Service` / `Driver` / `BSP` / `QP/C/platform` / `QP/C/port` 等文件组（路径与分组都按磁盘实际文件**自动发现**，所以新增或移动 `.c`/`.h` 不需要改脚本），最后给含中文的源文件补 UTF-8 BOM、校验工程 XML 与所有文件引用的存在性。**重复运行安全**（工程已是最新时输出“无需修改”）。已用“模拟一次 CubeMX 再生成（把这些内容全部删掉）→ 跑脚本”的方式验证过，全部恢复。

推荐操作顺序（避免改动被覆盖）：

1. CubeMX 里点 `GENERATE CODE`；
2. 如果 µVision 弹"工程文件已被外部修改，是否重新加载"，先选 **否**，并把工程关掉；
3. 运行上面的脚本；
4. 重新打开 `MDK-ARM\sensor-node-fw.uvprojx` 编译。

另外我在 `MDK-ARM/` 下放了一个**空文件 `project.uvmpw`**：ST 社区有人反馈，存在这个文件时 CubeMX 再生成不会清掉 Keil 工程里手工添加的文件/分组。属于社区经验（不是 ST 官方文档承诺），值得一试——生效的话你连脚本都不用跑，不生效就用脚本兜底。**无论哪种情况，`App/` 和 `Qpc/` 里的代码都不会丢。**

如果你接下来还要加第 2、3 条约束，直接说，我按同样的原则处理：能靠 `.ioc` 配置的就不改生成代码，必须改生成文件的只动 USER CODE 区，其余一律放进 `App/`。

## 电池 ADC 再生成说明（2026-10-12）

PC1 默认模拟输入（高阻）、PC0=ADC1_IN10 与 ADCPCLK2_DIV6=12MHz 已写入 `.ioc`。2026-10-28 用户确认已实装 Q5，运行期由 `App/bsp/bsp_adc.*` 接管 PC1 为高有效推挽输出：采样高、结束/失败/取消低；复位高阻期间 R14 下拉 Q5 基极。`.ioc` 初态仍适用，无需修改 Core 或 HAL，也不依赖 HAL_ADC 模块开关。内部 VREFINT 通道由 BSP 按需开启，完成作业后关闭 ADC/VREFINT。运行 `powershell -NoProfile -ExecutionPolicy Bypass -File sensor-node-fw/App/tools/battery_test.ps1` 验证真实 BSP 高有效及零电压拒绝，上板电气验证见资源文档。
PB15 按键已登记为 `GPIO_Input`、`GPIO_NOPULL`（外部硬件上拉）。运行期由 `bsp_gpio.*` 初始化，Driver 仅做消抖；App 复用 Modem 的周期事件扫描并映射业务信号，未新增 Core 修改或 EXTI。新增源文件后运行工程恢复脚本，再执行 `button_test.ps1` 与 Keil L1。
CubeMX 再生成时可能生成 ADC 初始化文件；保留生成流程，运行期仍由 BSP 在启动后登记并管理电池 ADC，禁止同时从其他 AO 发起 ADC1 事务。跑 `apply_qp_to_keil.ps1` 自动同步新增 Driver/BSP 文件及中文 BOM，检查 XML/缺失引用，再做 L1 编译和 L5 测量。

恢复脚本写回前统一 `.uvprojx` 为 CRLF；即使原工程已有混合换行也会修正。验证时重复执行两遍，第二遍应显示「无需修改」，再检查 XML 与引用缺失数。

## RTC与历史队列再生成（2026-10-17）

2026-10-17阶段A（#156）：新增`App/app/modem_power.c/h`与`App/component/modem/modem_lifecycle.c`，继续由既有AO_Modem装配，不新增AO/IRQ或修改QP时基。`App/bsp/bsp_modem_uart.c`管理运行期PB9和UART引脚关闭/恢复；不在Core生成文件新增状态机。再生成后运行下述恢复脚本自动收录源码，确认105引用、缺失0及工程XML/CRLF，再做Keil L1和`workflow_test.ps1 -Backend ML307C -Power`。SCL/Flash/BLE省电与STOP仍未接入，WFI钩子保持不变。

2026-11-06（#181）：`.ioc` 登记 `LSIState=RCC_LSI_ON`、`RTCClockSelection=RCC_RTCCLKSOURCE_LSI` 和 `RTCFreq_Value=40000`，PC14/PC15取消LSE复用。RTC由 `App/bsp/bsp_rtc.c` 管理，在正常启动和计划复位休眠分支均非阻塞启动LSI并同步RSF/RTOFF。仅发现旧RTC源时复位后备域。再生成后核对RTC源、分频和后备域仍由BSP管理，CubeMX生成流程不初始化RTC日期或重置后备域。芯片计数器/分频读取与写入顺序参考 [ST RM0008 §18](https://www.st.com/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf)。

`App/app/history.*` 由现有AO_Store处理事件并串行化参数/历史IO，无新增AO；`svc_history*` 全部位于App/service。`modem_clock.*` 负责首次上线或平台0C写1后查询ML307C UTC并校准RTC，04～07保留兼容接口。新增源文件后运行 `powershell -NoProfile -ExecutionPolicy Bypass -File sensor-node-fw/App/tools/apply_qp_to_keil.ps1` 自动收集引用并补BOM，再做Keil全量编译。`history_test.ps1` 检查切电恢复和RTC模型，`workflow_test.ps1 -Backend ML307C` 检查取时流程；上板还需验证LSI就绪、0C触发、软复位保持、RTC闹钟唤醒和冷启动自动重校，详见 [[docs_sensor/13-寄存器表与读写命令]] §5。

## 故障保留区与构建标识（2026-11-01，#177）

apply_qp_to_keil.ps1现恢复自研App/bsp/fault_memory.sct：普通RAM上限0x2000BC00，顶部1KiB `.bss.fault_retained`为UNINIT，含独立异常栈，不清零也不复制初始化数据。smoke_build.ps1使用相同47KiB+1KiB NOLOAD布局；Core用户区在main早期启动IWDG、异常入口只B跳转到BSP，正式AC6反汇编必须证明跳转前未改变SP/LR。ST启动汇编保持原样。

构建前fault_build.ps1对自研/Core/Qpc源码与IOC/启动文件生成内容标识，头文件放忽略的Objects；构建后归档同ID的AXF/MAP/BIN到Objects/fault-archives。再生成后运行原恢复脚本并检查XML/CRLF/缺失0，禁止退回默认全48KiB清零布局。检查归档ID与AT+FAULT=3一致，然后用同版AXF解码地址。

## 计划复位后的最早休眠分支（2026-11-01，#178）

Core main第一个USER区必须按`BSP_resetSleepBoot()`→`BSP_faultEarlyInit()`顺序，均在HAL/时钟/GPIO/外设初始化之前。有效计划票只运行BSP最小RTC/按键STOP，到实际唤醒才继续正常启动；不改ST启动汇编。恢复脚本自动发现3个新增BSP C文件，当前125引用/缺失0；保留原自研scatter/故障RAM与构建ID归档。CubeMX再生成后核对该顺序，运行`reset_sleep_test.ps1`、`workflow_test.ps1 -Backend ML307C -Power -Stop -ResetSleep`及Keil全量，再用正式AXF反汇编检查main实际调用顺序。默认`APP_CFG_RESET_SLEEP_ENABLE=1`，0回退#177维护段，BKP DR3..42不与RTC DR1/2共享；具体资源、L5与风险见第14篇#178。
