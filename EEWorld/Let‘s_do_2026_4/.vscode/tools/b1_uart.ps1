$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$root  = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$stage = ((Get-Content (Join-Path $root '.vscode\active_stage.txt') -Encoding UTF8) | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1).Trim()

$evMap = @{ '01'='B1_测试'; '02'='B2_测试'; '03'='B3_测试'; '04'='B4_测试'; '05'='A1_测试'; '06'='A2_测试'; '07'='A3_测试' }
$ev    = $evMap[$stage.Substring(0,2)]
if (-not $ev) { $ev = 'B1_测试' }
$test  = Join-Path $root "安装记录\$ev"
New-Item -ItemType Directory -Force -Path $test | Out-Null
$code  = $ev.Substring(0,2)
$py    = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\python.exe'
$cap   = Join-Path $PSScriptRoot 'serial_capture.py'
if (-not (Test-Path $py)) { $py = 'python' }

$script:out = New-Object System.Collections.Generic.List[string]
function Say([string]$line) { $script:out.Add([string]$line); Write-Host $line }

Say "=== $code UART capture @ $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="
Say "active stage = $stage"
Say ""

$runs = @(
    @{ n = 1; txt = "${code}_uart.txt";        raw = "${code}_uart.bin" },
    @{ n = 2; txt = "${code}_uart_reset2.txt"; raw = "${code}_uart_reset2.bin" }
)
foreach ($r in $runs) {
    Say "---- cold start / reset #$($r.n) : open COM7 115200 8N1 then pulse NRST via ST-LINK ----"
    & $py -B $cap 'COM7' '3.0' (Join-Path $test $r.raw) (Join-Path $test $r.txt) | ForEach-Object { Say $_ }
    Say ""
}
Say "=== $code UART capture finished ==="
[System.IO.File]::WriteAllLines((Join-Path $test "${code}_uart_capture_log.txt"), $script:out, (New-Object System.Text.UTF8Encoding($true)))
