# STM32F103C8T6：Bootloader + 单 App YMODEM 升级

更新：2026-11-18。Bootloader 使用 **USART2 / RS485**。升级控制采用定址二进制帧及 CRC16/MODBUS，文件阶段使用 YMODEM-CRC。产品 App 区为 45 KiB，预留两页设备配置。
本阶段可用 Python 工具在单机 RS485 上检查 Bootloader。SCL3300 产品 App 的链接、升级入口和 SerialAssistant 的自动切换另行接入。当前独立 App 仍从 `0x08000000` 启动，现有命令行 `--iap` 产物是旧 ADXL355 构建。见 [App 说明](../app/README.md)。

本版已通过 Keil/GCC 构建、真实 C 接收与 Flash 故障模拟，以及 Python 发送端联调。实板收发、跳转、断电和硬件 WRP 待验证。

## 硬件与分区

芯片按标称 64 KiB Flash / 20 KiB SRAM 使用。升级固定使用 USART2（PA2/TX、PA3/RX），115200、8N1、无流控，收发方向由现板自动方向 RS485 模块处理。
台架测试使用 USB 转 RS485，按板上 A/B 标识接单台设备。Bootloader 读取产品配置双页中最新的有效 SCL3300 记录取得设备地址。两个配置页都无有效记录时使用 FF。
时钟沿用 `.ioc` 和现有生成代码的 8 MHz HSE → 72 MHz。USART2 轮询收发，生成的 DMA 配置保留。

| 区域 | 地址范围（含末地址） | 容量 |
|---|---|---:|
| Bootloader | 0x08000000–0x08003FFF | 16 KiB |
| 唯一 App | 0x08004000–0x0800F3FF | 45 KiB |
| 设备配置双页 | 0x0800F400–0x0800FBFF | 2 KiB |
| Metadata | 0x0800FC00–0x0800FFFF | 1 KiB |
| SRAM | 0x20000000–0x20004FFF | 20 KiB |

没有 A/B、备用镜像或固件暂存区。覆盖后不保留旧 App，不提供回滚、断点续传。
升级失败或中断后从头重传。Bootloader 自身的更新属于 SWD 维护操作。

## 程序结构与分层

- `App/app/app_boot.c`：启动决策、IAP485 命令调度、升级装配；不 include HAL。
- `App/app/app_config.h`：地址、容量、协议缓冲与超时等全层配置宏。
- `App/service/svc_iap_control.*` 实现控制帧 CRC16/MODBUS、字段编码和设备配置记录的只读解析。
- `App/service/svc_image.*`：纯固件格式、CRC32 与向量校验。
- `App/service/svc_update.*`：安装事务；通过 BSP 读写 Flash。
- `App/service/svc_ymodem*`：字节成帧、CRC16、超时、重复包和单文件批次。
- `App/bsp/bsp_uart.c`、`bsp_flash.c`、`bsp_boot.c`：唯一的 HAL/CMSIS、寄存器访问层。
- `App/bsp/bsp_boot_request.c`：未来 App 可独立编译的请求升级实现。
- `App/tools/`：工程恢复、Keil/GCC 构建、打包和 Python 升级端；旧 `tools/` 只保留兼容入口。
- `tests/test_storage.c`：仅电脑运行的模拟 HAL，与真实服务及 Flash BSP 编译成测试 DLL。

本 Bootloader 是无 RTOS、无 QP 的有界轮询实现：每次处理一个字节或完整块，不用动态内存。
串口控制回复有界等待；Flash 擦写在启动/升级上下文执行。正式 App 仍按 QP/C 6.9.1 + QV 独立设计。
生成代码 `main.c` 只在 USER CODE 区调用 `BSP_bootInit()` 和 `App_bootRun()`。

## 升级协议

命令码、帧校验、升级时序、固件包格式和状态码见 [IAP485 串口升级协议](IAP485.md)。

