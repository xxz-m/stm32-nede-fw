# SerialAssistant

基于 Qt 6、QML、Qt SerialPort 和 EvolveUI 风格组件实现的独立串口助手。

当前第一阶段支持：

- 串口自动枚举与手动刷新
- 波特率、数据位、校验位、停止位和流控配置
- 串口打开、关闭和热插拔错误提示
- UTF-8 文本非阻塞接收与发送
- 无、LF、CR、CRLF 行尾选择
- 串口参数记忆和深浅主题

## 数据导出与地图

地图界面暂时停用，接收区占满可用宽度；启动时不再创建地图瓦片代理，也不再依赖 Qt Location / Positioning。

点击接收区“导出”，选择 TXT 文件保存。文件为 UTF-8（带 BOM），包含完整日期时间、收发方向和内容。云端记录保留完整 MQTT 主题及原始 JSON，不受摘要显示和关键词过滤影响；串口记录按文本或 HEX 模式导出。导出的是当前缓存（最多最近 5000 条），清空或已被缓存淘汰的记录不包含在内。

验证：接收几条 MQTT 或串口数据，点击“导出”保存到含中文或空格的路径，用文本编辑器确认时间戳、完整主题和原始 JSON；取消保存应不产生文件；无记录或保存失败时应有提示。地图不应出现，接收和发送仍可用。

## 构建

```powershell
& 'D:\qt\Tools\CMake_64\bin\cmake.exe' `
  -S . `
  -B build `
  -G Ninja `
  -DCMAKE_BUILD_TYPE=Debug `
  -DCMAKE_PREFIX_PATH='D:\qt\6.11.1\mingw_64' `
  -DCMAKE_MAKE_PROGRAM='D:\qt\Tools\Ninja\ninja.exe' `
  -DCMAKE_CXX_COMPILER='D:\qt\Tools\mingw1310_64\bin\g++.exe'

