<# 主机验证STOP协调、时钟/寄存器边界及实际业务AO；不替代Keil与实板电流验收。 #>
param([string]$Gcc='D:\Qt\Tools\mingw1310_64\bin\gcc.exe',[switch]$DebugWindow,[switch]$LegacyIo,[switch]$QuietDiag,[switch]$I2c)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$testRoot=Join-Path $PSScriptRoot 'tests'
$taskTempRoot=[IO.Path]::GetFullPath($env:TEMP).TrimEnd('\')
$taskDir=Join-Path $taskTempRoot ('sensor-stop-test-'+[guid]::NewGuid().ToString('N'))
if([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($taskDir)) -ne $taskTempRoot) { throw '临时路径越界' }
New-Item -ItemType Directory -Path $taskDir | Out-Null
try {
    $include=@($testRoot)
    $include+=@('App\app','App\bsp','App\driver','App\service','App\component\ble','App\component\modem','App\app_command','Drivers\STM32F1xx_HAL_Driver\Inc') | ForEach-Object { Join-Path $projectRoot $_ }
    $argsBase=@('-std=c11','-O2','-Wall','-Wextra','-Werror','-static','-DTEST_STOP_COORDINATOR','-DTEST_HISTORY_MESSAGES')
    if($DebugWindow) { $argsBase += '-DAPP_CFG_STOP_DEBUG_WINDOW_ENABLE=1' }
    if($LegacyIo) { $argsBase += '-DAPP_CFG_STOP_IO_ENABLE=0' }
    if($QuietDiag) { $argsBase += '-DAPP_CFG_STOP_DIAG_ENABLE=0' }
    if($I2c) { $argsBase += '-DAPP_CFG_I2C_ENABLE=1' }
    $argsBase+=@($include | ForEach-Object { '-I'+$_ })
    $exe=Join-Path $taskDir 'stop_test.exe'
    $sources=@('App\app\app_power.c','App\app\system_power.c','App\tools\tests\stop_test.c') | ForEach-Object { Join-Path $projectRoot $_ }
    & $Gcc @argsBase @sources -o $exe
    if($LASTEXITCODE -ne 0) { throw 'STOP协调测试编译失败' }; & $exe
    if($LASTEXITCODE -ne 0) { throw 'STOP协调回归失败' }
    $exe=Join-Path $taskDir 'stop_hardware_test.exe'
    $hwArgs=$argsBase+@(('-I'+(Join-Path $projectRoot 'Core\Inc')),
        ('-I'+(Join-Path $projectRoot 'Drivers\CMSIS\Device\ST\STM32F1xx\Include')))
    & $Gcc @hwArgs (Join-Path $testRoot 'stop_hardware_test.c') -o $exe
    if($LASTEXITCODE -ne 0) { throw 'STOP寄存器模型编译失败' }; & $exe
    if($LASTEXITCODE -ne 0) { throw 'STOP寄存器模型回归失败' }
    if(!$I2c) {
        $exe=Join-Path $taskDir 'i2c_disabled_test.exe'
        & $Gcc @hwArgs (Join-Path $testRoot 'i2c_disabled_test.c') -o $exe
        if($LASTEXITCODE -ne 0) { throw 'I2C关闭模型编译失败' }; & $exe
        if($LASTEXITCODE -ne 0) { throw 'I2C关闭模型回归失败' }
    }
    $exe=Join-Path $taskDir 'node_idle_test.exe'
    $sources=@('App\app\app_power.c','App\service\svc_at.c','App\tools\tests\node_idle_test.c') | ForEach-Object { Join-Path $projectRoot $_ }
    & $Gcc @argsBase @sources -o $exe
    if($LASTEXITCODE -ne 0) { throw 'Node睡眠模型编译失败' }; & $exe
    if($LASTEXITCODE -ne 0) { throw 'Node睡眠模型回归失败' }
    $exe=Join-Path $taskDir 'stop_queue_test.exe'
    $queueArgs=$argsBase+@('-DTEST_QUEUE_RUNTIME')
    $sources=@('App\app\app_power.c','App\app\system_power.c','App\tools\tests\stop_queue_test.c') | ForEach-Object { Join-Path $projectRoot $_ }
    & $Gcc @queueArgs @sources -o $exe
    if($LASTEXITCODE -ne 0) { throw 'STOP队列模型编译失败' }; & $exe
    if($LASTEXITCODE -ne 0) { throw 'STOP队列模型回归失败' }
} finally {
    if([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($taskDir)) -eq $taskTempRoot) { Remove-Item -LiteralPath $taskDir -Recurse -Force }
}
