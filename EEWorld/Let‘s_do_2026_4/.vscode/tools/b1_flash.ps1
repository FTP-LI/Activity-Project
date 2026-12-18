$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$root  = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$stage = ((Get-Content (Join-Path $root '.vscode\active_stage.txt') -Encoding UTF8) | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1).Trim()
$proj  = Join-Path $root "任务\$stage"

$evMap = @{ '01'='B1_测试'; '02'='B2_测试'; '03'='B3_测试'; '04'='B4_测试'; '05'='A1_测试'; '06'='A2_测试'; '07'='A3_测试' }
$ev    = $evMap[$stage.Substring(0,2)]
if (-not $ev) { $ev = 'MISC_测试' }
$test  = Join-Path $root "安装记录\$ev"
New-Item -ItemType Directory -Force -Path $test | Out-Null
$code  = $ev.Substring(0,2)
$log   = Join-Path $test "${code}_flash_log.txt"

$bundle = Join-Path $env:LOCALAPPDATA 'stm32cube\bundles'
$cli    = Join-Path $bundle 'programmer\2.24.0+st.1\bin\STM32_Programmer_CLI.exe'
$tmpf   = Join-Path $env:TEMP 'b1_flash.txt'
$buildDir = Join-Path $proj 'build\Debug'

$script:out = New-Object System.Collections.Generic.List[string]
function Say([string]$line) { $script:out.Add([string]$line); Write-Host $line }

Say "=== $code flash @ $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="
Say "active stage = $stage"
Say ""

$elf = $null
if (Test-Path $buildDir) { $elf = Get-ChildItem $buildDir -Filter '*.elf' -File | Select-Object -First 1 }
if ($null -eq $elf) {
    Say "ERROR: $buildDir 下找不到 .elf，请先运行“构建”任务编译当前任务。"
    [System.IO.File]::WriteAllLines($log, $script:out, (New-Object System.Text.UTF8Encoding($true)))
    exit 1
}

Say "> STM32_Programmer_CLI -c port=SWD mode=UR -w $($elf.Name) -v -rst   (cwd = build\Debug)"
Say ""
# The CLI rejects the non-ASCII project path in arguments, so use a relative file name
Push-Location $buildDir
& $cli -c port=SWD mode=UR -w $elf.Name -v -rst *> $tmpf
$rc = $LASTEXITCODE
Pop-Location
foreach ($l in (Get-Content $tmpf)) { Say $l }
Say ""
if ($rc -eq 0) { Say "=== $code flash OK (exit code 0) ===" } else { Say "=== $code flash FAILED (exit code $rc) ===" }

[System.IO.File]::WriteAllLines($log, $script:out, (New-Object System.Text.UTF8Encoding($true)))
exit $rc
