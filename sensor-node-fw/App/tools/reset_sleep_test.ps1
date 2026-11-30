<# 工具层：计划复位休眠的真实BSP主机模型；不替代Keil或实板验收。 #>
param([string]$Gcc='D:\Qt\Tools\mingw1310_64\bin\gcc.exe')
$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
$tempRoot=[IO.Path]::GetFullPath($env:TEMP).TrimEnd('\')
$dir=Join-Path $tempRoot ('sensor-reset-sleep-'+[guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($dir) | Out-Null
try {
    $includes=@('App/tools/tests','App/app','App/bsp','App/driver','App/service','App/component/ble','App/component/modem','App/app_command','Drivers/STM32F1xx_HAL_Driver/Inc','Core/Inc') | ForEach-Object { '-I'+(Join-Path $root $_) }
    $argsBase=@('-std=c11','-O2','-Wall','-Wextra','-Werror','-static','-DTEST_STOP_COORDINATOR','-DTEST_FAULT_REAL','-DTEST_RESET_SLEEP_REAL','-DAPP_CFG_RESET_SLEEP_BOOT_GUARD=100U')+$includes
    & $Gcc @argsBase (Join-Path $root 'App/tools/tests/reset_sleep_test.c') -o (Join-Path $dir 'reset.exe')
    if($LASTEXITCODE) { throw '复位休眠模型编译失败' }
    & (Join-Path $dir 'reset.exe');if($LASTEXITCODE) { throw '复位休眠模型失败' }
    $hwArgs=@($argsBase | Where-Object { $_ -ne '-DTEST_FAULT_REAL' -and $_ -ne '-DTEST_RESET_SLEEP_REAL' })
    $hwArgs+=@('-DTEST_RESET_SLEEP_PATH','-DTEST_HISTORY_MESSAGES',('-I'+(Join-Path $root 'Drivers/CMSIS/Device/ST/STM32F1xx/Include')))
    & $Gcc @hwArgs (Join-Path $root 'App/tools/tests/stop_hardware_test.c') -o (Join-Path $dir 'reset-entry.exe')
    if($LASTEXITCODE) { throw '复位准入模型编译失败' }
    & (Join-Path $dir 'reset-entry.exe');if($LASTEXITCODE) { throw '复位准入模型失败' }
} finally {
    if([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($dir)) -eq $tempRoot) { Remove-Item -LiteralPath $dir -Recurse -Force }
}
