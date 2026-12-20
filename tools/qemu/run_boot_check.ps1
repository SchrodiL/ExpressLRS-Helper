#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Reproducible, bounded ESP32-C3 QEMU boot check for the ELRS Helper firmware.

.DESCRIPTION
    Launches Espressif's qemu-system-riscv32 (esp32c3 machine) headless with the
    real merged flash image, waits a fixed bounded number of seconds, captures
    the serial log, stops QEMU, and reports:
      * serial-log milestones (ESP-ROM, app_init, Project name: elrshelper)
      * the CPU PC from the QEMU monitor plus addr2line and nearest nm symbols
      * an optional GDB backtrace of every thread when the GDB stub is available

    Exit codes:
      0  all three boot milestones were found in the serial log
      1  QEMU ran (or exited early) but boot milestones are missing
      2  setup/environment error (missing build, QEMU, toolchain, ...)

.NOTES
    Overridable via environment variables:
      ELRS_QEMU_BIN      full path to qemu-system-riscv32.exe
      ELRS_RISCV_BIN     directory containing riscv32-esp-elf-{addr2line,nm,gdb}.exe
      ELRS_IDF_PYTHON    ESP-IDF Python interpreter (used to (re)generate images)
#>
[CmdletBinding()]
param(
    [string]$QemuBin = $(if ($env:ELRS_QEMU_BIN) { $env:ELRS_QEMU_BIN } elseif ($env:QEMU_BIN) { $env:QEMU_BIN } else { '' }),
    [string]$BuildDir = '',
    [string]$LogDir = '',
    [int]$WaitSeconds = 6,
    [int]$GdbTimeoutSeconds = 15,
    [switch]$NoBacktrace
)

$ErrorActionPreference = 'Stop'
if (Get-Variable -Name PSNativeCommandUseErrorActionPreference -ErrorAction SilentlyContinue) {
    $PSNativeCommandUseErrorActionPreference = $false
}

$ScriptDir = $PSScriptRoot
$RepoRoot = Split-Path -Parent (Split-Path -Parent $ScriptDir)
if (-not $BuildDir) { $BuildDir = Join-Path $RepoRoot 'build' }
if (-not $LogDir) { $LogDir = Join-Path $ScriptDir 'logs' }

function Quote-Arg {
    param([string]$Value)
    if ($Value -eq '') { return '""' }
    if ($Value -match '^[A-Za-z0-9_@%+=:,./\\-]+$') { return $Value }
    return '"' + ($Value -replace '(\\*)"', '$1$1\"') + '"'
}

function Join-Args {
    param([string[]]$Arguments)
    return (($Arguments | ForEach-Object { Quote-Arg $_ }) -join ' ')
}

function Find-ExeUnder {
    param([string]$Root, [string]$Filter)
    if (-not (Test-Path -LiteralPath $Root)) { return $null }
    $hits = @(Get-ChildItem -LiteralPath $Root -Recurse -Filter $Filter -File -ErrorAction SilentlyContinue |
              Sort-Object FullName -Descending)
    if ($hits.Count -gt 0) { return $hits[0].FullName }
    return $null
}

function Resolve-QemuBin {
    param([string]$Override)
    if ($Override) {
        if (Test-Path -LiteralPath $Override -PathType Leaf) {
            return (Resolve-Path -LiteralPath $Override).Path
        }
        throw "QEMU binary not found at '$Override' (set via -QemuBin or ELRS_QEMU_BIN)."
    }
    $roots = @($env:ELRS_QEMU_ROOT, 'C:\esp\espressif\tools\qemu-riscv32') | Where-Object { $_ }
    foreach ($root in $roots) {
        if (Test-Path -LiteralPath $root -PathType Leaf) {
            if ([IO.Path]::GetFileName($root) -ieq 'qemu-system-riscv32.exe') { return (Resolve-Path -LiteralPath $root).Path }
            continue
        }
        $hit = Find-ExeUnder -Root $root -Filter 'qemu-system-riscv32.exe'
        if ($hit) { return $hit }
    }
    $onPath = Get-Command 'qemu-system-riscv32.exe' -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    throw "qemu-system-riscv32.exe not found. Set ELRS_QEMU_BIN or place Espressif QEMU under C:\esp\espressif\tools\qemu-riscv32."
}

