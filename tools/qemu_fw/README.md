# ELRS Helper V2 UI on QEMU ESP32-C3 (real CPU + FreeRTOS + baked ELRS theme)

This directory contains an **ESP-IDF 5.4.2 application for the ESP32-C3** that runs
the real ELRS Helper V2 UI firmware sources from `main/v2/` unchanged on
Espressif's QEMU ESP32-C3 machine (`qemu-system-riscv32`, `-M esp32c3`), with real
FreeRTOS, real flash/NVS boot, real `v2_assets`/`v2_theme` parsing, real `v2_key`
debounce/long-press logic, and the real UI state machine.

`run.ps1` bakes a real **ELRA assets container** with a version-3 **ELRS theme**
(`uiStyle=1`, six quick pages, ELRS palette, `animSpeed=100`, `animCurve=0`) into
the `assets` partition of the QEMU flash image. On boot the firmware's own
`v2_assets_init()` and `v2_theme_init()` accept it, log `theme_ready=1`, and render
the ELRS layout (light page, dark-blue header, animated header sweep) with real
navigation, transitions, and v3 motion-profile code. Panel output is routed to
QEMU's `esp_rgb` virtual display (`VRAM 0x20000000`, `MMIO 0x21000000`) and
captured as PNGs.

Nothing outside `tools/qemu_fw/` is modified; firmware and simulator modules are
referenced read-only.

## Quick start

From the repo root, in PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1
# faster re-run once tools/qemu_fw/build exists:
powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1 -SkipBuild
# optional variants:
powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1 -SkipBuild -NoThemeAssets
powershell -ExecutionPolicy Bypass -File tools/qemu_fw/run.ps1 -SkipBuild -AnimSpeed 200 -AnimCurve 3
```

Parameters: `-SkipBuild`, `-NoThemeAssets` (skip baking → built-in classic
fallback), `-AnimSpeed 25..250` (default 100), `-AnimCurve 0..4` (default 0),
`-AmbientGapMs` (default 500), `-BootTimeoutSeconds` (default 60).

`run.ps1` performs the full loop:

1. Activates ESP-IDF (`C:\esp\esp-idf`, tools in `C:\esp\espressif`) if needed and
   runs `idf.py -C tools/qemu_fw build`.
2. Merges the 4 MB flash image with `esptool merge_bin` from `build/flash_args`
   and writes the default ESP32-C3 efuse blob from `efuse.default.hex`.
3. Runs `make_theme_assets.mjs`: packs the ELRA container via the browser packer
   modules and patches it into `artifacts/qemu_flash.bin` at the `assets`
   partition offset read from `partitions.csv` (`0x200000`, size `0x10000`).
4. Launches QEMU with the flash + efuse drives, HMP monitor on
   `127.0.0.1:4455`, UART0 log to `artifacts/uart0.log`, UART1 key input on
   `127.0.0.1:5556`.
5. Waits for `V2Q_UI_READY` and the first heartbeat, then captures:
   `frame_0` (monitor home), `frame_1` **500 ms later with no input**
   (ambient ELRS animation), `frame_2` ~3 s after `frame_0` still with no input,
   `frame_3` after `r` on UART1 (RIGHT tap → Link stats page), `frame_4` after
   long `C` on UART1 (CENTER 1100 ms hold → Confirm page), then `l` and a clean
   HMP `quit`.
6. Validates the boot/theme/motion log fields, hashes/pixel stats, no-input
   ambient animation diff, key-driven scene changes, and slide-active timing.
7. Writes PNGs (`artifacts/frame_*.png`), `artifacts/frame_stats.jsonl`,
   `artifacts/theme_build.txt`, `artifacts/run_summary.txt`, and
   `artifacts/qemu_mtree.txt`.

## Theme asset baking

`make_theme_assets.mjs` imports the real browser modules:

* `tools/simulator/js/format.js` → `packContainer`, `parseContainer`, `ASSET_TYPE`
* `tools/simulator/js/theme-format.js` → `packTheme`, `parseTheme`, `UI_STYLE`
* `tools/simulator/js/theme.js` → `ELRS_COLORS` (RGB565: bg `0xf79e`, panel
  `0x1a0d`, accent `0x0357`, alert `0xd302`, text `0x18e4`, textDim `0x8432`)

Theme payload (`packTheme`, v3, 93 bytes, one `THEME` entry named `theme`):

| Field | Value |
|---|---|
| `version` | 3 |
| `uiStyle` | 1 (ELRS) |
| `pageCount` / `quickRows` | 6 / 3 |
| `fontIndex` | `0xFF` (built-in 5x7) |
| `pageOrder` | `[0, 1, 2, 3, 4, 5]` (padded to 16) |
| `quickRowOrder` | `[0, 1, 2]` (rest `0xFF`) |
| `sceneBg` / `sceneDim` | all `0xFF` / all `0` |
| `colors` | `ELRS_COLORS` from `theme.js` |
| `animSpeed` / `animCurve` | 100 / 0 (overridable with `--speed` / `--curve`) |

Container: **164 bytes** (28-byte ELRA header + 40-byte entry + 93-byte payload,
4-byte aligned, IEEE CRC32 recomputed), verified by `parseContainer()` and
`parseTheme()` before writing. The script reads the `assets` line from
`partitions.csv` (`offset=0x200000`, `size=0x10000`), fills that partition with
flash-erased `0xFF`, writes the container at `0x200000`, and reads the flash back
to verify the bytes and the erased tail.

Manual commands (from `tools/qemu_fw/`):

```powershell
node make_theme_assets.mjs --out artifacts/assets.bin `
    --patch-flash artifacts/qemu_flash.bin --speed 100 --curve 0
node make_theme_assets.mjs --out artifacts/assets.bin --speed 200 --curve 3 --json
```

