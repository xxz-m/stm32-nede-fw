<# 主机验证历史Flash环形队列与掉电提交；不代替Keil或板端RTC/无线验证。 #>
param([string]$Gcc='D:\Qt\Tools\mingw1310_64\bin\gcc.exe',[switch]$Stop,[switch]$ProductionScan,[switch]$Polling)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$testRoot=Join-Path $PSScriptRoot 'tests'
$tempRoot=[IO.Path]::GetFullPath($env:TEMP).TrimEnd('\')
$taskDir=Join-Path $tempRoot ('sensor-history-test-'+[guid]::NewGuid().ToString('N'))
if([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($taskDir)) -ne $tempRoot) { throw '临时目录越界' }
New-Item -ItemType Directory -Path $taskDir | Out-Null
try {
    $include=@($testRoot,(Join-Path $projectRoot 'App\app'),(Join-Path $projectRoot 'App\bsp'),
               (Join-Path $projectRoot 'App\driver'),(Join-Path $projectRoot 'App\service'))
    $sources=@('App\driver\drv_storage.c','App\driver\drv_w25q32.c','App\driver\drv_w25q32_io.c','App\driver\drv_w25q32_power.c',
               'App\service\svc_storage.c','App\service\svc_param.c','App\service\svc_frame.c',
               'App\service\svc_config_record.c','App\service\svc_config_journal.c',
               'App\service\svc_config_scan.c','App\service\svc_config_save.c',
               'App\service\svc_history.c','App\service\svc_history_scan.c',
               'App\service\svc_history_write.c','App\service\svc_history_record.c',
               'App\app\store.c','App\app\store_params.c','App\app\store_scan.c',
               'App\app\measurement_config.c','App\tools\tests\history_test.c') |
               ForEach-Object { Join-Path $projectRoot $_ }
    $testExe=Join-Path $taskDir 'history_test.exe'
    # 两扇区缩小模型，写满/轮换与生产相同状态机，分区边界仍按真实4MiB布局验证。
    $arguments = @('-std=c11','-O2','-Wall','-Wextra','-Werror','-static','-DAPP_CFG_HISTORY_SECTORS=2') +
        @($include | ForEach-Object { '-I' + $_ }) + $sources + @('-o',$testExe)
    & $Gcc @arguments
    if($LASTEXITCODE -ne 0) { throw '历史队列主机编译失败' }
    & $testExe
    if($LASTEXITCODE -ne 0) { throw '历史队列回归失败' }
    $rtcExe=Join-Path $taskDir 'rtc_test.exe'
    $rtcArgs = @('-std=c11','-O2','-Wall','-Wextra','-Werror','-static')
    $rtcArgs += @($include | ForEach-Object { '-I' + $_ })
    $rtcArgs += '-I' + (Join-Path $projectRoot 'Drivers\STM32F1xx_HAL_Driver\Inc')
    $rtcArgs += @((Join-Path $testRoot 'rtc_test.c'),'-o',$rtcExe)
    & $Gcc @rtcArgs
    if($LASTEXITCODE -ne 0) { throw 'RTC寄存器模型编译失败' }
    & $rtcExe
    if($LASTEXITCODE -ne 0) { throw 'RTC寄存器模型回归失败' }
    $actorExe=Join-Path $taskDir 'history_actor_test.exe'
    $actorSources=@($sources | Where-Object { $_ -notlike '*\history_test.c' })
    $actorSources += Join-Path $projectRoot 'App\app\history.c'
    $actorSources += Join-Path $testRoot 'history_actor_test.c'
    $actorArgs=@('-std=c11','-O2','-Wall','-Wextra','-Werror','-static','-DTEST_HISTORY_MESSAGES','-DTEST_REAL_HISTORY')
    if(-not $ProductionScan) { $actorArgs += '-DAPP_CFG_HISTORY_SECTORS=2' }
    if($Polling) { $actorArgs += '-DAPP_CFG_STORE_DMA_SCAN_ENABLE=0' }
    $actorArgs += @($include | ForEach-Object { '-I' + $_ })
    $actorArgs += $actorSources
    if($Stop) {
        $actorArgs += '-DTEST_STOP_COORDINATOR'
        $actorArgs += Join-Path $projectRoot 'App\app\app_power.c'
    }
    $actorArgs += @('-o',$actorExe)
    & $Gcc @actorArgs
    if($LASTEXITCODE -ne 0) { throw '历史AO消息模型编译失败' }
    & $actorExe
    if($LASTEXITCODE -ne 0) { throw '历史AO消息模型回归失败' }
    $spiExe=Join-Path $taskDir 'spi_dma_event_test.exe'
    $spiArgs=@('-std=c11','-O2','-Wall','-Wextra','-Werror','-static')
    $spiArgs += @($include | ForEach-Object { '-I' + $_ })
    $spiArgs += @((Join-Path $testRoot 'spi_dma_event_test.c'),'-o',$spiExe)
    & $Gcc @spiArgs
    if($LASTEXITCODE -ne 0) { throw 'SPI DMA寄存器模型编译失败' }
    & $spiExe
    if($LASTEXITCODE -ne 0) { throw 'SPI DMA事件模型回归失败' }
} finally {
    if([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($taskDir)) -eq $tempRoot) {
        Remove-Item -LiteralPath $taskDir -Recurse -Force
    }
}