function Resolve-ToolchainExe {
    param([string]$ExeName, [bool]$Required = $true)
    if ($env:ELRS_RISCV_BIN) {
        $candidate = Join-Path $env:ELRS_RISCV_BIN $ExeName
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { return (Resolve-Path -LiteralPath $candidate).Path }
    }
    if ($ExeName -like '*gdb*') {
        $hit = Find-ExeUnder -Root 'C:\esp\espressif\tools\riscv32-esp-elf-gdb' -Filter $ExeName
    } else {
        $hit = Find-ExeUnder -Root 'C:\esp\espressif\tools\riscv32-esp-elf' -Filter $ExeName
    }
    if ($hit) { return $hit }
    $onPath = Get-Command $ExeName -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    if ($Required) { throw "Required toolchain executable '$ExeName' was not found under C:\esp\espressif\tools or on PATH. Set ELRS_RISCV_BIN." }
    return $null
}

function Resolve-IdfPython {
    if ($env:ELRS_IDF_PYTHON -and (Test-Path -LiteralPath $env:ELRS_IDF_PYTHON -PathType Leaf)) {
        return (Resolve-Path -LiteralPath $env:ELRS_IDF_PYTHON).Path
    }
    $candidates = @(
        'C:\esp\espressif\python_env\idf5.4_py3.14_env\Scripts\python.exe'
    )
    $envRoot = 'C:\esp\espressif\python_env'
    if (Test-Path -LiteralPath $envRoot) {
        $candidates += @(Get-ChildItem -LiteralPath $envRoot -Directory -ErrorAction SilentlyContinue |
                         Sort-Object Name -Descending |
                         ForEach-Object { Join-Path $_.FullName 'Scripts\python.exe' })
    }
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c -PathType Leaf) { return $c }
    }
    $onPath = Get-Command 'python.exe' -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    return $null
}

function Invoke-Captured {
    param([string]$FilePath, [string[]]$Arguments, [string]$WorkingDirectory = '')
    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $FilePath
    $psi.Arguments = Join-Args $Arguments
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    if ($WorkingDirectory) { $psi.WorkingDirectory = $WorkingDirectory }
    $proc = [System.Diagnostics.Process]::new()
    $proc.StartInfo = $psi
    [void]$proc.Start()
    $outTask = $proc.StandardOutput.ReadToEndAsync()
    $errTask = $proc.StandardError.ReadToEndAsync()
    $proc.WaitForExit()
    $result = [pscustomobject]@{
        ExitCode = $proc.ExitCode
        StdOut   = $outTask.GetAwaiter().GetResult()
        StdErr   = $errTask.GetAwaiter().GetResult()
    }
    $proc.Dispose()
    return $result
}

function Invoke-CapturedWithTimeout {
    param([string]$FilePath, [string[]]$Arguments, [int]$TimeoutSeconds)
    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $FilePath
    $psi.Arguments = Join-Args $Arguments
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $proc = [System.Diagnostics.Process]::new()
    $proc.StartInfo = $psi
    [void]$proc.Start()
    $outTask = $proc.StandardOutput.ReadToEndAsync()
    $errTask = $proc.StandardError.ReadToEndAsync()
    $timedOut = $false
    if (-not $proc.WaitForExit($TimeoutSeconds * 1000)) {
        $timedOut = $true
        try { $proc.Kill($true) } catch { try { $proc.Kill() } catch { } }
        [void]$proc.WaitForExit(2000)
    }
    $stdout = ''
    $stderr = ''
    try { $stdout = $outTask.GetAwaiter().GetResult() } catch { }
    try { $stderr = $errTask.GetAwaiter().GetResult() } catch { }
    $exitCode = $null
    try { $exitCode = $proc.ExitCode } catch { }
    $proc.Dispose()
    return [pscustomobject]@{ ExitCode = $exitCode; StdOut = $stdout; StdErr = $stderr; TimedOut = $timedOut }
}

