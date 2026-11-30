---
title: 服务层规范
status: 进行中
owner: 设备端
updated: 2026-11-01
---

# 服务层（Service）

2026-10-29（#171，用户确认）：SPI1 Flash启动只读恢复改为DMA完成事件驱动，RX完成/双向DMA错误优先级5通知Store，单次事件最多推进8个短状态；ISR不取结果或发下一指令。10ms周期仍兜底丢通知/超时，芯片BUSY及写擦保留原让出节奏；Sensor维持原轮询与SPI所有权。880扇区主机模型历史恢复由50430ms降为2026ms，含参数加载总计56890→2305ms；仅为模型，不是实板耗时。历史格式/FIFO/掉电保护及100Hz QP/1kHz HAL不变，IOC已登记IRQ并禁生成重复handler。验证见 [[14-低功耗方案#7.7 DMA事件驱动加速首次历史恢复（2026-10-29）]]、[[08-改动日志]] #171。

2026-10-17阶段B（#159）：`SVC_Storage_IdleProcess(bool)`由唯一AO_Store在业务推进后调用；参数/历史/诊断/排队作业均空闲才传true，底层再确认真实BUSY=0进入B9。活动作业仍由原Journal/History服务推进，此入口只在Driver非BUSY时推进电源尾包，不重复发送活动IO；新作业自动AB恢复。原提交/回读/CRC/擦除意图格式不变。验证命令与实际结果见Driver README、[[14-低功耗方案]]及#159；不把逻辑空闲作为STOP已就绪的证据。

2026-10-17：`svc_history_record` 编解码128字节显式小端记录，包含原采样UTC毫秒、稳定序号、测量/有效位、模式、上传选择和SN；CRC与最后4字节提交标志避免半写记录冒充完整记录。`svc_history`、`svc_history_scan`、`svc_history_write` 实现增量恢复、先存后发FIFO及64字节确认日志，不依赖QP或App；状态由AO_Store独占，底层调用现有异步Storage驱动。模组发送成功后由Modem自动投递完成序号，持久推进队首；内部ACK/HACK命名及原介质格式保留，表示本地发送进度，不要求平台回复。回收已完成扇区前持久化擦除意图；队列满或损坏保留未发送完成数据。地址布局和确认规则见 `docs_sensor/13-寄存器表与读写命令.md` §5。验证：`powershell -NoProfile -ExecutionPolicy Bypass -File sensor-node-fw/App/tools/history_test.ps1`，7组/225个切电场景、RTC模型3组、实际Store事件链1组通过；不代替晶振/真实Flash的L5。

2026-10-17：ATP1参数记录尾部追加 `measurement_mode`（文本1～4，容量2）和 `report_mask`（文本1～15，容量3）。保持旧参数ID和格式版本1，解码旧记录时调用方先填默认值；默认值直接由app_config数值宏生成。新数值字段所有SetValue入口统一校验，非法值不覆盖影子。影子10×40=400 B、记录最大189 B，仍在原256 B日志槽内。验证：`powershell -NoProfile -ExecutionPolicy Bypass -File sensor-node-fw/App/tools/storage_test.ps1`，覆盖旧8字段迁移、实际AO保存/恢复，以及267个切电点的模式/掩码与周期整组旧或新恢复；实际结果见 [[08-改动日志]] #145。

更新：2026-10-14。`svc_register.c/h` 新增可移植寄存器ASCII负载解析、CRC与逐地址结果编码，通过调用方注入read/write端口访问数据，不依赖App/QP/硬件。映射和串口/云端封装由App持有；请求先整帧校验再执行，最多读16项/写6对。怎么验证：`powershell -NoProfile -ExecutionPolicy Bypass -File sensor-node-fw/App/tools/register_test.ps1`，当前能力详见 `docs_sensor/06-协议格式.md`。

层次位置：**App 应用层 → Service 服务层 → Driver 器件驱动层 → BSP → HAL/CMSIS**

本层已经实现 `svc_at`（AT 解析）、`svc_log`（异步日志）、`svc_filter`（滤波）、`svc_frame`（CRC-16 组帧/解析）、
`svc_param`（**参数记录编解码 + 设备标识判据**，2026-09-28 订正：此前这里写着"参数存储等能力仍待开发"，
但 `svc_param` 早已落地并支撑 `AT24C04` 的 A/B 双槽记录；参数**存储介质与状态机**在 App 层的 `AO_Store`，
本层只负责编解码与校验）。

> [!note] 两条容易被抄错的约定（2026-09-28）
> - **AT 命令清单的唯一真相是 [[06-协议格式#命令一览]]**，本文件不复制命令表（复制必失真）。
> - **"这个值能不能当设备标识"** 由 `SVC_Param_CheckDeviceId()` 统一判定（非空 / 字符集 / 长度 / 出厂哨兵），
>   命令层写入与 4G 启动**共用同一个函数**；各写一份必然出现"一边收紧、一边放宽"。

## 职责

与硬件无关的中间处理：

- 协议打包 / 解析（上位机帧的组帧、校验、拆包）
- 参数存储（掉电保存的参数读写、默认值、版本迁移）
- 日志（分级、环形缓冲、异步输出）
- 数据滤波与换算（滑动平均、中值、标定曲线）

## 依赖规则

- 只允许调用 `App/driver/`、`App/bsp/` 以及 `ThirdParty/` 中的库
- **不允许** `#include "main.h"` / `stm32f1xx_hal.h` / `stm32f1xx.h`，不允许直接操作寄存器或外设
- 不允许调用 `App/app/` 的业务函数（依赖只能向下，不能向上）

## 命名与实现约定

| 项 | 约定 |
|---|---|
| 文件 | `svc_<模块>.c` / `svc_<模块>.h` |
| 函数 | `SVC_<模块>_<动作>()` |
| 类型 | `Svc<模块>`、`svc_<模块>_t` |
| 状态 | 优先写成无状态函数；确实需要状态时，做成纯数据结构或交给 App 层的 AO 持有 |

## 不该放在这里

- HAL / 寄存器 / 引脚操作 → 放 `App/bsp/`
- 器件时序与寄存器语义 → 放 `App/driver/`
- 状态机与业务规则 → 放 `App/app/`

## 落地检查清单

新增服务模块时：

1. 文件放在 `App/service/`，按上面的命名规则
2. Service 模块本身不是 AO；若业务需要新增 AO，按 `docs_sensor/05-任务说明.md#新增 AO 的步骤` 走，并更新 `App/app/app_signals.h` 与 `App/app/app_prio.h`
3. 运行 `App/tools/apply_qp_to_keil.ps1` 把新文件加入 Keil 分组（脚本会自动发现）
4. 同步 `docs_sensor/02-程序框架.md` 与相关文档的 `updated`

2026-11-01（#177）：通用AT语法解析支持本地fault/faultclear参数形态，执行/权限在App统一分发；BSP负责只读格式化，每页保持原192字节上限。服务不访问App或异常寄存器。验证：fault_test.ps1及register_test.ps1，协议见第06篇。
