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
} finally {
    Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
}