Output of the default bake:

```
theme assets: container=164 bytes payload=93 bytes partition=assets offset=0x200000 size=0x10000
theme: v3 uiStyle=1 pageCount=6 quickRows=3 fontIndex=0xff animSpeed=100 animCurve=0
colors: bg=0xf79e panel=0x1a0d accent=0x357 alert=0xd302 text=0x18e4 textDim=0x8432
wrote .../artifacts/assets.bin; patched .../artifacts/qemu_flash.bin at 0x200000
```

## Evidence from the latest default run (ELRS theme, speed 100, curve 0)

All artifacts are in `tools/qemu_fw/artifacts/`. Boot log excerpt
(`artifacts/uart0.log`):

```
I (148) v2q: assets container loaded: 164 bytes
I (150) qemu_hal: esp_rgb version=0x00000002 window=240x135 bpp=16 vram=0x20000000
I (150) lcd: ST7789 240x135 ready: SCLK=6 MOSI=5 CS=10 DC=4 RST=1 BL=3
I (151) ui: boot mode: BRIDGE MONITOR
V2Q_UI_READY params=28 assets=1 theme_ready=1 font_index=255 ui_style=1 anim_speed=100 anim_curve=0 bg=0xf79e panel=0x1a0d accent=0x0357 alert=0xd302 text=0x18e4 text_dim=0x8432 rgb_version=0x00000002
I (152) v2q: UI started: params=28 assets=1 theme_ready=1 style=1 speed=100 curve=0
V2Q_TICK t=1 scene=0 quick=0 row=0 slide=0 monitor=1 style=1 speed=100 curve=0 pushes=28 rgb=28 fbhash=1c9ca19f
```

No `assets partition missing` / `theme config missing` warnings appear; the real
`v2_assets_init()` reports `assets container loaded: 164 bytes` and
`v2_theme_init()` reports `theme_ready=1` with `font_index=255`.

Frames (240x135 RGB565 captured from `esp_rgb` VRAM `0x20000000`; live frames
make exact hashes run-specific):

| Frame | SHA-256 (prefix) | Non-black px | Colours | Top colour | Diff vs frame_0 | Screen |
|---|---|---|---|---|---|---|
| `frame_0.rgb565` | `41d6b6727344d37a…` | 32400 | 8 | `#f7f3f7` | 0 | ELRS monitor home: `ELRS 2.4GH`, `RSSI -63`, `LQ 99`, `Power 500mW`, `Battery 12.3V`, tiles `MODEL 12 LINK` |
| `frame_1.rgb565` (+500 ms, **no input**) | `9b7d0a9507d03d7d…` | 32400 | 8 | `#f7f3f7` | **269** | Header sweep bar moved, live pip brightened, `RSSI -61`, `Battery 12.4V` |
| `frame_2.rgb565` (+~3 s, **no input**) | `856cba7298422b27…` | 32400 | 8 | `#f7f3f7` | 141 | Still monitor home; sweep/live values changed again |
| `frame_3.rgb565` (after `r`) | `49403ac432c1c27e…` | 32400 | 10 | `#f7f3f7` | **7394** | ELRS `Link stats 1/6`: `UPLINK 98`, `DOWNLINK 99`, `A1/A2`, `RSSI`, `Mode 7 / 500mW` |
| `frame_4.rgb565` (after long `C`) | `0f5ea783767f3335…` | 32400 | 9 | `#f7f3f7` | **10522** | ELRS `Confirm / SETUP`: `ENTERING SETUP`, `CONFIRM`, `EXIT` |

