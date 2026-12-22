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

# The simulator runs the real firmware UI compiled to wasm. These tests drive
# it: boot, keys, animation, stack discipline, and the CRSF parameter fixture.
Write-Host "`n=== device simulator (real firmware in wasm) ==="
node --test (Join-Path $root "tools\sim\test\sim.test.mjs") `
            (Join-Path $root "tools\sim\test\editor-simulator.test.mjs") `
            (Join-Path $root "tools\sim\test\theme-palette.test.mjs") `
            (Join-Path $root "tools\sim\test\ui-style.test.mjs") `
            (Join-Path $root "tools\sim\test\elrs-submenus.test.mjs")
if ($LASTEXITCODE -ne 0) { throw "the wasm simulator misbehaves" }

Write-Host "`n=== RV32 CPU interpreter firmware tests ==="
node (Join-Path $root "tools\rv32sim\test.mjs")
if ($LASTEXITCODE -ne 0) { throw "the RV32 interpreter tests failed" }
node (Join-Path $root "tools\rv32sim\test-interactive.mjs")
if ($LASTEXITCODE -ne 0) { throw "the interactive RV32 simulator tests failed" }

# The editor ships as an installable app, so "works with no network" is a
# release requirement, not a nicety.
Write-Host "`n=== installable shell static checks ==="
node (Join-Path $root "tools\tests\check-shell.mjs") (Join-Path $root "tools\simulator")
if ($LASTEXITCODE -ne 0) { throw "the installable shell is broken (precache, remote URL or manifest)" }

# A static check is worth only what it rejects: prove every mutation is caught.
Write-Host "`n=== installable shell mutation tests ==="
node (Join-Path $root "tools\tests\check-shell.mutations.mjs")
if ($LASTEXITCODE -ne 0) { throw "check-shell.mjs does not catch a known-bad shell" }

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

    # GitHub Pages serves a project site from /<repo>/, so relative paths and the
    # service worker scope have to be exercised from a subdirectory as well. A
    # root-only test would pass while the real deployment is broken.
    Write-Host "`n=== offline installable shell (GitHub Pages subpath) ==="
    $stage = Join-Path $env:TEMP 'elrs-pages-sim'
    Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force (Join-Path $stage 'ExpressLRS-Helper') | Out-Null
    Copy-Item -Recurse (Join-Path $root "tools\simulator\*") (Join-Path $stage 'ExpressLRS-Helper')
    node (Join-Path $root "tools\tests\pwa-offline.mjs") $chrome $stage 8803 "/ExpressLRS-Helper/"
    if ($LASTEXITCODE -ne 0) { throw "the shell is broken when served from a GitHub Pages subpath" }

    # Serving a stale build forever is as bad as not working offline: prove a
    # deploy actually reaches an installed client.
    Write-Host "`n=== offline shell update ==="
    node (Join-Path $root "tools\tests\pwa-update.mjs") $chrome (Join-Path $root "tools\simulator") 8805
    if ($LASTEXITCODE -ne 0) { throw "an installed client would never receive a new build" }

    # A transient 5xx must not overwrite the good offline copy.
    Write-Host "`n=== offline shell cache poisoning ==="
    node (Join-Path $root "tools\tests\pwa-poison.mjs") $chrome (Join-Path $root "tools\simulator") 8841
    if ($LASTEXITCODE -ne 0) { throw "a server error can poison the offline copy" }

    # CacheStorage is per-origin; cleanup must not delete a sibling app's data.
    Write-Host "`n=== offline shell cache isolation ==="
    node (Join-Path $root "tools\tests\pwa-cache-isolation.mjs") $chrome (Join-Path $root "tools\simulator") 8851
    if ($LASTEXITCODE -ne 0) { throw "cache cleanup damages other apps on the same origin" }

    # Worker internals the page-level tests cannot see: a dropped cache write,
    # and a 404 rewritten as "offline".
    Write-Host "`n=== offline shell worker behaviour ==="
    node (Join-Path $root "tools\tests\pwa-worker-behaviour.mjs") $chrome (Join-Path $root "tools\simulator") 8901
    if ($LASTEXITCODE -ne 0) { throw "the service worker misbehaves internally" }

    # A deploy has to reach index.html, not just the modules.
    Write-Host "`n=== offline shell html freshness ==="
    node (Join-Path $root "tools\tests\html-freshness-control.mjs") $chrome (Join-Path $root "tools\simulator") 8881
    if ($LASTEXITCODE -ne 0) { throw "a deploy does not reach index.html" }

    # The preview must behave like a module on a desk: the five-way buttons
    # respond to clicks and the screen animates with no input.
    Write-Host "`n=== live module preview (five-way buttons and clock) ==="
    node (Join-Path $root "tools\tests\ui-live.mjs") $chrome (Join-Path $root "tools\simulator") 8871
    if ($LASTEXITCODE -ne 0) { throw "the live preview does not respond like the device" }

    # Firmware web flasher: staged manifest/parts, SHA verification, error
    # handling, deploy freshness, service worker precache and offline reload
    # with a stub serial.
    Write-Host "`n=== firmware web flasher (staged image, stubbed WebSerial) ==="
    node (Join-Path $root "tools\tests\flasher-live.mjs") $chrome (Join-Path $root "tools\simulator") 8895
    if ($LASTEXITCODE -ne 0) { throw "the firmware web flasher page misbehaves" }
} else {
    Write-Host "pwa: skipped (no Chrome or Edge)"
}

Write-Host "`nAll host checks passed."