& 'D:\qt\Tools\CMake_64\bin\cmake.exe' --build build
```

EvolveUI 组件的许可证见 `LICENSES/EvolveUI-MIT.txt`。


## 2026-10-11 验证记录

- Qt 6.11.1 / MinGW 13.1：CMake 配置成功；`cmake --build build/txt-export --parallel 8` 完整编译链接成功。编译有 1 条既有警告：`main.cpp` 日志处理函数未检查 `QFile::open()` 返回值。
- 临时离屏 Qt 验证程序：27 项检查通过，包括中文和空格路径、UTF-8 BOM、完整 MQTT 主题与原始 JSON、不受关键词过滤影响、无重复导出、毫秒时间戳、串口 HEX、空记录、保存失败、覆盖保存，以及导出按钮打开/取消/确认保存窗口。
- 既有 QML `EOptRow.enabled` 遮蔽基类属性提示仍存在；离屏平台的字体提示不影响 TXT 保存。
- 已部署运行库的新版：`build/txt-export/SerialAssistant.exe`。移除 Qt 的 PATH 后离屏启动成功；尚未验证真实串口/MQTT 硬件收发及 Windows 原生保存窗口的鼠标交互。
- 原 Qt Creator 构建目录的 EXE 被占用，未覆盖正在运行的旧程序。关闭旧程序后也可在 Qt Creator 重新构建。

## YMODEM 单文件发送（2026-11-01）

本目录为本项目上位机，新增“YMODEM 文件发送”卡片，位于串口发送区下方；云端模式不显示。

使用步骤：

1. 选择串口并打开，使用 8 数据位、无校验、1 停止位；禁止软件流控。设备使用什么波特率，上位机就配置相同值。
2. 点击“选择文件”，选择需要传输的本地文件；中文和空格路径可用。
3. 在设备上启用 YMODEM 接收，再点击“YMODEM 发送”。等待接收端发送 `C` 后才发送文件头；最多等待 60 秒。
4. 可选 1K 块或 128B 块。界面显示已确认字节、进度、阶段和累计重传次数；收到结束空文件头的 ACK 后才显示完成。
5. 点击“取消”发送 CAN 并释放串口。关闭串口、设备断开、文件读取失败或超时重试用尽会中止。

标准模式为 YMODEM-CRC 单文件批次：128 字节文件头、CRC16-XMODEM、数据块序号回绕、EOT 结束握手、空文件头结束批次；不支持 YMODEM-g 或多文件选择。支持两次 EOT 以及直接确认一次 EOT 的接收端。每个待确认阶段最多重传 10 次，缺省应答超时为 10 秒加上该波特率下的数据发送时间。仅按 ACK 确认的实际文件字节计算进度，末块填充不计入文件长度。

传统接收端按 ASCII 解析头：文件名含空格或非 ASCII 字符时，线上文件名使用 `firmware.bin`，本地文件内容不变。过长的文件名会在发送前拒绝。

传输独占已有串口实例，自动停止循环发送；期间禁止文本/HEX 手动发送、循环发送、串口设置和数据源切换。协议控制字不会混入普通终端记录。取消后不自动恢复循环发送；终端记录只追加本次完成或错误结果。

**固件兼容性：当前 `../bootloadr` 仍使用 `IAP1` 自定义协议，不能直接接收此 YMODEM 发送。** 本轮没有更改 STM32 固件；设备必须另行实现 YMODEM 接收、镜像校验和写保护，才能用于本工程升级。YMODEM 的发送完成只表示传输协议成功，不证明设备已经烧录或通过镜像安全校验。

实现为项目独立代码，没有引入第三方协议库。协议依据 [Forsberg XMODEM/YMODEM Protocol Reference（原文镜像）](https://android.googlesource.com/platform/external/syslinux/+/refs/heads/oreo-m7-release/com32/libupload/ymodem.txt)，异步串口接口依据 [Qt QSerialPort 文档](https://doc.qt.io/qt-6/qserialport.html)。

### 构建与模拟验证

在本目录运行（使用已有 Qt 6.11.1、MinGW 13.1）：

```powershell
$env:PATH = 'D:\Qt\6.11.1\mingw_64\bin;D:\Qt\Tools\mingw1310_64\bin;' + $env:PATH
& 'D:\Qt\Tools\CMake_64\bin\cmake.exe' -S . -B build/ymodem-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DSERIAL_ASSISTANT_BUILD_TESTS=ON -DCMAKE_PREFIX_PATH=D:/Qt/6.11.1/mingw_64 -DCMAKE_MAKE_PROGRAM=D:/Qt/Tools/Ninja/ninja.exe -DCMAKE_CXX_COMPILER=D:/Qt/Tools/mingw1310_64/bin/g++.exe -DCMAKE_RC_COMPILER=D:/Qt/Tools/mingw1310_64/bin/windres.exe
& 'D:\Qt\Tools\CMake_64\bin\cmake.exe' --build build/ymodem-release --parallel 8
& 'D:\Qt\Tools\CMake_64\bin\ctest.exe' --test-dir build/ymodem-release --output-on-failure
```

模拟测试不连接串口或云端。实板还需验证接收端正常握手、NAK 重传、接收端取消、断开恢复及完整文件一致性。

### 改动日志：2026-11-01 #1

- **类型**：新增 / 配置 / 文档。
- **变更**：`backend/protocol/ymodem_*` 协议与控制器，串口互斥与收发分流，发送区新增 QML 卡片，CMake 测试目标；同步根目录和本目录的 AGENTS.md。
- **原因**：用户明确要求本项目上位机增加 YMODEM 文件发送，并保留后续固件接收端的兼容性边界。
- **验证**：上述 CMake 配置和 Qt 6.11.1 / MinGW 13.1 Release 构建完成，0 error；保留 1 条既有 `main.cpp` 未检查日志文件打开返回值的 warning。`ctest --test-dir build/ymodem-release --output-on-failure` 为 **2/2 通过**：协议测试覆盖 CRC、0/1/127/128/129/1024/1025 字节、257 块以上序号回绕、拆包/合包、丢确认重传、单/双 EOT、结束头重传、用户与远端取消、超时上限、文件变化、中文路径及未开串口拒绝；离屏界面测试验证真实 QML 的选择、开始、取消、进度和禁用状态。
  - 工程检查：CMake 源文件引用缺失 **0**，新增协议 C++ 文件 UTF-8 BOM 检查通过，AGENTS.md 的 UTF-8/CRLF 检查通过。固件文件和协议未修改，因此未触发 Keil 或 QP 中断审计。
  - 发布包移除开发环境 PATH 后离屏运行 5 秒，完整 Main.qml 加载成功，20 个 Qt DLL 均来自发布包；无缺模块、ReferenceError、TypeError 或致命错误。保留既有 `EOptRow.enabled` 提示及离屏字体目录提示。
  - 部署工具提示未找到 Direct3D 12 的 DXC 文件；应用仍可使用现有渲染后端，本轮未验证 D3D12。尚无真实串口/MQTT 测试结果。
- **遗留**：没有实板传输结果；STM32 Bootloader 尚未支持 YMODEM。本轮不宣称可直接升级现有固件。

### 本轮可运行版本

- 程序：`dist/SerialAssistant-YMODEM-win64-20261101/SerialAssistant.exe`
- 完整便携包：`dist/SerialAssistant-YMODEM-win64-20261101.zip`

完整解压后双击 EXE，保留 DLL、qml 和 platforms 等同级目录。旧发布包保留。本版本新增 YMODEM 发送功能，不将现有 Bootloader 自动变更为 YMODEM 接收端。