PNGs: `artifacts/frame_0.png` … `frame_4.png`. The ELRS palette/background is
unmistakable compared with the classic fallback (top colour `#f7f3f7` light and
all 32400 pixels non-black, versus classic top colour `#000000` and 15208
non-black pixels).

No-input ambient animation (`frame_0` → `frame_1`, 500 ms apart, no key bytes
sent): **269 pixels changed** (≥ 50 px threshold; `sha256` differs). The ELRS
header sweep highlight (`elrs_header_sweep()`, 2400 ms triangle across 200 px),
the breathing connected pip, and the time-varying CRSF/telemetry fixtures all
run from the real UI task. `frame_0` → `frame_2` (~3 s, still no input) differs
by 141 px. `frame_3` → `frame_4` reset and cancel via `l` also came from UART1
key bytes:

```
I (5280) qemu_hal: key byte 'r' -> adc=3325 hold=140ms
I (7373) qemu_hal: key byte 'C' -> adc=1615 hold=1100ms
I (9258) qemu_hal: key byte 'l' -> adc=2540 hold=140ms
```

Heartbeat excerpt (`0 = SC_DEVICE`, `16 = SC_TLM_LINK`, `15 = SC_MODE_CONFIRM`):

```
V2Q_TICK t=5 scene=0  quick=0 row=0 slide=0 monitor=1 style=1 speed=100 curve=0 pushes=140  rgb=140  fbhash=065e6e17 changed=1
V2Q_TICK t=6 scene=16 quick=0 row=0 slide=0 monitor=1 style=1 speed=100 curve=0 pushes=3391 rgb=3391 fbhash=720020bb changed=1
V2Q_TICK t=7 scene=16 quick=0 row=0 slide=0 monitor=1 style=1 speed=100 curve=0 pushes=3418 rgb=3418 fbhash=2f64f4fb changed=1
V2Q_TICK t=8 scene=16 quick=0 row=0 slide=0 monitor=1 style=1 speed=100 curve=0 pushes=3446 rgb=3446 fbhash=939aef9e changed=1
V2Q_TICK t=9 scene=15 quick=0 row=0 slide=0 monitor=1 style=1 speed=100 curve=0 pushes=3555 rgb=3555 fbhash=c1a1e3dd changed=1
V2Q_TICK t=10 scene=16 quick=0 row=0 slide=0 monitor=1 style=1 speed=100 curve=0 pushes=3664 rgb=3664 fbhash=5074272b changed=1
```

Slide-active timing measured from the firmware's own `v2_ui_slide_active()`
(polled by `anim_monitor_task` in `qemu_main.c`):

```
V2Q_ANIM slide=1 t=5180 speed=100 curve=0
V2Q_ANIM slide=0 t=5378 dur_ms=198 speed=100 curve=0
```

`qemu_stderr.log` contains only `Adding SPI flash device` — no `esp_rgb`
warnings. `qemu_mtree.txt` confirms the display mappings:

```
0000000020000000-00000000201d4bff (prio 0, ram): esp32c3-rgb-vram
0000000021000000-000000002100001b (prio 0, i/o): display.esp.rgb
```

## Motion profile and fallback checks

**Motion variant (`-AnimSpeed 200 -AnimCurve 3`)** — evidence kept in
`artifacts/motion_speed200_curve3_summary.txt` and
`artifacts/motion_speed200_curve3_uart0.log`:

```
V2Q_UI_READY params=28 assets=1 theme_ready=1 font_index=255 ui_style=1 anim_speed=200 anim_curve=3 bg=0xf79e ...
No-input ambient animation: frame_0->frame_1 (500 ms) diff=285 px; frame_0->frame_2 (~3 s) diff=219 px
V2Q_ANIM slide=1 t=5183 speed=200 curve=3
V2Q_ANIM slide=0 t=5283 dur_ms=100 speed=200 curve=3
```

At speed 200 the same RIGHT-key page dissolve takes **100 ms** instead of
**198 ms** (`motion_dur(V2_UI_SLIDE_MS=200)` → 100 ms), and the heartbeat push
count during the transition is correspondingly lower (`2214` vs `3418` at
`t=7`), showing the v3 motion profile bytes from the ELRA theme reach the real
UI animation code. All five frames remain ELRS light-background frames.