function Read-SharedText {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return '' }
    $fs = [IO.FileStream]::new($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $sr = [IO.StreamReader]::new($fs)
        try { return $sr.ReadToEnd() } finally { $sr.Dispose() }
    } finally { $fs.Dispose() }
}

function Get-FreePortPair {
    $listeners = @()
    $ports = @()
    try {
        for ($i = 0; $i -lt 2; $i++) {
            $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
            $l.Start()
            $listeners += $l
            $ports += ([System.Net.IPEndPoint]$l.LocalEndpoint).Port
        }
    } finally {
        foreach ($l in $listeners) { try { $l.Stop() } catch { } }
    }
    return $ports
}

function Send-Qmp {
    param($Stream, [string]$Json)
    $bytes = [Text.Encoding]::UTF8.GetBytes($Json + "`n")
    $Stream.Write($bytes, 0, $bytes.Length)
    $Stream.Flush()
}

function Read-QmpMessage {
    param($Reader, [string]$ExpectedId = '', [int]$TimeoutMs = 4000)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $TimeoutMs) {
        $line = $Reader.ReadLine()
        if ($null -eq $line) { throw 'QMP connection closed unexpectedly.' }
        $trim = $line.Trim()
        if ($trim -eq '') { continue }
        $msg = $trim | ConvertFrom-Json
        $hasId = $null -ne $msg.PSObject.Properties['id']
        if ($ExpectedId) {
            if ($hasId -and ($msg.id -eq $ExpectedId)) { return $msg }
        } else {
            if (-not $hasId) { return $msg }   # e.g. greeting or asynchronous event
        }
    }
    throw "Timed out waiting for QMP response id='$ExpectedId'."
}

$qemuProcess = $null
$startedQemu = $false
$cpuPc = $null
$registersText = ''
$gdbText = ''
$timedOutGdb = $false
$qmpWarning = ''
$qemuExitCode = $null
$exitedEarly = $false

