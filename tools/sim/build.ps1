# Build the real firmware UI into tools/simulator/vendor/ui.wasm.
#
# Usage, from the repo root:
#   powershell -File tools/sim/build.ps1
#
# Why Zig: it ships a wasm32 target and musl headers, so the firmware sources
# compile unmodified with no Emscripten install. Verified reproducible: two
# clean builds in different directories produce byte-identical output.
#
# The artifact is committed. Re-run this after touching anything under main/v2
# or main/crsf_params.c, then commit the new ui.wasm with the source change.
$ErrorActionPreference = "Stop"

$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$out  = Join-Path $root "tools\simulator\vendor"
$obj  = Join-Path $env:TEMP "elrs-sim-obj"

# ---- locate zig -------------------------------------------------------------
$zig = $null
$cmd = Get-Command zig -ErrorAction SilentlyContinue
if ($cmd) { $zig = $cmd.Source }
if (-not $zig) {
    # The pip package is the documented install path on this machine.
    $cand = Join-Path $env:APPDATA "Python\Python312\site-packages\ziglang\zig.exe"
    if (Test-Path $cand) { $zig = $cand }
}
if (-not $zig) {
    $cand = Join-Path $env:LOCALAPPDATA "Python\Python312\site-packages\ziglang\zig.exe"
    if (Test-Path $cand) { $zig = $cand }
}
if (-not $zig) {
    throw "zig not found. Install it with: python -m pip install ziglang"
}
Write-Host "zig: $zig"

Remove-Item -Recurse -Force $obj -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $obj, $out | Out-Null

# ---- sources ----------------------------------------------------------------
# Every firmware translation unit the UI actually calls into. v2_ui.c is the
# real state machine: this build does not reimplement any of it.
$units = @(
    @{ src = "$root\main\v2\v2_ui.c";       obj = "v2_ui.o";       defs = @() },
    @{ src = "$root\main\v2\v2_display.c";  obj = "v2_display.o";  defs = @("-DV2_GOLDEN_TEST") },
    @{ src = "$root\main\v2\v2_font.c";     obj = "v2_font.o";     defs = @() },
    @{ src = "$root\main\v2\v2_theme.c";    obj = "v2_theme.o";    defs = @() },
    @{ src = "$root\main\v2\v2_image.c";    obj = "v2_image.o";    defs = @() },
    @{ src = "$root\main\v2\v2_anim.c";     obj = "v2_anim.o";     defs = @() },
    @{ src = "$root\main\v2\v2_assets.c";   obj = "v2_assets.o";   defs = @() },
    @{ src = "$root\main\v2\v2_key.c";      obj = "v2_key.o";      defs = @() },
    @{ src = "$root\main\v2\qrcodegen.c";   obj = "qrcodegen.o";   defs = @() },
    @{ src = "$root\main\crsf_params.c";    obj = "crsf_params.o"; defs = @() },
    @{ src = "$root\tools\sim\panel.c";     obj = "panel.o";       defs = @() },
    @{ src = "$root\tools\sim\partition.c"; obj = "partition.o";   defs = @() },
    @{ src = "$root\tools\sim\params_fixture.c"; obj = "params_fixture.o"; defs = @() },
    @{ src = "$root\tools\sim\host.c";      obj = "host.o";        defs = @() }
)

$inc = @("-I", "$root\tools\sim\stubs", "-I", "$root\main", "-I", "$root\main\v2")
$common = @("cc", "-target", "wasm32-wasi", "-Os", "-Wno-everything", "-DESP_PLATFORM")

Write-Host "compiling $($units.Count) translation units"
foreach ($u in $units) {
    if (-not (Test-Path $u.src)) { throw "missing source: $($u.src)" }
    $argv = $common + @("-c") + $u.defs + $inc + @("-o", (Join-Path $obj $u.obj), $u.src)
    $res = & $zig @argv 2>&1
    if ($LASTEXITCODE -ne 0) {
        $res | Select-Object -First 20 | ForEach-Object { Write-Host $_ }
        throw "compile failed: $($u.src)"
    }
}

$objs = @(Get-ChildItem "$obj\*.o" | ForEach-Object { $_.FullName })
$target = Join-Path $out "ui.wasm"
$argv = $common + @(
    "-Wl,--no-entry",
    "-Wl,--export-dynamic",
    "-Wl,--export=malloc",
    "-Wl,--export=free",
    "-o", $target
) + $objs

$res = & $zig @argv 2>&1
if ($LASTEXITCODE -ne 0) {
    $res | Select-Object -First 20 | ForEach-Object { Write-Host $_ }
    throw "link failed"
}

$size = (Get-Item $target).Length
$hash = (Get-FileHash $target -Algorithm SHA256).Hash.Substring(0, 16)
Write-Host ""
Write-Host "built $target"
Write-Host "  size: $size bytes"
Write-Host "  sha256: $hash"