**Fallback (`-NoThemeAssets`)** — evidence kept in
`artifacts/no_theme_assets_summary.txt`: the un-patched flash has a blank
`assets` partition, the firmware logs
`params=28 assets=0 theme_ready=0 font_index=255 ui_style=0 bg=0x0000 ...`
and renders the classic monitor page (`frame_0` top colour `#000000`, 15208
non-black pixels, hash `786576c21cb39367…`). The bake step therefore changes
what the QEMU CPU firmware actually parses and draws.

## What is real vs. adapted

Real, unchanged code compiled/executed in this app:

* `main/v2/v2_ui.c` — full UI state machine, ELRS and classic draw paths,
  `motion_dur()`/`motion_curve()` v3 timing, transitions, scenes
* `main/v2/v2_display.c` — framebuffer drawing, text, dissolve strips
* `main/v2/v2_font.c`, `v2_theme.c`, `v2_image.c`, `v2_anim.c`, `v2_assets.c`
* `main/v2/v2_key.c` — real ADC-sample debounce/repeat/long-press state machine
* `main/v2/qrcodegen.c`, `main/crsf_params.c` (real 0x2B parameter parser/cache)
* `tools/sim/params_fixture.c` — unchanged fixture frames fed through
  `crsf_params_handle_response()` (28 fields accepted)
* `tools/simulator/js/format.js`, `theme-format.js`, `theme.js` (imported
  read-only by `make_theme_assets.mjs` to pack the theme container)
* ESP-IDF 5.4.2 bootloader, FreeRTOS (1000 Hz tick), `esp_partition` mmap of
  the `assets` partition, real `nvs_flash` on the QEMU SPI flash model, UART
  driver for UART1

QEMU-side adaptation (`main/` only):

* `qemu_hal.c`
  * Implements the `esp_lcd`/`spi_master` panel API used by `v2_display.c`
    (`esp_lcd_panel_draw_bitmap` etc.) and maintains the 240x135 panel image
    like `tools/sim/panel.c`, including partial strips during slide transitions.
  * On every draw, copies the full panel image to `esp_rgb` VRAM at
    `0x20000000` and programs the `esp_rgb` MMIO registers at `0x21000000`:
    `WIN_SIZE (0x04) = 240<<16 | 135`, `BPP (0x18) = 16`,
    `UPDATE_FROM (0x08) = 0`, `UPDATE_TO (0x0c) = 240<<16 | 135`,
    `UPDATE_CONTENT (0x10) = 0`, `UPDATE_STATUS (0x14) = 1`.
    `UPDATE_CONTENT` is an offset inside `esp_rgb`'s VRAM AddressSpace, so `0`
    selects physical VRAM base `0x20000000` (verified from the
    `esp-develop-9.0.0-20240606` `hw/display/esp_rgb.c`; passing `0x20000000`
    would be rejected as out-of-range).
  * Implements `adc_oneshot_*` for `v2_key.c`: a small UART1 task reads ASCII
    bytes from the second QEMU serial port and injects raw ladder values
    (center 1615, up 2330, left 2540, right 3325, down 3820, none 4095).
    Lowercase `u/d/l/r/c` (or space) tap for 140 ms; uppercase `U/D/L/R/C` hold
    for 1100 ms (long press at 800 ms).
* `qemu_fixtures.c` — adapted from `tools/sim/host.c`: fake CRSF module
  status/link/telemetry snapshots whose RSSI/LQ/battery/GPS/attitude values
  evolve with `xTaskGetTickCount()` (real ms), plus OTA/bridge no-op stubs.
* `qemu_main.c` — boot order mirrors `v2_main.c` + `host.c`: NVS init, key
  input task, fixtures, `v2_assets_init()`, `v2_theme_init()`, `v2_key_init()`,
  `v2_ui_start()` (real `v2_display_init()` + real `v2_ui_task`), params fixture
  load, dashboard refresh. Logs `V2Q_UI_READY` with assets/theme/motion/colour
  state, a 1 Hz `V2Q_TICK` heartbeat (scene/style/speed/curve/pushes/fbhash),
  and `V2Q_ANIM` slide-active edges via `anim_monitor_task`.

## QEMU caveats and findings

1. **HMP/QMP `screendump` is not compiled into this prebuilt QEMU.**
   The installed Espressif QEMU 9.0.0 Windows binary
   (`esp_develop_9.0.0_20240606`) was built without PIXMAN (`CONFIG_PIXMAN`
   unset); HMP `screendump` returns `unknown command: 'screendump'` and QMP
   `query-commands` does not list it. `run.ps1` therefore captures the
   64,800-byte `esp_rgb` VRAM (`0x20000000`) via HMP
   `pmemsave 0x20000000 64800 ...` and converts RGB565 to PNG with
   `frame_tools.py`. This is the exact buffer `esp_rgb` reads when composing its
   console surface; the display console surface itself could not be
   screenshotted with this binary. `frame_tools.py` also accepts P6 `.ppm`
   files should `screendump` be available in another QEMU build.
