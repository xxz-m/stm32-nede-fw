<# 工具层：故障保留区、健康协调及低功耗喂狗主机模型；不代替实板。 #>
param([string]$Gcc='D:\Qt\Tools\mingw1310_64\bin\gcc.exe')
$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
$tempRoot=[IO.Path]::GetFullPath($env:TEMP)
$dir=Join-Path $tempRoot ('sensor-fault-'+[guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($dir) | Out-Null
try {
    $includes=@('App/tools/tests','App/app','App/bsp','App/driver','App/service','App/component/ble','App/component/modem','App/app_command') | ForEach-Object { '-I'+(Join-Path $root $_) }
    $argsBase=@('-std=c11','-O2','-Wall','-Wextra','-Werror','-static','-DTEST_FAULT_REAL','-DBSP_FAULT_HOST_TEST','-DTEST_STOP_COORDINATOR','-DTEST_HISTORY_MESSAGES')+$includes
    $sources=@('App/tools/tests/fault_test.c','App/bsp/bsp_fault_record.c','App/bsp/bsp_fault_query.c') | ForEach-Object { Join-Path $root $_ }
    & $Gcc @argsBase @sources -o (Join-Path $dir 'fault.exe')
    if($LASTEXITCODE) { throw '故障模型编译失败' }
    & (Join-Path $dir 'fault.exe');if($LASTEXITCODE) { throw '故障模型失败' }
    $hwArgs=$argsBase+@('-DTEST_WATCHDOG_MAINT',('-I'+(Join-Path $root 'Core/Inc')),('-I'+(Join-Path $root 'Drivers/STM32F1xx_HAL_Driver/Inc')),('-I'+(Join-Path $root 'Drivers/CMSIS/Device/ST/STM32F1xx/Include')))
    & $Gcc @hwArgs (Join-Path $root 'App/tools/tests/watchdog_register_test.c') -o (Join-Path $dir 'iwdg.exe')
    if($LASTEXITCODE) { throw 'IWDG模型编译失败' }
    & (Join-Path $dir 'iwdg.exe');if($LASTEXITCODE) { throw 'IWDG模型失败' }
    & $Gcc @hwArgs (Join-Path $root 'App/tools/tests/stop_hardware_test.c') -o (Join-Path $dir 'maint.exe')
    if($LASTEXITCODE) { throw '维护唤醒模型编译失败' }
    & (Join-Path $dir 'maint.exe');if($LASTEXITCODE) { throw '维护唤醒模型失败' }
} finally {
    if([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($dir)) -eq $tempRoot.TrimEnd('\')) { Remove-Item -LiteralPath $dir -Recurse -Force }
}
