#requires -Version 5.1
<#
.SYNOPSIS
  Build the ELRS Helper V2 UI for ESP32-C3, bake a real ELRS v3 theme asset
  container into flash, boot on Espressif QEMU, capture framebuffer output,
  exercise the UART1 key path, and verify the frames and theme state.

.DESCRIPTION
  Only writes inside tools/qemu_fw/ (build/, sdkconfig, artifacts/).
  Frames are captured by dumping QEMU's esp_rgb VRAM (physical 0x20000000,
  64800 bytes = 240x135 RGB565) via HMP `pmemsave` (QEMU `pmemsave`). The
  prebuilt Espressif QEMU 9.0.0 Windows binary has no PIXMAN, so HMP/QMP
  `screendump` is not compiled in; see README.md.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1
  powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1 -SkipBuild
  powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1 -NoThemeAssets
  powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1 -AnimSpeed 200 -AnimCurve 3
#>
param(
    [switch]$SkipBuild,
    [switch]$NoThemeAssets,
    [ValidateRange(25, 250)][int]$AnimSpeed = 100,
    [ValidateRange(0, 4)][int]$AnimCurve = 0,
    [int]$AmbientGapMs = 500,
    [int]$BootTimeoutSeconds = 60
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Here = $PSScriptRoot
$Art = Join-Path $Here 'artifacts'
$BuildDir = Join-Path $Here 'build'
$ArtRel = 'artifacts'
$flashRel = "$ArtRel/qemu_flash.bin"
$efuseRel = "$ArtRel/efuse.bin"
New-Item -ItemType Directory -Force $Art | Out-Null

# ---------------------------------------------------------------- environment
if (-not $env:IDF_TOOLS_PATH) { $env:IDF_TOOLS_PATH = 'C:\esp\espressif' }
if (-not $env:IDF_PATH) { $env:IDF_PATH = 'C:\esp\esp-idf' }
if (-not $env:IDF_PYTHON_ENV_PATH) { $env:IDF_PYTHON_ENV_PATH = 'C:\esp\espressif\python_env\idf5.4_py3.14_env' }
$env:PYTHONIOENCODING = 'utf-8'
$env:PYTHONUTF8 = '1'

$Qemu = 'C:\esp\espressif\tools\qemu-riscv32\esp_develop_9.0.0_20240606\qemu\bin\qemu-system-riscv32.exe'
if (-not (Test-Path $Qemu)) {
    $found = Get-ChildItem (Join-Path $env:IDF_TOOLS_PATH 'tools\qemu-riscv32') -Recurse -Filter 'qemu-system-riscv32.exe' -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $found) { throw 'qemu-system-riscv32.exe not found under IDF_TOOLS_PATH\tools\qemu-riscv32' }
    $Qemu = $found.FullName
}

if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    Write-Host 'Activating ESP-IDF environment...'
    . (Join-Path $env:IDF_PATH 'export.ps1') | Out-Null
}
$Python = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
if (-not (Test-Path $Python)) { $Python = (Get-Command python).Source }
$NodeCmd = Get-Command node -ErrorAction SilentlyContinue
$Node = if ($NodeCmd) { $NodeCmd.Source } else { $null }

# Stop a stale QEMU from a previous run of this script.
$pidFile = Join-Path $Art 'qemu.pid'
if (Test-Path $pidFile) {
    $oldPid = (Get-Content $pidFile -ErrorAction SilentlyContinue | Select-Object -First 1)
    if ($oldPid -match '^\d+$') {
        Stop-Process -Id ([int]$oldPid) -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300
    }
    Remove-Item $pidFile -ErrorAction SilentlyContinue
}

# ---------------------------------------------------------------- 1. build
if (-not $SkipBuild) {
    Write-Host '[1/7] idf.py build (tools/qemu_fw, target esp32c3)...'
    & idf.py -C $Here build
    if ($LASTEXITCODE -ne 0) { throw 'idf.py build failed' }
} else {
    Write-Host '[1/7] build skipped (-SkipBuild)'
}
if (-not (Test-Path (Join-Path $BuildDir 'flash_args'))) {
    throw "Missing $BuildDir\flash_args; run without -SkipBuild first."
}