2. **First FreeRTOS tick workaround.** With this QEMU build, the first
   `SYSTIMER` target0 alarm can assert before the interrupt matrix mapping is
   effective; the 2024 intmatrix model does not re-evaluate a line when its
   source is already high on a map write, and `SYSTIMER_INT_RAW` stays 1 without
   producing a new edge, so the FreeRTOS tick sleeps forever (CPU in WFI).
   `qemu_main.c` clears the pending target0 bit once at `app_main()` start
   (`*(volatile uint32_t *)0x6002306c = 1`); the next periodic 1 ms alarm then
   delivers a fresh edge and `SysTickIsrHandler` runs normally. Later
   `esp-develop` QEMU versions added map-change re-evaluation.
3. **No ST7789 SPI / ADC / RMT hardware in QEMU.** `v2_display.c`'s SPI/LCD
   calls are satisfied by the `esp_rgb` HAL shim; the key ADC is the UART1
   ladder shim. No SPI2/RMT/ADC peripheral is exercised.
4. **Fixtures instead of a real radio link / OTA hotspot.** CRSF status, link
   stats, monitor channels, telemetry, ELRS status and parameter table come from
   `qemu_fixtures.c` + `params_fixture.c` (same values the wasm simulator uses),
   not from UART0/GPIO0 CRSF hardware. `ota_wifi_*` and `v2_bridge_*` are stubs.
5. **Theme assets by default; fallback verified.** `run.ps1` bakes one v3 ELRS
   THEME entry into the `assets` partition at `0x200000` unless
   `-NoThemeAssets` is passed. With the default bake the real firmware logs
   `theme_ready=1`, `font_index=255`, `ui_style=1`; with `-NoThemeAssets` it
   falls back to the built-in classic theme (`theme_ready=0`, `ui_style=0`). The
   container is a single THEME entry only (no custom fonts/images/anim assets
   beyond the built-in 5x7 font), and uses the exact ELRS colours from
   `tools/simulator/js/theme.js`.
6. **Scripted captures.** `run.ps1` drives the key sequence and stops QEMU at
   the end; there is no interactive GUI window in this prototype.

## Files

| Path | Purpose |
|---|---|
| `CMakeLists.txt`, `sdkconfig.defaults`, `partitions.csv` | ESP-IDF project (`set(COMPONENTS main)` + explicit `PRIV_REQUIRES`; 4 MB flash with `factory` app and `assets` data partition at `0x200000`, size `0x10000`) |
| `main/CMakeLists.txt` | Registers real `main/v2/*.c`, `main/crsf_params.c`, `tools/sim/params_fixture.c`, and the QEMU HAL/fixtures; defines `V2_GOLDEN_TEST` for `v2_display_golden_fb()` |
| `main/qemu_main.c` | `app_main`: NVS, fixtures, assets/theme/font, UI start, params load, systimer tick workaround, theme/asset log, 1 Hz heartbeat, slide-active monitor task |
| `main/qemu_hal.c`, `qemu_hal.h` | esp_rgb panel/MMIO backend, esp_lcd/SPI/ADC shims, UART1 key task, counters |
| `main/qemu_fixtures.c` | Time-varying CRSF/telemetry fixtures, OTA/bridge stubs, boot fixture values |
| `make_theme_assets.mjs` | Packs the v3 ELRS theme via `tools/simulator/js/{format,theme-format,theme}.js`, reads `partitions.csv`, writes `assets.bin`, optionally patches the flash image at the assets partition offset and verifies readback |
| `efuse.default.hex` | 1024-byte default ESP32-C3 efuse image from IDF `qemu_ext.py` |
| `run.ps1` | Build → merge flash/efuse → bake/patch ELRS theme → launch QEMU → capture no-input/key frames → validate → stop |
| `frame_tools.py` | Pure-stdlib RGB565/PPM stats (hash, colours, top colour/lightness, pixel diffs) + PNG writer (3× nearest-neighbor PNGs) |
| `artifacts/` (generated, git-ignored) | `frame_0..4.rgb565/.png`, `assets.bin`, `theme_build.txt`, `frame_stats.jsonl`, `uart0.log`, `qemu_*.log`, `qemu_mtree.txt`, `run_summary.txt`, `motion_speed200_curve3_*.txt`, `no_theme_assets_summary.txt`, `qemu_flash.bin`, `efuse.bin` |