try {
    if ($WaitSeconds -lt 1 -or $WaitSeconds -gt 120) { throw "-WaitSeconds must be between 1 and 120." }
    if (-not (Test-Path -LiteralPath $BuildDir -PathType Container)) {
        throw "Build directory not found: $BuildDir. Build the project first (idf.py build)."
    }
    $BuildDir = (Resolve-Path -LiteralPath $BuildDir).Path
    $elfPath = Join-Path $BuildDir 'elrshelper.elf'
    $appBin = Join-Path $BuildDir 'elrshelper.bin'
    $flashArgsPath = Join-Path $BuildDir 'flash_args'
    foreach ($required in @($elfPath, $appBin, $flashArgsPath)) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Required build artifact missing: $required. Run 'idf.py build' first."
        }
    }

    $qemuPath = Resolve-QemuBin $QemuBin
    $addr2line = Resolve-ToolchainExe 'riscv32-esp-elf-addr2line.exe'
    $nm = Resolve-ToolchainExe 'riscv32-esp-elf-nm.exe'
    $gdb = $null
    if (-not $NoBacktrace) { $gdb = Resolve-ToolchainExe 'riscv32-esp-elf-gdb.exe' $false }

    if (-not (Test-Path -LiteralPath $LogDir -PathType Container)) {
        [void](New-Item -ItemType Directory -Path $LogDir -Force)
    }
    $LogDir = (Resolve-Path -LiteralPath $LogDir).Path
    $serialLog = Join-Path $LogDir 'serial.log'
    $qemuOutLog = Join-Path $LogDir 'qemu-stdout.log'
    $qemuErrLog = Join-Path $LogDir 'qemu-stderr.log'
    $gdbLog = Join-Path $LogDir 'gdb-backtrace.txt'
    $regsLog = Join-Path $LogDir 'cpu-registers.txt'

    # ---------- Ensure qemu_flash.bin ----------
    $flashPath = Join-Path $BuildDir 'qemu_flash.bin'
    $flashInputs = @(
        $appBin,
        $flashArgsPath,
        (Join-Path $BuildDir 'bootloader\bootloader.bin'),
        (Join-Path $BuildDir 'partition_table\partition-table.bin'),
        (Join-Path $BuildDir 'ota_data_initial.bin')
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf }
    $needFlash = $true
    if (Test-Path -LiteralPath $flashPath -PathType Leaf) {
        $flashTime = (Get-Item -LiteralPath $flashPath).LastWriteTimeUtc
        $newestInput = ($flashInputs | ForEach-Object { (Get-Item -LiteralPath $_).LastWriteTimeUtc } | Sort-Object -Descending | Select-Object -First 1)
        $needFlash = ($flashTime -lt $newestInput)
    }
    $idfPython = Resolve-IdfPython
    if ($needFlash) {
        if (-not $idfPython) { throw "qemu_flash.bin is missing/stale and no ESP-IDF Python was found (set ELRS_IDF_PYTHON)." }
        $flashSize = '4MB'
        $firstArgsLine = (Get-Content -LiteralPath $flashArgsPath -TotalCount 1)
        if ($firstArgsLine -match '--flash_size\s+(\S+)') { $flashSize = $Matches[1] }
        $merge = Invoke-Captured -FilePath $idfPython -WorkingDirectory $BuildDir -Arguments @(
            '-m', 'esptool', '--chip', 'esp32c3', 'merge_bin',
            '--output', 'qemu_flash.bin', "--fill-flash-size=$flashSize", '@flash_args'
        )
        if ($merge.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $flashPath -PathType Leaf)) {
            throw ("Failed to generate qemu_flash.bin via esptool merge_bin (exit {0}).`n{1}`n{2}" -f $merge.ExitCode, $merge.StdOut, $merge.StdErr)
        }
        Write-Host "[setup] Generated $flashPath (--fill-flash-size=$flashSize)"
    } else {
        Write-Host "[setup] Using existing $flashPath"
    }

    # ---------- Ensure qemu_efuse.bin ----------
    $efusePath = Join-Path $BuildDir 'qemu_efuse.bin'
    $needEfuse = $true
    if (Test-Path -LiteralPath $efusePath -PathType Leaf) {
        $existingLen = (Get-Item -LiteralPath $efusePath).Length
        if ($existingLen -eq 1024) { $needEfuse = $false }
    }
    if ($needEfuse) {
        $efuseBytes = $null
        if ($idfPython) {
            $pyCode = "import sys; sys.path.insert(0, r'C:\esp\esp-idf\tools'); from idf_py_actions.qemu_ext import QEMU_TARGETS; sys.stdout.write(QEMU_TARGETS['esp32c3'].default_efuse.hex())"
            $gen = Invoke-Captured -FilePath $idfPython -Arguments @('-c', $pyCode)
            if ($gen.ExitCode -eq 0 -and $gen.StdOut.Trim() -match '^[0-9a-fA-F]{2048}$') {
                $efuseBytes = [System.Convert]::FromHexString($gen.StdOut.Trim())
            }
        }
        if (-not $efuseBytes) {
            # Fallback: same 1024-byte default as QEMU_TARGETS['esp32c3'].default_efuse
            # (chip revision 0.3: byte 38 = 0x0c, all other bytes zero).
            $efuseBytes = New-Object byte[] 1024
            $efuseBytes[38] = 0x0c
            Write-Host '[setup] qemu_ext.py import unavailable; wrote pinned default esp32c3 eFuse image (1024 bytes).'
        } else {
            Write-Host '[setup] Generated qemu_efuse.bin from QEMU_TARGETS[''esp32c3''].default_efuse (1024 bytes).'
        }
        [IO.File]::WriteAllBytes($efusePath, $efuseBytes)
    } else {
        Write-Host "[setup] Using existing $efusePath"
    }

    # ---------- Launch QEMU ----------
    foreach ($f in @($serialLog, $qemuOutLog, $qemuErrLog, $gdbLog, $regsLog)) {
        if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f -Force }
    }
    $ports = Get-FreePortPair
    $qmpPort = [int]$ports[0]
    $gdbPort = [int]$ports[1]

    $flashQ = $flashPath -replace '\\', '/'
    $efuseQ = $efusePath -replace '\\', '/'
    $serialQ = $serialLog -replace '\\', '/'
    $qemuArgs = @(
        '-M', 'esp32c3',
        '-drive', "file=$flashQ,if=mtd,format=raw",
        '-drive', "file=$efuseQ,if=none,format=raw,id=efuse",
        '-global', 'driver=nvram.esp32c3.efuse,property=drive,value=efuse',
        '-global', 'driver=timer.esp32c3.timg,property=wdt_disable,value=true',
        '-nic', 'user,model=open_eth',
        '-display', 'none',
        '-serial', "file:$serialQ",
        '-monitor', 'none',
        '-qmp', "tcp:127.0.0.1:$qmpPort,server,nowait"
    )
    $useGdb = ($gdb -and -not $NoBacktrace)
    if ($useGdb) { $qemuArgs += @('-gdb', "tcp:127.0.0.1:$gdbPort") }

    Write-Host "[qemu] $qemuPath"
    Write-Host "[qemu] args: $(Join-Args $qemuArgs)"

    $qemuProcess = Start-Process -FilePath $qemuPath -ArgumentList (Join-Args $qemuArgs) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $qemuOutLog -RedirectStandardError $qemuErrLog
    $startedQemu = $true

    # Wait a fixed, bounded time (or until QEMU exits on its own).
    $waitUntil = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    while ([DateTime]::UtcNow -lt $waitUntil) {
        if ($qemuProcess.HasExited) { $exitedEarly = $true; break }
        Start-Sleep -Milliseconds 100
    }
    if ($qemuProcess.HasExited) {
        $qemuExitCode = $qemuProcess.ExitCode
    }

    # ---------- Optional GDB backtrace ----------
    if ($useGdb -and -not $exitedEarly) {
        $gdbArgs = @(
            '-q', '-batch', '-nx', $elfPath,
            '-ex', 'set pagination off',
            '-ex', 'set confirm off',
            '-ex', 'set remotetimeout 5',
            '-ex', "target remote 127.0.0.1:$gdbPort",
            '-ex', 'info threads',
            '-ex', 'thread apply all bt',
            '-ex', 'detach'
        )
        $gdbRun = Invoke-CapturedWithTimeout -FilePath $gdb -Arguments $gdbArgs -TimeoutSeconds $GdbTimeoutSeconds
        $timedOutGdb = $gdbRun.TimedOut
        $gdbText = (($gdbRun.StdOut, $gdbRun.StdErr) | Where-Object { $_ }) -join "`n"
        [IO.File]::WriteAllText($gdbLog, $gdbText)
    } elseif (-not $NoBacktrace -and -not $gdb) {
        Write-Host '[gdb] riscv32-esp-elf-gdb.exe not found; skipping backtrace.'
    }

    # ---------- Query CPU PC via QMP/HMP before stopping ----------
    if (-not $exitedEarly) {
        $qmpClient = $null
        try {
            $qmpClient = [System.Net.Sockets.TcpClient]::new()
            $iar = $qmpClient.BeginConnect('127.0.0.1', $qmpPort, $null, $null)
            if (-not $iar.AsyncWaitHandle.WaitOne(3000)) { throw "QMP connect timeout (port $qmpPort)." }
            $qmpClient.EndConnect($iar)
            $stream = $qmpClient.GetStream()
            $stream.ReadTimeout = 4000
            $stream.WriteTimeout = 4000
            $reader = [System.IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $false, 8192, $true)
            $greeting = Read-QmpMessage -Reader $reader -ExpectedId ''
            Send-Qmp -Stream $stream -Json '{"execute":"qmp_capabilities","id":"caps"}'
            [void](Read-QmpMessage -Reader $reader -ExpectedId 'caps')

            # Freeze the vCPU so the PC snapshot is a stable instruction boundary.
            Send-Qmp -Stream $stream -Json '{"execute":"stop","id":"stop"}'
            [void](Read-QmpMessage -Reader $reader -ExpectedId 'stop')

            Send-Qmp -Stream $stream -Json '{"execute":"human-monitor-command","arguments":{"command-line":"info registers"},"id":"regs"}'
            $regsResp = Read-QmpMessage -Reader $reader -ExpectedId 'regs'
            if ($null -ne $regsResp.PSObject.Properties['error']) {
                throw "info registers failed: $($regsResp.error.desc)"
            }
            $registersText = [string]$regsResp.return
            [IO.File]::WriteAllText($regsLog, $registersText)
            if ($registersText -match '(?m)^\s*pc\s+([0-9a-fA-F]+)\b') {
                $cpuPc = $Matches[1].ToLower().PadLeft(8, '0')
            } else {
                throw 'Could not parse pc from monitor info registers output.'
            }

            # Ask QEMU to exit cleanly.
            try { Send-Qmp -Stream $stream -Json '{"execute":"quit"}' } catch { }
        } catch {
            $qmpWarning = $_.Exception.Message
        } finally {
            if ($qmpClient) { try { $qmpClient.Close() } catch { } }
        }
    }
} catch {
    Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
    if ($startedQemu -and $qemuProcess -and -not $qemuProcess.HasExited) {
        try { Stop-Process -Id $qemuProcess.Id -Force -ErrorAction SilentlyContinue } catch { }
    }
    exit 2
} finally {
    if ($startedQemu -and $qemuProcess) {
        if (-not $qemuProcess.HasExited) {
            # Give a clean QMP quit a moment, then force-stop so the script never hangs.
            if (-not $qemuProcess.WaitForExit(1500)) {
                try { Stop-Process -Id $qemuProcess.Id -Force -ErrorAction SilentlyContinue } catch { }
                try { [void]$qemuProcess.WaitForExit(2000) } catch { }
            }
        }
        if ($null -eq $qemuExitCode) {
            try { if ($qemuProcess.HasExited) { $qemuExitCode = $qemuProcess.ExitCode } } catch { }
        }
        try { $qemuProcess.Dispose() } catch { }
    }
}

