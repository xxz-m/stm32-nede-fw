<# 主机验证真实采样调度、蓝牙窗口与 MQTT 发布状态机；不代替 L1/L5。 #>
param(
    [string]$Gcc = 'D:\Qt\Tools\mingw1310_64\bin\gcc.exe',
    [ValidateSet('Current', 'MN316', 'ML307C')][string]$Backend = 'Current',
    [switch]$Power,
    [switch]$Fault,
    [switch]$Devices,
    [switch]$Stop,
    [switch]$ResetSleep,
    [switch]$SensorIdle,
    [switch]$LegacyStartup
)
$ErrorActionPreference = 'Stop'
if($ResetSleep -and (!$Power -or !$Stop)) { throw 'ResetSleep需要Power和Stop事件链' }
if (-not (Test-Path -LiteralPath $Gcc)) { throw '请用 -Gcc 指定主机 MinGW gcc.exe' }
$projectRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$testRoot = Join-Path $PSScriptRoot 'tests'
$taskTempRoot = [IO.Path]::GetFullPath($env:TEMP).TrimEnd('\')
$taskWorkDir = Join-Path $taskTempRoot ('sensor-workflow-test-' + [guid]::NewGuid().ToString('N'))
if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($taskWorkDir)) -ne $taskTempRoot) {
    throw '测试路径越出系统临时目录'
}
New-Item -ItemType Directory -Path $taskWorkDir | Out-Null
try {
    $include = @($testRoot, (Join-Path $projectRoot 'App\app'),
                 (Join-Path $projectRoot 'App\bsp'), (Join-Path $projectRoot 'App\driver'),
                 (Join-Path $projectRoot 'App\service'), (Join-Path $projectRoot 'App\component\modem'),
                 (Join-Path $projectRoot 'App\component\modem\backend'),
                 (Join-Path $projectRoot 'App\component\ble'))
    $include += Join-Path $projectRoot 'App\app_command'
    $sources = @('App\app\sensor_cycle.c', 'App\app\ble_runtime.c', 'App\app\report_period.c', 'App\app\modem_history.c', 'App\app\modem_clock.c',
                 'App\service\svc_param.c', 'App\service\svc_frame.c',
                 'App\service\svc_filter.c', 'App\component\ble\ble_component.c',
                 'App\component\ble\ble_protocol.c', 'App\component\ble\ble_advertising.c',
                 'App\component\ble\backend\ble_vg6328.c', 'App\component\modem\modem_at.c',
                 'App\component\modem\modem_command.c', 'App\component\modem\modem_lifecycle.c',
                 'App\component\modem\backend\modem_mn316.c',
                  'App\component\modem\backend\modem_ml307c.c',
                 'App\component\modem\backend\modem_ml307c_verify.c',
                 'App\component\modem\backend\modem_ml307c_verify_parse.c',
                 'App\component\modem\backend\modem_nt26.c',
                 'App\tools\tests\workflow_test.c') | ForEach-Object { Join-Path $projectRoot $_ }
    $testExe = Join-Path $taskWorkDir 'workflow_test.exe'
    $arguments = @('-std=c11','-O2','-Wall','-Wextra','-Werror','-static') +
                 @($include | ForEach-Object { '-I' + $_ }) + $sources + @('-o', $testExe)
    if($Fault -and !$Power) {
        if($Backend -ne 'ML307C') { throw 'Fault使用ML307C诊断模型' }
        $arguments=@($arguments | Where-Object { $_ -notlike '*\workflow_test.c' })
        $arguments+=@('-DTEST_FAULT_REAL')
        $arguments+=@('App\tools\tests\fault_json_test.c','App\app\modem_fault.c') | ForEach-Object { Join-Path $projectRoot $_ }
    }
    # 编译期选择后端，验证共用组件时不改工作区配置文件。
    if ($Backend -eq 'MN316') { $arguments += '-DAPP_CFG_MODEM_BACKEND=1' }
    if ($Backend -eq 'ML307C') { $arguments += '-DAPP_CFG_MODEM_BACKEND=3' }
    if ($LegacyStartup) { $arguments += '-DAPP_CFG_MODEM_STARTUP_VERIFY_ENABLE=0' }
    if($Power) {
        if($Devices) { throw 'Power和Devices请分别运行' }
        if($Backend -eq 'MN316') { throw 'Power事件链使用当前ML307C后端，旧后端请运行普通workflow回归' }
        $arguments=@($arguments | Where-Object { $_ -notlike '*\workflow_test.c' })
        $arguments += @('-DTEST_MODEM_POWER','-DTEST_HISTORY_MESSAGES')
        if($Fault) {
            $arguments += @('-DTEST_FAULT_RECORDS','-DBSP_FAULT_HOST_TEST')
            $arguments += @('App\bsp\bsp_fault_record.c','App\bsp\bsp_fault_query.c') | ForEach-Object { Join-Path $projectRoot $_ }
        }
        $arguments += @('App\tools\tests\modem_power_test.c','App\app\modem_power.c','App\app\modem_fault.c','App\app\modem_report.c','App\driver\drv_button.c',
            'App\app\app_register.c','App\app\app_register_command.c','App\app\app_register_sync.c',
            'App\app\cloud_command.c','App\app\measurement_config.c','App\service\svc_register.c','App\service\svc_at.c') |
            ForEach-Object { Join-Path $projectRoot $_ }
        if($Stop) {
            $arguments += '-DTEST_STOP_COORDINATOR'
            if($ResetSleep) { $arguments += '-DTEST_RESET_SLEEP_REAL' }
            $arguments += Join-Path $projectRoot 'App\app\app_power.c'
        }
    }
    if($Devices) {
        $arguments=@($arguments | Where-Object { $_ -notlike '*\workflow_test.c' })
        $arguments += '-DTEST_BLE_POWER'
        $arguments += @('App\tools\tests\ble_power_test.c','App\app\ble_power.c') |
            ForEach-Object { Join-Path $projectRoot $_ }
        if($Stop) {
            $arguments += @('-DTEST_STOP_COORDINATOR','-DTEST_HISTORY_MESSAGES')
            $arguments += Join-Path $projectRoot 'App\app\app_power.c'
        }
    }
    if($SensorIdle) {
        $arguments=@($arguments | Where-Object { $_ -notlike '*\workflow_test.c' })
        $arguments+=@('-DTEST_STOP_COORDINATOR','-DTEST_HISTORY_MESSAGES')
        $arguments+=@('App\tools\tests\sensor_idle_test.c','App\app\app_power.c') |
            ForEach-Object { Join-Path $projectRoot $_ }
    }
    & $Gcc @arguments
    if ($LASTEXITCODE -ne 0) { throw '主机测试编译失败' }
    & $testExe
    if ($LASTEXITCODE -ne 0) { throw '业务流程测试失败' }
    if($Power -or $Devices) {
        $uartExe=Join-Path $taskWorkDir 'modem_uart_power_test.exe'
        $uartArgs=@('-std=c11','-O2','-Wall','-Wextra','-Werror','-static')
        $uartArgs += @($include | ForEach-Object { '-I' + $_ })
        $uartArgs += '-I' + (Join-Path $projectRoot 'Drivers\STM32F1xx_HAL_Driver\Inc')
        $uartArgs += '-I' + (Join-Path $projectRoot 'Core\Inc')
        $uartArgs += @((Join-Path $testRoot 'modem_uart_power_test.c'),'-o',$uartExe)
        if($Devices) { $uartArgs += '-DTEST_BLE_UART' }
        & $Gcc @uartArgs
        if($LASTEXITCODE -ne 0) { throw '4G UART电源模型编译失败' }
        & $uartExe
        if($LASTEXITCODE -ne 0) { throw '4G UART电源模型回归失败' }
    }
} finally {
    # 删除前核对绝对路径，仅清理本次生成的测试目录。
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($taskWorkDir)) -eq $taskTempRoot) {
        Remove-Item -LiteralPath $taskWorkDir -Recurse -Force
    }
}