# ------------------------------------------------- 2. flash image + efuse
Write-Host '[2/7] generating 4 MB flash image and default efuse blob...'
Push-Location $BuildDir
try {
    & $Python -m esptool --chip esp32c3 merge_bin '--output=../artifacts/qemu_flash.bin' --fill-flash-size=4MB '@flash_args' |
        Select-Object -Last 2
    if ($LASTEXITCODE -ne 0) { throw 'esptool merge_bin failed' }
} finally {
    Pop-Location
}
$hex = (Get-Content (Join-Path $Here 'efuse.default.hex') -Raw).Trim()
$efuseBytes = New-Object byte[] ($hex.Length / 2)
for ($i = 0; $i -lt $efuseBytes.Length; $i++) {
    $efuseBytes[$i] = [Convert]::ToByte($hex.Substring($i * 2, 2), 16)
}
[IO.File]::WriteAllBytes((Join-Path $Art 'efuse.bin'), $efuseBytes)

# Clean previous captures/logs (keep the built flash + efuse).
Get-ChildItem $Art -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^(frame_.*\.(rgb565|ppm|png)|uart0\.log|qemu_.*\.log|frame_stats\.jsonl|run_summary\.txt|qemu_mtree\.txt|theme_build\.txt|assets\.bin)$' } |
    Remove-Item -Force -ErrorAction SilentlyContinue

# ------------------------------------------------- 3. bake + patch ELRA theme
if (-not $NoThemeAssets) {
    Write-Host "[3/7] baking ELRS v3 theme assets (speed=$AnimSpeed curve=$AnimCurve) into flash..."
    if (-not $Node) { throw 'node not found on PATH (required to bake theme assets; pass -NoThemeAssets to skip)' }
    Push-Location $Here
    try {
        $themeOut = & $Node (Join-Path $Here 'make_theme_assets.mjs') `
            --out "$ArtRel/assets.bin" --patch-flash $flashRel `
            --speed $AnimSpeed --curve $AnimCurve 2>&1
        if ($LASTEXITCODE -ne 0) {
            $themeOut | ForEach-Object { Write-Host "  $_" }
            throw 'make_theme_assets.mjs failed'
        }
        $themeOut | ForEach-Object { Write-Host "  $_" }
        $themeOut | Set-Content (Join-Path $Art 'theme_build.txt') -Encoding utf8
    } finally {
        Pop-Location
    }
} else {
    Write-Host '[3/7] theme assets skipped (-NoThemeAssets; built-in classic look)'
    'theme assets disabled (-NoThemeAssets)' | Set-Content (Join-Path $Art 'theme_build.txt') -Encoding utf8
}

# ------------------------------------------------------ 4. launch + helpers
function Invoke-Hmp {
    param([Parameter(Mandatory = $true)][string]$Command, [int]$WaitMs = 8000)
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $client.Connect('127.0.0.1', 4455)
        $stream = $client.GetStream()
        $stream.ReadTimeout = 500
        function Read-UntilPrompt {
            param([int]$BudgetMs)
            $buf = New-Object byte[] 32768
            $sb = New-Object System.Text.StringBuilder
            $deadline = (Get-Date).AddMilliseconds($BudgetMs)
            while ((Get-Date) -lt $deadline) {
                $got = $false
                try {
                    if ($stream.DataAvailable) {
                        $n = $stream.Read($buf, 0, $buf.Length)
                        if ($n -gt 0) {
                            [void]$sb.Append([Text.Encoding]::ASCII.GetString($buf, 0, $n))
                            $got = $true
                        }
                    }
                } catch { }
                $s = $sb.ToString()
                if ($s -match '\(qemu\)\s*$') { return $s }
                if (-not $got) { Start-Sleep -Milliseconds 25 }
            }
            return $sb.ToString()
        }
        [void](Read-UntilPrompt -BudgetMs 2500)   # banner + first prompt
        $bytes = [Text.Encoding]::ASCII.GetBytes("$Command`n")
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush()
        $resp = Read-UntilPrompt -BudgetMs $WaitMs
        $clean = $resp -replace '\x1b\[[0-9;]*[A-Za-z]', ''
        if ($clean -match 'unknown command|invalid parameter|Error:') {
            throw "HMP '$Command' failed: $clean"
        }
        return $resp
    } finally {
        $client.Close()
    }
}

