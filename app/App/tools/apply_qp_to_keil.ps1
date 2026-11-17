<# App 工程恢复入口；F103C8/QV，具体修补由同目录 Python 脚本实现。 #>
$ErrorActionPreference = 'Stop'
& python (Join-Path $PSScriptRoot 'apply_qp_to_keil.py')
if ($LASTEXITCODE -ne 0) { throw 'App 工程恢复失败' }
