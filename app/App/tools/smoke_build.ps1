<# GCC 构建烟测入口，不能代替 Keil 或实板验证。 #>
$ErrorActionPreference = 'Stop'
& python (Join-Path $PSScriptRoot 'build_gcc.py')
if ($LASTEXITCODE -ne 0) { throw 'App GCC 构建失败' }