function Save-Frame {
    param([Parameter(Mandatory = $true)][string]$Name)
    $rel = "$ArtRel/$Name.rgb565"
    $abs = Join-Path $Art "$Name.rgb565"
    Remove-Item $abs -ErrorAction SilentlyContinue
    # HMP pmemsave reads guest physical memory: 0x20000000 is esp_rgb VRAM.
    [void](Invoke-Hmp "pmemsave 0x20000000 64800 $rel")
    $deadline = (Get-Date).AddSeconds(5)
    while (-not (Test-Path $abs) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 100 }
    if (-not (Test-Path $abs)) { throw "pmemsave produced no file for $Name" }
    $len = (Get-Item $abs).Length
    if ($len -ne 64800) { throw "unexpected frame size $len (expected 64800 = 240x135x2)" }
    Write-Host "  captured $Name.rgb565 ($len bytes)"
}

function Send-KeyBytes {
    param([Parameter(Mandatory = $true)][string]$Text)
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $client.Connect('127.0.0.1', 5556)
        $stream = $client.GetStream()
        $bytes = [Text.Encoding]::ASCII.GetBytes($Text)
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 350
    } finally {
        $client.Close()
    }
}

Write-Host '[4/7] launching QEMU ESP32-C3...'
$QemuArgs = @(
    '-M', 'esp32c3',
    '-drive', "file=$flashRel,if=mtd,format=raw",
    '-drive', "file=$efuseRel,if=none,format=raw,id=efuse",
    '-global', 'driver=nvram.esp32c3.efuse,property=drive,value=efuse',
    '-global', 'driver=timer.esp32c3.timg,property=wdt_disable,value=true',
    '-global', 'driver=esp32c3.gpio,property=strap_mode,value=0x8',
    '-nic', 'user,model=open_eth',
    '-display', 'none',
    '-monitor', 'tcp:127.0.0.1:4455,server=on,wait=off',
    '-serial', "file:$ArtRel/uart0.log",
    '-serial', 'tcp:127.0.0.1:5556,server=on,wait=off'
)
$proc = Start-Process -FilePath $Qemu -ArgumentList $QemuArgs -WorkingDirectory $Here -PassThru `
    -RedirectStandardOutput (Join-Path $Art 'qemu_stdout.log') `
    -RedirectStandardError (Join-Path $Art 'qemu_stderr.log')
Set-Content -Path $pidFile -Value $proc.Id -Encoding ascii

$uart0Log = Join-Path $Art 'uart0.log'
$deadline = (Get-Date).AddSeconds($BootTimeoutSeconds)
$ready = $false
while ((Get-Date) -lt $deadline) {
    $proc.Refresh()
    if ($proc.HasExited) { break }
    if (Test-Path $uart0Log) {
        $txt = Get-Content $uart0Log -Raw -ErrorAction SilentlyContinue
        if ($txt -match 'V2Q_UI_READY') {
            $ready = $true
            if ($txt -match '(?m)^V2Q_TICK t=1 ') { break }
        }
    }
    Start-Sleep -Milliseconds 250
}
if (-not $ready) {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    Remove-Item $pidFile -ErrorAction SilentlyContinue
    Write-Host '--- uart0.log ---'
    if (Test-Path $uart0Log) { Get-Content $uart0Log | Select-Object -Last 40 }
    Write-Host '--- qemu_stderr.log ---'
    if (Test-Path (Join-Path $Art 'qemu_stderr.log')) { Get-Content (Join-Path $Art 'qemu_stderr.log') | Select-Object -Last 20 }
    throw "Firmware did not reach V2Q_UI_READY + first tick within $BootTimeoutSeconds s"
}