## 构建与 CubeMX 再生成

在 `bootloadr` 目录执行：

```powershell
python App/tools/apply_boot_to_keil.py
python App/tools/build_keil.py --bin-dir D:/Users/zzh/AppData/Local/Keil_v5/ARM/ARMCLANG/bin
```

恢复脚本自动发现 App 源文件/头目录，补 AC6 与 -Oz，恢复 Boot 16 KiB / RAM 20 KiB 链接范围，
保留 XML CRLF，并为含中文 C/H 补 BOM。再次执行应显示“Keil 无需修改、缺失 = 0”。
不调用尚未存在的正式 App QP 恢复脚本。CubeMX 之后执行本脚本，再全量构建。

Keil 工程：`MDK-ARM/bootloadr.uvprojx`，仅一个 bootloadr 目标，输出 `MDK-ARM/bootloadr/bootloadr.{hex,bin}`。
命令行脚本输出 `build/bootloader/bootloader.{hex,bin,axf,map}`。
GCC：将 STM32CubeCLT 的 GNU-tools-for-STM32/bin 加入 PATH 后运行 `python App/tools/build_gcc.py`，输出到 `build/gcc/bootloader/`。
旧的 `python tools/build_keil.py`、`tools/build_gcc.py` 和 `tools/iap.py` 仍可用，实际实现位于 App/tools。

## 首次烧录、升级与保护

首次用 ST-Link/SWD 烧 Bootloader HEX；裸 BIN 下载地址为 0x08000000，BOOT0 保持低。
从独立版迁移时，先备份原设备配置。独立版第二个配置页 0x0800FC00 在产品版作为 Metadata。
本阶段执行 `python App/tools/iap.py info COM5`，将 COM5 换成实际串口。应显示 capacity: 46080。
有匹配分区的 SCL3300 产品镜像后，可通过 RS485 首次安装并生成 Metadata；若通过 SWD 安装，须使用同时包含 App 和有效 Metadata 的 HEX。
整个 `.iap` 不能直接烧到 0x08004000。

```powershell
python -m pip install -r tools/requirements.txt
python App/tools/iap.py pack your_app.bin your_app.iap --version 2
python App/tools/iap.py flash COM5 your_app.iap
python App/tools/iap.py info COM5
python App/tools/iap.py run COM5
```

