$ErrorActionPreference = "Stop"

# Build the firmware renderer (the REAL main/v2/v2_display.c, host build) and
# dump the golden framebuffer for tools/tests/golden/script.txt.
#
# -Update rewrites expected/*.rgb565. Without it, the script renders to a temp
# file and compares, so CI catches drift.
$root = Resolve-Path "$PSScriptRoot\..\..\.."
$stubs = Join-Path $PSScriptRoot "stubs"
$script = Join-Path $PSScriptRoot "script.txt"
$expectedDir = Join-Path $PSScriptRoot "expected"

$work = Join-Path $env:TEMP "elrs-golden"
New-Item -ItemType Directory -Force -Path $work | Out-Null
$exe = Join-Path $work "firmware_render.exe"
$actual = Join-Path $work "actual.rgb565"

gcc -std=c17 -O1 -DV2_GOLDEN_TEST `
    -I $stubs -I "$root\main\v2" -I "$root\main" `
    -o $exe `
    "$PSScriptRoot\firmware_render.c" `
    "$root\main\v2\v2_display.c" `
    "$root\main\v2\v2_font.c" `
    (Join-Path $stubs "stub_impl.c")
if ($LASTEXITCODE -ne 0) { throw "golden renderer build failed" }

& $exe $script $actual
if ($LASTEXITCODE -ne 0) { throw "golden renderer failed" }

$expected = Join-Path $expectedDir "script.rgb565"

if ($PSBoundParameters.ContainsKey('Update') -or $args -contains '-Update') {
    New-Item -ItemType Directory -Force -Path $expectedDir | Out-Null
    Copy-Item $actual $expected -Force
    Write-Host "expected updated: $expected"
    exit 0
}

if (-not (Test-Path $expected)) {
    throw "expected/script.rgb565 is missing; run with -Update once and commit it"
}

$a = [System.IO.File]::ReadAllBytes($actual)
$e = [System.IO.File]::ReadAllBytes($expected)
if ($a.Length -ne $e.Length) {
    throw "size mismatch: actual $($a.Length) vs expected $($e.Length)"
}
for ($i = 0; $i -lt $a.Length; $i++) {
    if ($a[$i] -ne $e[$i]) {
        throw ("pixel data differs at byte {0} (pixel {1}, channel byte {2})" -f $i, [math]::Floor($i / 2), ($i % 2))
    }
}
Write-Host "golden renderer matches expected ($($a.Length) bytes)"
