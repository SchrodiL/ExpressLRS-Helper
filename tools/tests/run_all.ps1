$ErrorActionPreference = "Stop"

# Run every host-side check that does not need the board:
#   1. firmware logic modules (gcc)
#   2. browser editor units (node)
#   3. cross-language interop (node packs, gcc parses)
$root = Resolve-Path "$PSScriptRoot\..\.."

Write-Host "=== firmware logic tests ==="
powershell -File (Join-Path $root "tools\tests\build_tests.ps1")
if ($LASTEXITCODE -ne 0) { throw "firmware logic tests failed" }

Write-Host "`n=== editor unit tests ==="
Push-Location (Join-Path $root "tools\simulator")
try {
    node --test test/*.test.mjs
} finally {
    Pop-Location
}
if ($LASTEXITCODE -ne 0) { throw "editor tests failed" }

Write-Host "`n=== cross-language interop ==="
powershell -File (Join-Path $root "tools\tests\interop\run_interop.ps1")
if ($LASTEXITCODE -ne 0) { throw "interop failed" }

Write-Host "`n=== golden framebuffer ==="
powershell -File (Join-Path $root "tools\tests\golden\run_golden.ps1")
if ($LASTEXITCODE -ne 0) { throw "golden render failed" }

Write-Host "`nAll host checks passed."