try {
    Start-Sleep -Milliseconds 800

    Write-Host '[5/7] capturing frames (esp_rgb VRAM via HMP pmemsave)...'
    Save-Frame 'frame_0'                     # monitor home right after boot
    Start-Sleep -Milliseconds $AmbientGapMs
    Save-Frame 'frame_1'                     # NO input since frame_0: ambient animation
    Start-Sleep -Milliseconds 2500
    Save-Frame 'frame_2'                     # ~3 s after frame_0, still no input

    Send-KeyBytes 'r'                        # UART1 byte -> key ladder RIGHT tap
    Start-Sleep -Milliseconds 1700
    Save-Frame 'frame_3'                     # telemetry page after real key event

    Send-KeyBytes 'C'                        # UART1 long CENTER hold -> confirm page
    Start-Sleep -Milliseconds 1500
    Save-Frame 'frame_4'
    Send-KeyBytes 'l'                        # cancel confirm back to the page
    Start-Sleep -Milliseconds 1000

    # Save QEMU memory tree excerpt as evidence that esp_rgb is mapped.
    $mtree = (Invoke-Hmp 'info mtree' -WaitMs 6000) -replace '\x1b\[[0-9;]*[A-Za-z]', ''
    $mtree | Set-Content (Join-Path $Art 'qemu_mtree.txt') -Encoding utf8
} finally {
    Write-Host '[6/7] stopping QEMU...'
    try {
        $client = New-Object System.Net.Sockets.TcpClient
        $client.Connect('127.0.0.1', 4455)
        $stream = $client.GetStream()
        $bytes = [Text.Encoding]::ASCII.GetBytes("quit`n")
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 150
        $client.Close()
    } catch { }
    try {
        if (-not $proc.WaitForExit(5000)) {
            Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
        }
    } catch { }
    Remove-Item $pidFile -ErrorAction SilentlyContinue
}

# --------------------------------------------------- 7. stats + checks + PNG
Write-Host '[7/7] converting frames to PNG and computing stats...'
$frameNames = @('frame_0', 'frame_1', 'frame_2', 'frame_3', 'frame_4') |
    Where-Object { Test-Path (Join-Path $Art "$_.rgb565") }
$framePaths = $frameNames | ForEach-Object { Join-Path $Art "$_.rgb565" }

$statsOut = & $Python (Join-Path $Here 'frame_tools.py') @framePaths --png-dir $Art --scale 3 --require-nonblank 2>&1
if ($LASTEXITCODE -ne 0) {
    $statsOut | ForEach-Object { Write-Host $_ }
    throw 'frame_tools.py validation failed'
}
$statsOut | Set-Content (Join-Path $Art 'frame_stats.jsonl') -Encoding utf8
$stats = @($statsOut | Where-Object { $_ -match '^\{' } | ForEach-Object { $_ | ConvertFrom-Json })

if ($stats.Count -lt 5) { throw "expected 5 captured frames, got $($stats.Count)" }
$f0 = $stats[0]; $f1 = $stats[1]; $f2 = $stats[2]; $f3 = $stats[3]; $f4 = $stats[4]

$uartText = Get-Content $uart0Log -Raw
$readyLine = ($uartText -split "`r?`n" | Where-Object { $_ -match '^V2Q_UI_READY ' } | Select-Object -Last 1)
if (-not $readyLine) { throw 'V2Q_UI_READY line missing from UART0 log' }
$themeInfo = @{}
foreach ($m in [regex]::Matches($readyLine, '([a-z_]+)=([^\s]+)')) {
    $themeInfo[$m.Groups[1].Value] = $m.Groups[2].Value
}

