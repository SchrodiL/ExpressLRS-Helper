$ErrorActionPreference = "Stop"

# Cross-language interop: Node packs a container with the browser-side code,
# then the real firmware parsers (compiled for the host) load it.
$root = Resolve-Path "$PSScriptRoot\..\..\.."
$out = Join-Path $env:TEMP "elrs-interop"
New-Item -ItemType Directory -Force -Path $out | Out-Null

$bin = Join-Path $out "container.bin"
node "$PSScriptRoot\gen_container.mjs" $bin
if ($LASTEXITCODE -ne 0) { throw "container generation failed" }

gcc -std=c17 -O1 -g -Wall -Wextra -Werror `
    -I "$root\tools\tests" -I "$root\main" -I "$root\main\v2" `
    -o (Join-Path $out "interop_check.exe") `
    "$PSScriptRoot\interop_check.c" `
    "$root\main\v2\v2_assets.c" `
    "$root\main\v2\v2_theme.c" `
    "$root\main\v2\v2_image.c" `
    "$root\main\v2\v2_font.c" `
    "$root\tools\tests\host_stubs.c"
if ($LASTEXITCODE -ne 0) { throw "interop build failed" }

& (Join-Path $out "interop_check.exe") $bin
exit $LASTEXITCODE
