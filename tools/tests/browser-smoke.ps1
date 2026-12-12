$ErrorActionPreference = "Stop"

# End-to-end smoke test for the browser editor, no framework required.
#
# Serves tools/simulator over HTTP (ES modules cannot load from file://),
# opens it in headless Chrome with ?selftest=1, and asserts the page reported
# a clean run. The page synthesises a frame, imports it, assigns it to the
# device scene, re-renders and reads the canvas back.
$root = Resolve-Path "$PSScriptRoot\..\.."
$sim = Join-Path $root "tools\simulator"
$port = 8791

$chrome = @(
    "C:\Program Files\Google\Chrome\Application\chrome.exe",
    "C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
    "C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $chrome) { throw "no Chrome or Edge found" }

$server = Start-Process -FilePath "python" `
    -ArgumentList "-m", "http.server", "$port", "--bind", "127.0.0.1" `
    -WorkingDirectory $sim -WindowStyle Hidden -PassThru
Start-Sleep -Seconds 2

$work = Join-Path $env:TEMP "elrs-browser-smoke"
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $work | Out-Null

try {
    $args = @(
        '--headless=new', '--disable-gpu', '--no-sandbox',
        "--user-data-dir=$work\profile",
        '--enable-logging=stderr', '--v=0',
        '--virtual-time-budget=8000', '--dump-dom',
        "http://127.0.0.1:$port/index.html?selftest=1"
    )
    $proc = Start-Process -FilePath $chrome -ArgumentList $args `
        -RedirectStandardOutput "$work\dom.txt" -RedirectStandardError "$work\err.txt" `
        -NoNewWindow -Wait -PassThru

    $dom = Get-Content "$work\dom.txt" -Raw
    $match = [regex]::Match($dom, 'data-selftest="([^"]+)"')
    if (-not $match.Success) {
        $errors = Select-String -Path "$work\err.txt" -Pattern 'Uncaught|SyntaxError|TypeError' |
                  Select-Object -First 5 | ForEach-Object { $_.Line }
        throw "self test did not report. Chrome said:`n$($errors -join "`n")"
    }

    $result = $match.Groups[1].Value
    if (-not $result.StartsWith('ok:')) { throw "self test failed: $result" }

    if ($dom -notmatch 'data-scene="device"') { throw "scene list did not render" }
    if ($dom -notmatch 'id="budgetText"') { throw "budget bar did not render" }

    Write-Host "browser smoke test passed: $result"

    # Persistence: seed a project in this profile, then load plainly and check
    # that it was restored instead of being wiped by the first autosave.
    $seedArgs = @(
        "--headless=new", "--disable-gpu", "--no-sandbox",
        "--user-data-dir=$work\profile",
        "--enable-logging=stderr", "--v=0",
        "--virtual-time-budget=8000", "--dump-dom",
        "http://127.0.0.1:$port/index.html?seed=1"
    )
    $seedProc = Start-Process -FilePath $chrome -ArgumentList $seedArgs `
        -RedirectStandardOutput "$work\seed.txt" -RedirectStandardError "$work\seed-err.txt" `
        -NoNewWindow -Wait -PassThru
    $seedDom = Get-Content "$work\seed.txt" -Raw
    if ($seedDom -notmatch 'data-seed="ok"') { throw "seed run did not store a project" }

    $loadArgs = @(
        "--headless=new", "--disable-gpu", "--no-sandbox",
        "--user-data-dir=$work\profile",
        "--enable-logging=stderr", "--v=0",
        "--virtual-time-budget=8000", "--dump-dom",
        "http://127.0.0.1:$port/index.html"
    )
    $loadProc = Start-Process -FilePath $chrome -ArgumentList $loadArgs `
        -RedirectStandardOutput "$work\reload.txt" -RedirectStandardError "$work\reload-err.txt" `
        -NoNewWindow -Wait -PassThru
    $reloadDom = Get-Content "$work\reload.txt" -Raw
    # Counting assets is not enough: the list is built even when loadProject()
    # threw. Require the explicit restore marker AND that the seeded assignment
    # survived, and fail loudly if the page logged a restore error.
    $assets = [regex]::Match($reloadDom, 'data-assets="([0-9]+)"')
    if (-not $assets.Success) { throw "reload did not report an asset count" }
    if ([int]$assets.Groups[1].Value -lt 1) {
        throw "project was not restored after reload (assets=0)"
    }
    if ($reloadDom -notmatch 'data-restored="ok"') {
        $err = Get-Content "$work\reload-err.txt" -Raw
        throw "loadProject did not report success. Chrome said:`n$err"
    }
    $bg = [regex]::Match($reloadDom, 'data-device-bg="([0-9]+)"')
    if (-not $bg.Success -or $bg.Groups[1].Value -eq '255') {
        throw "the seeded background assignment was lost (device bg=$($bg.Groups[1].Value))"
    }
    Write-Host "persistence passed: $($assets.Groups[1].Value) asset(s), device bg $($bg.Groups[1].Value)"
} finally {
    Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
}