if (-not $NoThemeAssets) {
    if ($themeInfo['assets'] -ne '1') { throw "assets container not accepted: $readyLine" }
    if ($themeInfo['theme_ready'] -ne '1') { throw "theme_ready is not 1: $readyLine" }
    if ($themeInfo['font_index'] -ne '255') { throw "font_index is not 255 (built-in): $readyLine" }
    if ($themeInfo['ui_style'] -ne '1') { throw "ui_style is not 1 (ELRS): $readyLine" }
    if ($themeInfo['anim_speed'] -ne "$AnimSpeed") { throw "anim_speed is not ${AnimSpeed}: $readyLine" }
    if ($themeInfo['anim_curve'] -ne "$AnimCurve") { throw "anim_curve is not ${AnimCurve}: $readyLine" }
    if (-not $f0.top_color_light) {
        throw "frame_0 top color $($f0.top_color) is not light; ELRS layout/palette not applied"
    }
} else {
    if ($themeInfo['theme_ready'] -ne '0') { throw "theme_ready should be 0 with -NoThemeAssets: $readyLine" }
    if ($themeInfo['ui_style'] -ne '0') { throw "ui_style should be 0 (classic) with -NoThemeAssets: $readyLine" }
    if ($f0.top_color_light) { throw "frame_0 top color $($f0.top_color) is unexpectedly light" }
}

# No key was sent between frame_0/frame_1/frame_2: ambient animation evidence.
if ($f0.sha256 -eq $f1.sha256) { throw 'frame_0 and frame_1 are identical despite ambient ELRS animation' }
if ([int]$f1.diff_pixels_vs_first -lt 50) {
    throw "no-input frame_0 vs frame_1 (${AmbientGapMs} ms) differ by only $($f1.diff_pixels_vs_first) pixels"
}
if ([int]$f2.diff_pixels_vs_first -lt 50) {
    throw "no-input frame_0 vs frame_2 (~3 s) differ by only $($f2.diff_pixels_vs_first) pixels"
}
if ([int]$f3.diff_pixels_vs_first -lt 1000) {
    throw "frame_3 (after RIGHT key) differs from frame_0 by only $($f3.diff_pixels_vs_first) pixels"
}
if ([int]$f4.diff_pixels_vs_first -lt 1000) {
    throw "frame_4 (after long CENTER) differs from frame_0 by only $($f4.diff_pixels_vs_first) pixels"
}
if ($uartText -notmatch '(?m)^V2Q_TICK .*scene=16 ') {
    throw 'UART1 key injection did not move the UI to scene 16 (SC_TLM_LINK)'
}
if ($uartText -notmatch '(?m)^V2Q_TICK .*scene=15 ') {
    throw 'UART1 long CENTER did not open scene 15 (SC_MODE_CONFIRM)'
}
$animLines = @(Select-String -Path $uart0Log -Pattern '^V2Q_ANIM ' | ForEach-Object { $_.Line })
$slideEndLine = ($animLines | Where-Object { $_ -match 'slide=0 .*dur_ms=\d+' } | Select-Object -Last 1)
if (-not $slideEndLine) { throw 'no V2Q_ANIM slide end line in UART0 log' }