# ---------- Report ----------
Write-Host ''
Write-Host '================ ELRS Helper ESP32-C3 QEMU boot check ================'
Write-Host "Build dir : $BuildDir"
Write-Host "ELF       : $elfPath"
Write-Host "Logs      : $LogDir"

$serialText = Read-SharedText $serialLog
$serialLines = @($serialText -split "`r?`n" | Where-Object { $_ -ne '' })

Write-Host ''
Write-Host '--- Serial log tail (last 12 lines) ---'
if ($serialLines.Count -eq 0) {
    Write-Host '(serial log is empty)'
} else {
    $tailStart = [Math]::Max(0, $serialLines.Count - 12)
    for ($i = $tailStart; $i -lt $serialLines.Count; $i++) { Write-Host ("  | {0}" -f $serialLines[$i]) }
}

Write-Host ''
Write-Host '--- Boot milestones ---'
$milestones = [ordered]@{
    'ESP-ROM:esp32c3'            = 'ESP-ROM:esp32c3'
    'app_init'                   = 'app_init'
    'Project name: elrshelper'   = 'Project name:\s+elrshelper'
}
$passed = 0
foreach ($label in $milestones.Keys) {
    $ok = [regex]::IsMatch($serialText, $milestones[$label])
    if ($ok) { $passed++ }
    Write-Host ("  [{0}] {1}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $label)
}

Write-Host ''
Write-Host '--- CPU state ---'
if ($exitedEarly) {
    Write-Host ("QEMU exited before the {0}s wait elapsed (exit code {1})." -f $WaitSeconds, $qemuExitCode)
} elseif ($qmpWarning) {
    Write-Host "WARNING: could not query CPU registers: $qmpWarning"
} elseif ($cpuPc) {
    Write-Host ("CPU halted at PC = 0x{0}" -f $cpuPc)
    $pcArg = "0x$cpuPc"
    $a2l = Invoke-Captured -FilePath $addr2line -Arguments @('-e', $elfPath, '-f', '-C', '-i', $pcArg)
    $a2lLines = @($a2l.StdOut -split "`r?`n" | Where-Object { $_ -ne '' })
    Write-Host 'addr2line (-f -C -i):'
    for ($i = 0; $i + 1 -lt $a2lLines.Count; $i += 2) {
        Write-Host ("  {0} at {1}" -f $a2lLines[$i], $a2lLines[$i + 1])
    }
    if ($a2l.ExitCode -ne 0) { Write-Host ("  addr2line exit {0}: {1}" -f $a2l.ExitCode, $a2l.StdErr.Trim()) }

    # Nearest symbols via sorted nm table
    $pcNum = [Convert]::ToUInt64($cpuPc, 16)
    $prevAddr = $null; $prevType = ''; $prevName = ''
    $nextAddr = $null; $nextName = ''
    $nmRun = Invoke-Captured -FilePath $nm -Arguments @('-n', '-C', $elfPath)
    if ($nmRun.ExitCode -eq 0) {
        foreach ($line in ($nmRun.StdOut -split "`r?`n")) {
            if ($line -match '^([0-9a-fA-F]{8,16})\s+([A-Za-z])\s+(.+)$') {
                $addr = [Convert]::ToUInt64($Matches[1], 16)
                if ($addr -le $pcNum) {
                    $prevAddr = $addr; $prevType = $Matches[2]; $prevName = $Matches[3].Trim()
                } else {
                    $nextAddr = $addr; $nextName = $Matches[3].Trim(); break
                }
            }
        }
        if ($prevAddr -ne $null) {
            $off = $pcNum - $prevAddr
            Write-Host ("nm nearest symbol: {0} [{1}] at 0x{2:x8} (+0x{3:x})" -f $prevName, $prevType, $prevAddr, $off)
        }
        if ($nextAddr -ne $null) {
            Write-Host ("nm next symbol   : {0} at 0x{1:x8}" -f $nextName, $nextAddr)
        }
    } else {
        Write-Host "nm failed (exit $($nmRun.ExitCode)): $($nmRun.StdErr.Trim())"
    }
    Write-Host "Full register dump: $regsLog"
} else {
    Write-Host '(no CPU state captured)'
}

if ($gdbText.Trim()) {
    Write-Host ''
    Write-Host '--- GDB backtrace (riscv32-esp-elf-gdb, target remote) ---'
    foreach ($line in ($gdbText -split "`r?`n" | Where-Object { $_.Trim() -ne '' })) {
        Write-Host ("  {0}" -f $line)
    }
    if ($timedOutGdb) { Write-Host "  [GDB timed out after ${GdbTimeoutSeconds}s and was killed]" }
}

$qemuErrText = ''
try { $qemuErrText = Read-SharedText $qemuErrLog } catch { }
if ($qemuErrText.Trim()) {
    Write-Host ''
    Write-Host '--- QEMU stderr ---'
    foreach ($line in ($qemuErrText -split "`r?`n" | Where-Object { $_.Trim() -ne '' })) {
        Write-Host ("  {0}" -f $line)
    }
}

Write-Host ''
Write-Host ("Serial log: {0}" -f $serialLog)
if ($passed -eq $milestones.Count) {
    Write-Host ("RESULT: BOOT EVIDENCE FOUND ({0}/{1} milestones)" -f $passed, $milestones.Count)
    exit 0
} else {
    Write-Host ("RESULT: BOOT EVIDENCE MISSING ({0}/{1} milestones)" -f $passed, $milestones.Count)
    exit 1
}