`flash` 等待连接 15 秒，期间可按 RESET；`--block-size 128` 选择小块，`--no-run` 安装后停留。
设备地址改过时，给 `info`、`flash` 或 `run` 加 `--address 01`，其中 01 换成实际十六进制地址。Python 工具用二进制命令自动收发和检查 CRC。上述固件文件名是占位，待生成 SCL3300 产品镜像后使用。
SerialAssistant 的项目升级入口待接入二进制控制协议。手动串口收发示例见 [协议验证步骤](IAP485.md#怎么验证)。
本轮不自动烧板、不启用/解除选项字节保护。

实板升级和跳转验证后，用 STM32CubeProgrammer 启用页 0～15 的 WRP（0～3、4～7、8～11、12～15 四组）；
App 页 16～60 和元数据页 63 由 Bootloader 擦写；设备配置页 61～62 只由 App 管理。保护位为低有效；仅当原配置全未保护时，WRP0 低四位清零对应 0xF0，
不能误写成 0x0F。应用配置后复位并用 info 确认 wrp=1；软件检测条件为 `(FLASH->WRPR & 0x0F) == 0`。
这是一套配置和检测方式，**不表示当前芯片已经启用 WRP**。保持 RDP 原配置，不新增不可逆保护操作。

## 验证命令与实板清单

```powershell
$env:IAP_HOST_CC = 'D:/Qt/Tools/mingw1310_64/bin/gcc.exe'
python App/tools/test_all.py
```

脚本生成 Windows 模拟 DLL，使用 Python 测试驱动真实 C 接收端。
模拟 Flash 检查元数据先失效、Boot 区保持、重复块不重复编程、18 个元数据半字故障、接收中断及重下载。
Cortex-M 汇编跳转与 BKP/复位仅经交叉编译，未在电脑上执行其硬件动作。

实板仍需：核对晶振/接线；至少两次不同长度升级；App→Boot→App；每个擦写/提交阶段断电重下载；
终端 YMODEM 互操作；串口断开/取消；实际 App 版本确认；WRP 页范围及启用后的正常升级。
仿真不覆盖欠压下的 Flash 电气行为。当前没有实板结果。

## 参考与来源

本轮为项目独立实现，没有引入第三方协议源码或框架。

- [Forsberg X/YMODEM 原始协议参考](https://android.googlesource.com/platform/external/syslinux/+/refs/heads/oreo-m7-release/com32/libupload/ymodem.txt)：握手、CRC16、块和批次结束。
- [ST AN2557 / STSW-STM32008](https://www.st.com/en/embedded-software/stsw-stm32008.html)：F10x 串口 IAP 架构参考。
- [ST PM0075](https://www.st.com/resource/en/programming_manual/pm0075-stm32f10xxx-flash-memory-microcontrollers-stmicroelectronics.pdf)：页擦除、半字编程与 WRP。
- [STM32F103x8/xB 数据手册](https://www.st.com/resource/en/datasheet/stm32f103c8.pdf)：标称容量。

## 改动日志

### 2026-11-18 — 定址二进制升级命令

- **类型** 重构 / 修复。
- **变更** 将 Bootloader 控制协议更新为 `03 20`～`03 24` 定址短帧。收发均使用 CRC16/MODBUS，查询保持原启动截止时间。Bootloader 从产品配置双页只读取得地址。Python 升级工具和 App 镜像测试使用新协议。
- **原因** 与《三轴倾角仪用户手册》第 5.5、7 节的 RS485 命令帧及校验约定一致。
- **验证** Keil AC6 6.23 全量重建 0 错误、0 警告，BIN 10456 B，RAM 3528 B。GCC BIN 10488 B，RAM 4540 B。工程恢复幂等，27 项引用无缺失。Bootloader 主机回归 24/24，App 镜像回归 6/6。覆盖坏 CRC、错地址、残帧、地址 01 与 YMODEM 结束头分流、接收确认丢失后重启传输及查询后的自动启动。
- **遗留** App 全量主机回归在既有模拟 HAL 缺少 UART Init 和 HAL_UART_Init 时中止。实板 RS485、产品 SCL3300 升级入口和 SerialAssistant 项目升级待联调。

### 2026-11-18 — RS485 升级及配置页隔离

- **类型** 配置 / 修复。
- **变更** 启动入口接 USART2。产品 App 最大 46080 B。Flash BSP 校验整个擦写区间，禁止触碰两页设备配置。镜像校验、包容量和工具同步。
- **原因** SCL3300 现场升级复用现有 RS485 接线，更新固件时保留设备配置。
- **验证** Keil AC6 6.23 全量重建 0 错误、0 警告，BIN 10176 B，RAM 3568 B。GCC `python App/tools/build_gcc.py` 通过，BIN 10244 B，RAM 4588 B。恢复脚本检查 26 项引用，缺失 0。`python App/tools/test_all.py` 通过 23/23 项，覆盖满 45 KiB 安装、46,081 B 拒绝、越界擦写、配置页内容及原有故障注入。沙箱内工具遇到 DLL 启动错误，在隔离副本重跑完成。
- **遗留** 实板 RS485 换向、跳转与断电重传待验证。SCL3300 产品 App 和 SerialAssistant 待接入。

### 2026-11-03 #4 — 新 App 框架与当前独立验收入口

- **类型**：新增 / 配置 / 文档。
- **变更**：新增独立`../app/`开发基础及其QP、串口DMA、日志、恢复、构建和模拟；本Bootloader代码未改，仅更新当前App状态与升级前提。
- **原因**：用户批准移植方案后追加“先只验证App，默认下载、不需要Bootloader”。默认App在0x08000000独立启动；显式IAP选项才在0x08004000并生成原格式包及36 B元数据。
- **验证**：App Keil全量0错误/0警告，BIN17232 B，RAM10576 B；AC6/GCC默认及IAP均构建通过。App回归22/22，包括用既有Bootloader原始C校验SWD元数据和YMODEM安装真实生成的IAP镜像、Boot区不变。工程恢复幂等、46引用无缺失、QP源一致。具体命令/警告/占用见App README本日#1；无L5。
- **遗留**：用户未连接目标板，当前无需下载本Bootloader；默认App不可作为产品IAP文件。真实升级、复位跳转、掉电及WRP仍未实测。

### 2026-11-01 #3 — 单 App 升级改为 YMODEM-CRC

- **类型**：新增 / 重构 / 配置 / 文档。
- **变更**：移除 Core 中的自研 IAP1 接收及镜像文件，按 `App/app`、`App/service`、`App/bsp`、`App/tools` 重写；保留包格式与元数据，新增 ASCII 控制和可供未来 App 独立编译的请求复位 BSP；脚本修补 Keil 工程，Qt 同步完整升级状态机，更新本说明及两份 AGENTS.md。
- **原因**：用户在确认标准 YMODEM 单 App 完整流程后明确要求按计划重新实现；本次按用户确认，替换此前“上位机先支持 YMODEM、固件仍为 IAP1”的阶段约定。分区、无 A/B、正式 App 尚未建立等边界保持。
- **验证**：
  - L1：隐藏运行 `UV4.exe -r E:/vibration/project/bootloadr/MDK-ARM/bootloadr.uvprojx -t bootloadr -o E:/vibration/project/bootloadr/build/uv4_ymodem.log`，全量重建 **0 error / 0 warning**；Code=9774、RO=310、RW=12、ZI=3556，Flash **10096 B** / RAM **3568 B**，含工程栈/堆预留。
  - L2：`python App/tools/build_keil.py --bin-dir D:/Users/zzh/AppData/Local/Keil_v5/ARM/ARMCLANG/bin` 通过，Flash **10008 B** / RAM **3592 B**；保留 **1 条 A1950W ARMASM 弃用提示**。`python App/tools/build_gcc.py` 通过：text=10180、data=12、bss=4576，Flash **10192 B** / RAM **4588 B**，含 GCC 栈预留。
  - L3：`python App/tools/apply_boot_to_keil.py` 再次执行显示无需修改；**1 个目标、26 个源文件引用、缺失 0**，中文 C/H BOM 和 uvprojx/ioc CRLF 检查通过。脚本自动恢复 -Oz 与链接范围，两个构建脚本从项目读取头路径。没有调用不存在的 QP 脚本。
  - 回归：`IAP_HOST_CC=D:/Qt/Tools/mingw1310_64/bin/gcc.exe` 后运行 `python App/tools/test_all.py`，**22/22 通过**；C 模拟库使用 -Wall/-Wextra/-Werror。覆盖 128/1024 块、47 KiB 上限、序号回绕、重复块、截断/CRC/长度/向量、取消和超时、Boot 保护、擦写失败、每个数据边界中断、全部 **18 个元数据半字故障**及从头重下载。Python 发送端与真实 C 接收端互通，RUN 不重复执行，App 版本查询可重试。
  - Qt：`cmake --build SerialAssistant/build/ymodem-release --parallel 8` 完整构建 **0 error**，保留 **1 条原 main.cpp 日志 QFile::open 返回值 warning**。`ctest --test-dir SerialAssistant/build/ymodem-release --output-on-failure` **3/3 通过**：通用发送、真实 C 接收端联调、真实 QML 交互。联调包含头 ACK/C、数据 ACK、最终 ACK 丢失，安装 CRC/版本不符拒绝、Flash 错误不 RUN、丢 RUN 确认和 App 无响应待确认。模拟 App 仅提供版本回应，不代表正式 App 已建立。
  - 启动：便携目录 `SerialAssistant/build/ymodem-release/portable/` 已部署运行库及离屏插件；EXE SHA256 与最终构建一致。PATH 仅保留 Windows 后，`SerialAssistant.exe --smoke-test -platform offscreen` 隔离临时配置并打开升级入口，**退出码 0**；无串口/云端连接。保留既有 EOptRow.enabled 提示和离屏字体目录提示。
  - 修复记录：原 µVision -O3 配置初次链接超出 16 KiB，统一 -Oz 后通过；Qt 沙箱临时目录读写受限，改在正常系统临时目录运行验证；windeployqt 默认不带 qoffscreen，补齐后启动通过。以上均未放宽 Flash 边界。
  - L4：未改 `.ioc`、中断优先级、HAL 时基；沿用现有跳转清理。L5：未执行实板升级、BKP/复位/跳转、掉电及 WRP 验证。
- **遗留**：正式 App 仍待独立实现，需要接入已登记的 BOOT/VERSION 命令及 BSP 请求；板上旧 IAP1 Bootloader 须先用 SWD 更新。没有硬件 WRP 生效证明，无真实 App 运行确认；既有 Qt 日志 warning 和旧 ARMASM 弃用提示保留。无新增源文档，生成产物仅在 build 中。

### 2026-11-01 #2 — 仅移除示例 App

- **类型**：配置 / 文档 / 清理。
- **变更**：删除示例源码、Keil `app` 目标及示例产物，移除入口和向量表中的演示条件分支；Keil/GCC 脚本只构建 Bootloader，升级工具删除演示专用入口选项；同步 `AGENTS.md` 与本文。
- **原因**：用户确认只移除示例 App，保留 Bootloader 与升级工具；正式 App 以后按 QP/C + QV 独立实现。
- **验证**：
  - L1：隐藏运行 `UV4.exe -r E:\vibration\project\bootloadr\MDK-ARM\bootloadr.uvprojx -t bootloadr -o E:\vibration\project\bootloadr\build\uv4_boot.log`，全量重建 **0 error / 0 warning**；`Code=12908, RO-data=312, RW-data=12, ZI-data=1660`，Flash 按代码/数据合计 **13232 B**，RAM 按 RW+ZI 合计 **1672 B**（含工程静态栈/堆预留）。
  - L2：`python tools/build_keil.py --bin-dir 'D:\Users\zzh\AppData\Local\Keil_v5\ARM\ARMCLANG\bin'` 通过，旧 ARMASM 启动文件产生 **1 条 A1950W 弃用提示**；`python tools/build_gcc.py` 通过，`text=8552, data=12, bss=2672`，Flash 合计 **8564 B**、RAM 合计 **2684 B**（含 GCC 链接脚本栈预留）。两个脚本均只生成 Bootloader。
  - L3：Python XML/路径检查确认 **1 个 bootloadr 目标、19 个源码引用、缺失 0**；示例源码、宏、入口、快捷选项及三个 App 输出目录均已移除；UTF-8、CRLF 检查通过。规划的 `apply_qp_to_keil.ps1` 当前不存在，未声称执行。
  - 回归：设置 `IAP_HOST_CC` 后运行 `python tools/test_all.py`，**7 项 Python 测试通过**，原始 C 解析/CRC/边界/重复包/断电状态/18 个元数据半字故障模拟全部通过。`python tools/iap.py flash --help` 确认不再提供演示专用入口选项。
  - L4：未修改中断、优先级或时基；L5：未连接开发板，未执行实板验证。
- **遗留**：正式 App 尚未开始，未执行实板验证；历史分层和注释整改不在本轮清理范围。