Write-Host ''
Write-Host '===== QEMU ELRS Helper UI result ====='
Write-Host ("QEMU: " + (& $Qemu --version | Select-Object -First 1))
Write-Host ("Theme: " + $readyLine)
foreach ($s in $stats) {
    $base = Split-Path $s.file -Leaf
    $diff = if ($null -ne $s.diff_pixels_vs_first) { $s.diff_pixels_vs_first } else { 0 }
    Write-Host ("{0,-18} sha256={1} nonblack={2,5} colors={3,3} top={4} diff_vs_frame0={5,5} png={6}" -f `
        $base, $s.sha256.Substring(0, 16), $s.nonblack_pixels, $s.unique_rgb, $s.top_color, $diff, (Split-Path $s.png -Leaf))
}
Write-Host ("No-input ambient change: frame_0->frame_1 (${AmbientGapMs} ms) = $($f1.diff_pixels_vs_first) px; " +
    "frame_0->frame_2 (~3 s) = $($f2.diff_pixels_vs_first) px")
$tickLines = Select-String -Path $uart0Log -Pattern '^V2Q_TICK ' | ForEach-Object { $_.Line }
Write-Host ''
Write-Host 'Last heartbeat lines from UART0:'
$tickLines | Select-Object -Last 4 | ForEach-Object { Write-Host "  $_" }
Write-Host 'Slide-active timing (v2_ui_slide_active):'
$animLines | ForEach-Object { Write-Host "  $_" }
Write-Host ''
Write-Host "Artifacts: $(Join-Path $Art 'frame_0.png') ..."
if ($NoThemeAssets) {
    Write-Host 'PASS: classic fallback verified (theme assets disabled).'
} else {
    Write-Host 'PASS: ELRS theme loaded, ambient animation moves frames without input, keys navigate.'
}

# Save a short evidence digest.
$summary = @()
$summary += 'ELRS Helper V2 UI on Espressif QEMU ESP32-C3 (real CPU + FreeRTOS)'
$summary += ('QEMU: ' + (& $Qemu --version | Select-Object -First 1))
$summary += ('boot: ' + $readyLine)
if (Test-Path (Join-Path $Art 'theme_build.txt')) {
    $summary += 'theme assets:'
    Get-Content (Join-Path $Art 'theme_build.txt') | ForEach-Object { $summary += "  $_" }
}
$summary += ('key:  ' + (($uartText -split "`r?`n" | Where-Object { $_ -match "key byte 'r'" } | Select-Object -First 1)))
$summary += ('key:  ' + (($uartText -split "`r?`n" | Where-Object { $_ -match "key byte 'C'" } | Select-Object -First 1)))
$summary += ''
$summary += 'Frames (esp_rgb VRAM 0x20000000, 240x135 RGB565):'
foreach ($s in $stats) {
    $diff = if ($null -ne $s.diff_pixels_vs_first) { $s.diff_pixels_vs_first } else { 0 }
    $summary += ("  {0} sha256={1} nonblack={2} colors={3} top={4} diff_vs_frame0={5}" -f `
        (Split-Path $s.file -Leaf), $s.sha256, $s.nonblack_pixels, $s.unique_rgb, $s.top_color, $diff)
}
$summary += ''
$summary += ("No-input ambient animation: frame_0->frame_1 (${AmbientGapMs} ms) diff=$($f1.diff_pixels_vs_first) px; " +
    "frame_0->frame_2 (~3 s) diff=$($f2.diff_pixels_vs_first) px")
$summary += ("Key navigation: frame_0->frame_3 (RIGHT, SC_TLM_LINK) diff=$($f3.diff_pixels_vs_first) px; " +
    "frame_0->frame_4 (long CENTER, SC_MODE_CONFIRM) diff=$($f4.diff_pixels_vs_first) px")
$summary += ''
$summary += 'Last heartbeat lines:'
foreach ($line in ($tickLines | Select-Object -Last 6)) { $summary += "  $line" }
$summary += ''
$summary += 'Slide-active timing (v2_ui_slide_active):'
foreach ($line in $animLines) { $summary += "  $line" }
$summary += ''
$summary += 'esp_rgb memory map excerpt (qemu_mtree.txt):'
$summary += ((Get-Content (Join-Path $Art 'qemu_mtree.txt') -ErrorAction SilentlyContinue) |
    Where-Object { $_ -match '20000000|21000000|display\.esp\.rgb' } | Select-Object -First 8 | ForEach-Object { "  $($_.Trim())" })
$summary | Set-Content (Join-Path $Art 'run_summary.txt') -Encoding utf8
