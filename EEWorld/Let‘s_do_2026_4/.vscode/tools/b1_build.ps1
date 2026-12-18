$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$root  = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$stage = ((Get-Content (Join-Path $root '.vscode\active_stage.txt') -Encoding UTF8) | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1).Trim()
$proj  = Join-Path $root "任务\$stage"

# STM32CubeCLT bundles installed by STM32 VS Code Extension (cube bundle install)
$bundle = Join-Path $env:LOCALAPPDATA 'stm32cube\bundles'
$gcc    = Join-Path $bundle 'gnu-tools-for-stm32\15.3.1+st.1\bin'
$cmb    = Join-Path $bundle 'cmake\4.4.3+st.1\bin'
$nib    = Join-Path $bundle 'ninja\1.13.2+st.1\bin'
$env:Path = "$gcc;$cmb;$nib;" + $env:Path

$evMap = @{ '01'='B1_测试'; '02'='B2_测试'; '03'='B3_测试'; '04'='B4_测试'; '05'='A1_测试'; '06'='A2_测试'; '07'='A3_测试' }
$ev    = $evMap[$stage.Substring(0,2)]
if (-not $ev) { $ev = 'MISC_测试' }
$test  = Join-Path $root "安装记录\$ev"
New-Item -ItemType Directory -Force -Path $test | Out-Null
$code  = $ev.Substring(0,2)
$log   = Join-Path $test "${code}_build_log.txt"
$tmp   = Join-Path $env:TEMP 'b1_io'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

$script:out = New-Object System.Collections.Generic.List[string]
function Say([string]$line) { $script:out.Add([string]$line); Write-Host $line }

Say "=== $code clean build @ $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="
Say "active stage = $stage"
Say "project dir  = $proj"
Say ""
if (-not (Test-Path (Join-Path $proj 'CMakeLists.txt'))) {
    Say "ERROR: 当前任务目录还不是可编译的 CubeMX/CMake 工程（缺少 CMakeLists.txt）。"
    Say "      请先用 STM32CubeMX 在该任务目录生成工程，或把 .vscode\active_stage.txt 改回其他任务（当前：$stage）。"
    [System.IO.File]::WriteAllLines($log, $script:out, (New-Object System.Text.UTF8Encoding($true)))
    exit 1
}
Set-Location $proj

Say "=== Toolchain ==="
Say ((& "$gcc\arm-none-eabi-gcc.exe" --version) | Select-Object -First 1)
Say ((& "$cmb\cmake.exe" --version) | Select-Object -First 1)
Say ("ninja " + (& "$nib\ninja.exe" --version))
Say ""

Say "=== Clean: remove build\Debug ==="
if (Test-Path build) { Remove-Item -Recurse -Force build }
Say ("build dir exists after clean: " + (Test-Path build))
Say ""

Say "=== Configure: cmake --preset Debug ==="
& "$cmb\cmake.exe" --preset Debug *> "$tmp\cfg.txt"
foreach ($l in (Get-Content "$tmp\cfg.txt" -Encoding UTF8)) { Say $l }
Say ""

Say "=== Build: cmake --build --preset Debug ==="
& "$cmb\cmake.exe" --build --preset Debug *> "$tmp\bld.txt"
$bldRc = $LASTEXITCODE
foreach ($l in (Get-Content "$tmp\bld.txt" -Encoding UTF8)) { Say $l }
Say ""

Say "=== Artifacts in build\Debug ==="
if (Test-Path 'build\Debug') {
    Get-ChildItem 'build\Debug' -File | Where-Object { $_.Extension -in '.elf', '.hex', '.bin' } | Sort-Object Name | ForEach-Object { Say ("  {0,-16} {1,9} bytes  {2:HH:mm:ss}" -f $_.Name, $_.Length, $_.LastWriteTime) }
}
Say ""
if ($bldRc -eq 0) { Say "=== $code build OK (exit code 0) ===" } else { Say "=== $code build FAILED (exit code $bldRc) ===" }

[System.IO.File]::WriteAllLines($log, $script:out, (New-Object System.Text.UTF8Encoding($true)))
exit $bldRc
