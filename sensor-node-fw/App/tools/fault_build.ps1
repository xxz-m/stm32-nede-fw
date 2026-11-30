<# 工程工具层：生成源内容标识并归档同版调试镜像；UTF-8，Keil构建钩子。 #>
param([switch]$Archive)
$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot)
$objects=Join-Path $root 'MDK-ARM/Objects'
[IO.Directory]::CreateDirectory($objects) | Out-Null
$header=Join-Path $objects 'fault_build_id.h'
if(-not $Archive) {
    $files=@(@('App','Core','Qpc','ThirdParty','Drivers/STM32F1xx_HAL_Driver','Drivers/CMSIS/Include','Drivers/CMSIS/Device/ST/STM32F1xx/Include') | ForEach-Object { Get-ChildItem (Join-Path $root $_) -Recurse -File } | Where-Object { $_.Extension -in '.c','.h','.sct','.ps1' })
    $files+=Get-Item (Join-Path $root 'sensor-node-fw.ioc'),(Join-Path $root 'MDK-ARM/startup_stm32f103xe.s'),(Join-Path $root 'MDK-ARM/sensor-node-fw.uvprojx')
    $files=@($files | Sort-Object FullName)
    $fileSha=[Security.Cryptography.SHA256]::Create()
    $list=($files | ForEach-Object { $_.FullName.Substring($root.Length)+':'+[BitConverter]::ToString($fileSha.ComputeHash([IO.File]::ReadAllBytes($_.FullName))) }) -join "`n"
    $sha=[Security.Cryptography.SHA256]::Create()
    $id=([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($list)))).Replace('-','').Substring(0,16).ToLowerInvariant()
    $content='#define BSP_FAULT_BUILD_ID "'+$id+'"'+"`r`n"
    if(-not (Test-Path $header) -or [IO.File]::ReadAllText($header) -ne $content) { [IO.File]::WriteAllText($header,$content,(New-Object Text.UTF8Encoding($false))) }
    Write-Output ('fault build id: '+$id)
} else {
    $id=([IO.File]::ReadAllText($header) -split '"')[1]
    $dest=Join-Path $root ('MDK-ARM/Objects/fault-archives/'+$id)
    [IO.Directory]::CreateDirectory($dest) | Out-Null
    foreach($ext in 'axf','map','bin') {
        $file=Get-ChildItem (Join-Path $root 'MDK-ARM') -Recurse -File -Filter ('sensor-node-fw.'+$ext) | Where-Object { $_.FullName -notlike '*fault-archives*' } | Select-Object -First 1
        if(-not $file) { throw ('missing artifact: '+$ext) }
        Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $dest $file.Name) -Force
    }
    Write-Output ('fault archive: '+$dest)
}
