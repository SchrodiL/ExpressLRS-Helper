# Host build + run for the pure-logic firmware modules.
# Usage from the repo root: powershell -File tools/tests/build_tests.ps1
#
# Sources that do not exist yet are skipped, so this script keeps working while
# later tasks are still adding modules and their tests.
$ErrorActionPreference = "Stop"

$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$out  = Join-Path $env:TEMP "elrs-host-tests"
New-Item -ItemType Directory -Force -Path $out | Out-Null

$candidates = @(
    "$root\main\ble_protocol.c",
    "$root\main\crsf_params.c",
    "$root\main\module_family.c",
    "$root\main\module_link.c",
    "$root\main\module_command.c",
    "$root\main\fc_msp.c",
    "$root\main\v2\v2_assets.c",
    "$root\main\v2\v2_image.c",
    "$root\main\v2\v2_font.c",
    "$root\main\v2\v2_theme.c",
    "$root\main\v2\v2_anim.c",
    "$root\tools\tests\test_assets.c",
    "$root\tools\tests\test_image.c",
    "$root\tools\tests\test_font.c",
    "$root\tools\tests\test_theme.c",
    "$root\tools\tests\test_anim.c",
    "$root\tools\tests\test_ble_protocol.c",
    "$root\tools\tests\test_fc_msp.c",
    "$root\tools\tests\test_module_family.c",
    "$root\tools\tests\test_module_link.c",
    "$root\tools\tests\test_module_command.c",
    "$root\tools\tests\test_crsf_params.c",
    "$root\tools\tests\test_crsf2_wire.c",
    "$root\tools\tests\test_ota_upload.c",
    "$root\tools\tests\host_stubs.c",
    "$root\tools\tests\test_main.c"
)

$srcs    = @($candidates | Where-Object { Test-Path -LiteralPath $_ })
$missing = @($candidates | Where-Object { -not (Test-Path -LiteralPath $_) })

if ($srcs.Count -eq 0) { throw "no test sources found under $root" }

$gcc = Get-Command gcc -ErrorAction SilentlyContinue
if (-not $gcc) { throw "gcc not found on PATH" }

Write-Host "compiling $($srcs.Count) source file(s):"
$srcs | ForEach-Object { Write-Host "  $_" }
if ($missing.Count -gt 0) {
    Write-Host "skipping $($missing.Count) source file(s) that do not exist yet:"
    $missing | ForEach-Object { Write-Host "  $_" }
}

$exe = Join-Path $out "tests.exe"

gcc -std=c17 -O1 -g -Wall -Wextra -Werror `
    -I "$root\tools\tests" -I "$root\main" -I "$root\main\v2" `
    -o $exe @srcs
if ($LASTEXITCODE -ne 0) { throw "compile failed (gcc exit $LASTEXITCODE)" }

& $exe
exit $LASTEXITCODE
