$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$root  = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$stage = ((Get-Content (Join-Path $root '.vscode\active_stage.txt') -Encoding UTF8) | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1).Trim()

$evMap = @{ '01'='B1_测试'; '02'='B2_测试'; '03'='B3_测试'; '04'='B4_测试'; '05'='A1_测试'; '06'='A2_测试'; '07'='A3_测试' }
$ev    = $evMap[$stage.Substring(0,2)]
if (-not $ev) { $ev = 'B2_测试' }
$test  = Join-Path $root "安装记录\$ev"
New-Item -ItemType Directory -Force -Path $test | Out-Null
$code  = $ev.Substring(0,2)
$py    = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\python.exe'
$log   = Join-Path $PSScriptRoot 'serial_log.py'
if (-not (Test-Path $py)) { $py = 'python' }

$secs = 60
$envFile = Join-Path $root '.vscode\record_seconds.txt'
if (Test-Path $envFile) {
    $v = (Get-Content $envFile -Encoding UTF8 | Select-Object -First 1).Trim()
    if ($v -match '^\d+$') { $secs = [int]$v }
}

Write-Host "=== $code UART continuous log: $secs s, stage $stage, Ctrl+C to stop early ==="
& $py -B $log 'COM7' "$secs" (Join-Path $test "${code}_stats_raw.txt") (Join-Path $test "${code}_stats.csv")
