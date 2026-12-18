$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$root  = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$stage = ((Get-Content (Join-Path $root '.vscode\active_stage.txt') -Encoding UTF8) | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1).Trim()
$py    = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\python.exe'
$mon   = Join-Path $PSScriptRoot 'serial_monitor.py'
if (-not (Test-Path $py)) { $py = 'python' }
Write-Host "=== serial monitor (COM7 115200 8N1, streaming UTF-8) | stage: $stage | Ctrl+C to stop ==="
& $py -B $mon 'COM7' '115200'
