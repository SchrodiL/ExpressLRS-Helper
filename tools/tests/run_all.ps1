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

# The editor ships as an installable app, so "works with no network" is a
# release requirement, not a nicety.
Write-Host "`n=== installable shell static checks ==="
node (Join-Path $root "tools\tests\check-shell.mjs") (Join-Path $root "tools\simulator")
if ($LASTEXITCODE -ne 0) { throw "the installable shell is broken (precache, remote URL or manifest)" }

# Needs a Chromium browser; skipped without one.
Write-Host "`n=== offline installable shell ==="
$chrome = @(
    'C:\Program Files\Google\Chrome\Application\chrome.exe',
    'C:\Program Files (x86)\Google\Chrome\Application\chrome.exe',
    "$env:LOCALAPPDATA\Google\Chrome\Application\chrome.exe",
    'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',
    'C:\Program Files\Microsoft\Edge\Application\msedge.exe'
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if ($chrome) {
    node (Join-Path $root "tools\tests\pwa-offline.mjs") $chrome (Join-Path $root "tools\simulator") 8797
    if ($LASTEXITCODE -ne 0) { throw "the installable shell does not work offline" }
} else {
    Write-Host "pwa: skipped (no Chrome or Edge)"
}

Write-Host "`nAll host checks passed."
