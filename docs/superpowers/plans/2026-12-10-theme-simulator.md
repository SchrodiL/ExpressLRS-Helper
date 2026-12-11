# Theme Editor & Simulator Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let players customize the V2 helper's background image, font, and menu order in a browser editor with live 240×135 preview, then flash the assets straight to the device over WebSerial — without recompiling firmware.

**Architecture:** All theme assets live in a new `assets` data partition (640 KB at `0x360000`) read through `esp_partition_mmap`. Firmware gains four small modules (`v2_assets`, `v2_image`, `v2_font`, `v2_theme`) that fall back to today's hard-coded look when the partition is missing or invalid. A static browser SPA reimplements the same drawing primitives in Canvas 2D, packs assets, and flashes them with `esptool-js`.

**Tech Stack:** ESP-IDF v5.4.2 / C17 / ESP32-C3 (RV32IMC, no FPU), host `gcc` 15.2 for tests, vanilla HTML+JS+Canvas 2D, `esptool-js` via CDN, `opentype.js` for TTF baking.

**Spec:** `docs/superpowers/specs/2026-12-10-theme-simulator-design.md`

## Global Constraints

- Target: `esp32c3`, 4 MB flash, 160 MHz, **no PSRAM**, **no FPU** — no floating point in per-pixel paths.
- Build: `idf.py build` must pass from a clean checkout. Project path must stay ASCII-only (ccache/kconfgen crash on non-ASCII paths).
- Build env on this machine: `$env:IDF_TOOLS_PATH="C:\esp\espressif"; $env:IDF_PATH="C:\esp\esp-idf"; $env:PYTHONIOENCODING="utf-8"; $env:PYTHONUTF8="1"; & C:\esp\esp-idf\export.ps1`
- Host checks (no board needed): `powershell -File tools/tests/run_all.ps1` runs the firmware logic tests, the editor unit tests and the cross-language interop test.
- Existing RAM budget: framebuffer `s_fb` is 64.8 KB (`240*135*2`). **Static DRAM is already 293,276 / 321,296 bytes (28,020 free, measured in Task 5)** — do not add large static buffers. The 32.4 KB background/animation index buffer must be heap-allocated on first use and shared between background and animation.
- Assets partition: offset `0x360000`, size `0xA0000`, type `data`, subtype `0x40`.
- Asset container: magic `0x41524C45` ("ELRA"), version `1`, little-endian, entries 4-byte aligned.
- Quantization default 8bpp; 4bpp selectable. Scaling default `cover`.
- Animation cap 64 frames per clip.
- 3 built-in fonts.
- Editor UI bilingual (zh/en), auto-detect from browser, manual toggle.
- Firmware strings stay English. Code comments English. Doc prose may be Chinese.
- **No behaviour change when the assets partition is absent or fails CRC** — device must look and work exactly as today.
- Golden-image test runs on host `gcc`, never enters the device image.

## Review Focus

1. **Missing/corrupt assets partition** — a fresh device with no assets flashed, or a half-written partition. Expected: boots normally with today's black-background look, logs one warning, never crashes or loops.
2. **Palette index out of range** — a truncated image entry or hand-edited `assets.bin`. Expected: clamp to last palette entry, no read past the mmap region.
3. **Text overflow with a proportional font** — wide glyphs in a right-aligned or centered field (`draw_value_right`, `v2_display_text_right`) where the old monospace width fit but the new one does not. Expected: shrink scale as today, then clip at the field edge, never draw outside `[0,239]`.
4. **Glyph missing from an imported font** — the UI prints `dBm`, `◀`, `→`, `%`. Expected: fall back to the built-in 5×7 glyph for that codepoint rather than drawing nothing.
5. **Animation frame index drift** — a clip whose `fps_x10` is 0 or absurd, or a device that was asleep. Expected: clamp frame index into `[0, frame_count)`, never index past the entry.

---

## File Structure

**Firmware (new)**

| File | Responsibility |
|---|---|
| `main/v2/v2_assets.h/.c` | Partition open, mmap, header/CRC validation, entry lookup by type+index, budget stats |
| `main/v2/v2_image.h/.c` | Palette + RLE decode into a 4bpp/8bpp staging buffer, blit to framebuffer, dim overlay |
| `main/v2/v2_font.h/.c` | Font atlas parse, per-glyph advance lookup, glyph raster to framebuffer |
| `main/v2/v2_theme.h/.c` | Theme config parse, page order / quick row order / colour accessors, defaults |

**Firmware (modified)**

| File | Change |
|---|---|
| `partitions.csv` | Append `assets` partition |
| `main/CMakeLists.txt` | Add new sources |
| `main/v2/v2_display.c` | `text_advance`/`text_width` route through `v2_font`; add `v2_display_blit_*` |
| `main/v2/v2_ui.c` | Background paint in `draw_scene`, menu order from `v2_theme`, colours from `v2_theme` |
| `main/v2/v2_main.c` | Call `v2_assets_init()` / `v2_theme_init()` before UI start |

**Host tests (new)**

| File | Responsibility |
|---|---|
| `tools/tests/host_stubs.h` | Minimal ESP-IDF stubs so firmware `.c` files compile with host gcc |
| `tools/tests/test_assets.c` | Container parse, CRC, bounds, missing-partition fallback |
| `tools/tests/test_image.c` | Palette decode, RLE decode, dim, out-of-range clamping |
| `tools/tests/test_font.c` | Advance lookup, missing-glyph fallback, width math |
| `tools/tests/test_theme.c` | Order mapping, defaults |
| `tools/tests/test_main.c` | Tiny assert harness + runner |
| `tools/tests/build_tests.ps1` | Compiles and runs all host tests |
| `tools/tests/golden/` | Golden PNG + expected-scene definitions |

**Browser editor (new)**

| File | Responsibility |
|---|---|
| `tools/simulator/index.html` | Shell + layout |
| `tools/simulator/style.css` | Layout/styling |
| `tools/simulator/js/format.js` | Container constants + pack/unpack (mirrors C) |
| `tools/simulator/js/palette.js` | Median-cut quantization, Floyd–Steinberg dither, RLE encode |
| `tools/simulator/js/raster.js` | Canvas 2D primitives mirroring `v2_display.c` + `v2_ui.c` |
| `tools/simulator/js/fontbake.js` | opentype.js TTF → glyph atlas |
| `tools/simulator/js/scenes.js` | Scene definitions + drawing, shared with golden test |
| `tools/simulator/js/theme.js` | Theme model, menu order, budget accounting |
| `tools/simulator/js/flash.js` | esptool-js wrapper |
| `tools/simulator/js/i18n.js` | zh/en strings |
| `tools/simulator/js/app.js` | Wiring, import handlers, UI state |

---

## Tasks

### Task 1: Host test harness

**Files:**
- Create: `tools/tests/host_stubs.h`
- Create: `tools/tests/test_main.c`
- Create: `tools/tests/build_tests.ps1`

**Interfaces:**
- Produces: `TEST_ASSERT(cond)` macro, `test_run_all()` entry, exit code 0/1. Every later test file includes `test_main.c`'s header contract by declaring `void test_<name>(void)` functions and calling them from `test_run_all()`.

- [ ] **Step 1: Write `host_stubs.h`**

Only what the pure-logic modules need. Keep it to types and no-op logging so the real `.c` files compile unchanged.

```c
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_LOGW(tag, fmt, ...) ((void)0)
#define ESP_LOGI(tag, fmt, ...) ((void)0)
#define ESP_LOGE(tag, fmt, ...) ((void)0)
```

- [ ] **Step 2: Write `test_main.c` with the harness and a self-test**

```c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
static int g_pass;

#define TEST_ASSERT(cond)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);             \
            g_fail++;                                                          \
        } else {                                                               \
            g_pass++;                                                          \
        }                                                                      \
    } while (0)

void test_assets(void);
void test_image(void);
void test_font(void);
void test_theme(void);

int main(void)
{
    test_assets();
    test_image();
    test_font();
    test_theme();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
```

- [ ] **Step 3: Write `build_tests.ps1`**

Compiles each firmware logic module together with its test file and the harness, using host gcc with the stubs directory first on the include path.

```powershell
$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\..\.."
$out  = "$env:TEMP\elrs-host-tests"
New-Item -ItemType Directory -Force -Path $out | Out-Null

$srcs = @(
    "$root\main\v2\v2_assets.c",
    "$root\main\v2\v2_image.c",
    "$root\main\v2\v2_font.c",
    "$root\main\v2\v2_theme.c",
    "$root\tools\tests\test_assets.c",
    "$root\tools\tests\test_image.c",
    "$root\tools\tests\test_font.c",
    "$root\tools\tests\test_theme.c",
    "$root\tools\tests\test_main.c"
) | Where-Object { Test-Path $_ }

gcc -std=c17 -O1 -g -Wall -Wextra -Werror `
    -I "$root\tools\tests" -I "$root\main" -I "$root\main\v2" `
    -o "$out\tests.exe" @srcs
if ($LASTEXITCODE -ne 0) { throw "compile failed" }

& "$out\tests.exe"
exit $LASTEXITCODE
```

- [ ] **Step 4: Run it, expect a link error naming the missing test functions**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: FAIL — undefined reference to `test_assets` etc. (the `.c` files do not exist yet). This proves the harness wiring is live.

- [ ] **Step 5: Commit**

```bash
git add tools/tests
git commit -m "test: add host test harness for firmware logic modules"
```

---

### Task 2: Asset container format and loader

**Files:**
- Create: `main/v2/v2_assets.h`
- Create: `main/v2/v2_assets.c`
- Create: `tools/tests/test_assets.c`
- Modify: `tools/tests/build_tests.ps1` (already lists the source; no change needed)

**Interfaces:**
- Produces:
  - `typedef enum { V2_ASSET_THEME=0, V2_ASSET_FONT=1, V2_ASSET_IMAGE=2, V2_ASSET_ANIM=3 } v2_asset_type_t;`
  - `typedef enum { V2_FMT_RGB565=0, V2_FMT_PAL8=1, V2_FMT_PAL4=2, V2_FMT_PAL8_RLE=3, V2_FMT_PAL4_RLE=4 } v2_asset_format_t;`
  - `typedef struct { uint8_t type, format; uint16_t flags; uint32_t offset, length; uint16_t width, height, frame_count, fps_x10; char name[16]; uint32_t reserved; } v2_asset_entry_t;`
  - `bool v2_assets_init(void)` — opens the `assets` partition and mmaps it; false on any failure
  - `bool v2_assets_ready(void)`
  - `const v2_asset_entry_t *v2_assets_find(v2_asset_type_t type, uint16_t index)`
  - `const uint8_t *v2_assets_data(const v2_asset_entry_t *e)` — payload pointer, NULL if entry is out of the mapped region
  - `uint32_t v2_assets_used_bytes(void)`, `uint32_t v2_assets_capacity_bytes(void)`
  - `void v2_assets_test_set_blob(const uint8_t *blob, size_t len)` — test-only seam that bypasses the partition API

- [ ] **Step 1: Write the failing test**

```c
#include "v2_assets.h"

static uint8_t g_blob[4096];

static void build_header(uint8_t *b, uint16_t entries, uint32_t total)
{
    memset(b, 0, 4096);
    uint32_t magic = 0x41524C45;
    memcpy(b + 0, &magic, 4);
    uint16_t ver = 1;
    memcpy(b + 4, &ver, 2);
    memcpy(b + 6, &entries, 2);
    memcpy(b + 8, &total, 4);
}

void test_assets(void)
{
    /* missing blob -> not ready, find returns NULL, no crash */
    /* (Review Focus #1: a device with no assets partition must boot normally) */
    v2_assets_test_set_blob(NULL, 0);
    TEST_ASSERT(v2_assets_init() == false);
    TEST_ASSERT(v2_assets_ready() == false);
    TEST_ASSERT(v2_assets_find(V2_ASSET_IMAGE, 0) == NULL);

    /* bad magic -> rejected */
    build_header(g_blob, 1, 4096);
    g_blob[0] = 0x00;
    v2_assets_test_set_blob(g_blob, 4096);
    TEST_ASSERT(v2_assets_init() == false);

    /* good magic, one image entry, payload readable */
    build_header(g_blob, 1, 4096);
    v2_asset_entry_t e;
    memset(&e, 0, sizeof(e));
    e.type = V2_ASSET_IMAGE;
    e.format = V2_FMT_PAL8;
    e.offset = 64;
    e.length = 32;
    e.width = 4;
    e.height = 8;
    e.frame_count = 1;
    memcpy(g_blob + 16, &e, sizeof(e));
    g_blob[64] = 0xAB;

    v2_assets_test_set_blob(g_blob, 4096);
    TEST_ASSERT(v2_assets_init() == true);
    const v2_asset_entry_t *found = v2_assets_find(V2_ASSET_IMAGE, 0);
    TEST_ASSERT(found != NULL);
    TEST_ASSERT(found->width == 4 && found->height == 8);
    TEST_ASSERT(v2_assets_data(found) != NULL);
    TEST_ASSERT(v2_assets_data(found)[0] == 0xAB);

    /* out-of-range index -> NULL */
    TEST_ASSERT(v2_assets_find(V2_ASSET_IMAGE, 5) == NULL);
    TEST_ASSERT(v2_assets_find(V2_ASSET_FONT, 0) == NULL);

    /* entry whose payload runs past the blob -> data() returns NULL */
    e.offset = 4090;
    e.length = 4096;
    memcpy(g_blob + 16, &e, sizeof(e));
    v2_assets_test_set_blob(g_blob, 4096);
    TEST_ASSERT(v2_assets_init() == true);
    const v2_asset_entry_t *oob = v2_assets_find(V2_ASSET_IMAGE, 0);
    TEST_ASSERT(oob != NULL);
    TEST_ASSERT(v2_assets_data(oob) == NULL);

    v2_assets_test_set_blob(NULL, 0);
}
```

- [ ] **Step 2: Run, expect link failure for `v2_assets_*`**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: FAIL — undefined references to `v2_assets_init` etc.

- [ ] **Step 3: Implement `v2_assets.h`**

```c
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define V2_ASSET_MAGIC   0x41524C45u  /* "ELRA" */
#define V2_ASSET_VERSION 1

typedef enum {
    V2_ASSET_THEME = 0,
    V2_ASSET_FONT  = 1,
    V2_ASSET_IMAGE = 2,
    V2_ASSET_ANIM  = 3,
} v2_asset_type_t;

typedef enum {
    V2_FMT_RGB565   = 0,
    V2_FMT_PAL8     = 1,
    V2_FMT_PAL4     = 2,
    V2_FMT_PAL8_RLE = 3,
    V2_FMT_PAL4_RLE = 4,
} v2_asset_format_t;

typedef struct {
    uint8_t  type;
    uint8_t  format;
    uint16_t flags;
    uint32_t offset;
    uint32_t length;
    uint16_t width;
    uint16_t height;
    uint16_t frame_count;
    uint16_t fps_x10;
    char     name[16];
    uint32_t reserved;
} v2_asset_entry_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t entry_count;
    uint32_t total_len;
    uint32_t crc32;
    uint32_t reserved[3];
} v2_asset_header_t;

bool v2_assets_init(void);
bool v2_assets_ready(void);
const v2_asset_entry_t *v2_assets_find(v2_asset_type_t type, uint16_t index);
const uint8_t *v2_assets_data(const v2_asset_entry_t *e);
uint32_t v2_assets_used_bytes(void);
uint32_t v2_assets_capacity_bytes(void);

/* Test seam: supply a blob instead of a real partition. Pass NULL to clear. */
void v2_assets_test_set_blob(const uint8_t *blob, size_t len);
```

- [ ] **Step 4: Implement `v2_assets.c`**

Key points the implementer must get right: `__attribute__((weak))` is not needed — instead compile-time switch on `#ifdef ESP_PLATFORM` for the partition path and use the test blob otherwise. CRC32 is standard IEEE 802.3 (poly `0xEDB88320`, reflected, init `0xFFFFFFFF`, final complement). The `crc32` field sits at offset 12, so the rule is: CRC covers `blob[0..12)` plus `blob[16..total_len)`. Known-answer vector: CRC32 of ASCII `123456789` is `0xCBF43926` — assert this in the test so a wrong polynomial is caught immediately.

```c
#include "v2_assets.h"

#ifdef ESP_PLATFORM
#include "esp_partition.h"
#include "esp_log.h"
#endif

static const uint8_t *s_blob;
static size_t s_len;
static const v2_asset_header_t *s_hdr;
static const v2_asset_entry_t *s_entries;
static bool s_ready;

static uint32_t crc32_ieee(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1)));
        }
    }
    return ~c;
}

void v2_assets_test_set_blob(const uint8_t *blob, size_t len)
{
    s_blob = blob;
    s_len = len;
    s_ready = false;
    s_hdr = NULL;
    s_entries = NULL;
}

bool v2_assets_init(void)
{
    s_ready = false;
    s_hdr = NULL;
    s_entries = NULL;

    if (!s_blob || s_len < sizeof(v2_asset_header_t)) {
        return false;
    }
    const v2_asset_header_t *h = (const v2_asset_header_t *)s_blob;
    if (h->magic != V2_ASSET_MAGIC || h->version != V2_ASSET_VERSION) {
        return false;
    }
    if (h->total_len > s_len || h->total_len < sizeof(v2_asset_header_t)) {
        return false;
    }
    const size_t entry_bytes = (size_t)h->entry_count * sizeof(v2_asset_entry_t);
    if (sizeof(v2_asset_header_t) + entry_bytes > h->total_len) {
        return false;
    }
    /* CRC over everything except the crc32 field itself */
    uint32_t c = crc32_ieee(s_blob, offsetof(v2_asset_header_t, crc32));
    c = crc32_ieee_continue(c, s_blob + offsetof(v2_asset_header_t, crc32) + 4,
                            h->total_len - offsetof(v2_asset_header_t, crc32) - 4);
    if (c != h->crc32) {
        return false;
    }
    s_hdr = h;
    s_entries = (const v2_asset_entry_t *)(s_blob + sizeof(v2_asset_header_t));
    s_ready = true;
    return true;
}
```

`crc32_ieee_continue` is the same loop with the incoming register value and a single final complement; the plan's implementer should factor the loop so both share it.

- [ ] **Step 5: Implement `v2_assets_find`, `v2_assets_data`, stats**

`find` walks `s_entries[0..entry_count)`, counting matches of `type` until `index` is reached. `data` returns `s_blob + e->offset` only if `e->offset <= s_len && e->length <= s_len - e->offset`, else NULL. `used_bytes` returns `s_hdr->total_len`; `capacity_bytes` returns `0xA0000`.

- [ ] **Step 6: Run tests, expect pass**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: PASS, `N passed, 0 failed`.

- [ ] **Step 7: Commit**

```bash
git add main/v2/v2_assets.h main/v2/v2_assets.c tools/tests/test_assets.c
git commit -m "feat(v2): asset container format and loader with fallback"
```

---

### Task 3: Assets partition wiring

**Files:**
- Modify: `partitions.csv`
- Modify: `main/CMakeLists.txt`
- Modify: `main/v2/v2_main.c`

**Interfaces:**
- Consumes: `v2_assets_init()`, `v2_assets_ready()` from Task 2.
- Produces: the `assets` partition existing at a stable offset that the browser editor writes to.

- [ ] **Step 1: Append the partition**

`partitions.csv` becomes:

```
# Name,   Type, SubType, Offset,   Size,     Flags
nvs,      data, nvs,     0x9000,   0x6000,
otadata,  data, ota,     0xf000,   0x2000,
phy_init, data, phy,     0x11000,  0x1000,
ota_0,    app,  ota_0,   0x20000,  0x1A0000,
ota_1,    app,  ota_1,   0x1C0000, 0x1A0000,
assets,   data, 0x40,    0x360000, 0xA0000,
```

- [ ] **Step 2: Add sources to `main/CMakeLists.txt`**

Insert into `SRCS`: `"v2/v2_assets.c"`. Later tasks add the rest.

- [ ] **Step 3: Call init from `v2_main.c`**

Before `v2_ui_start();` add:

```c
	if (!v2_assets_init()) {
		ESP_LOGW(TAG, "assets partition missing or invalid; using built-in look");
	}
```

Add `#include "v2_assets.h"` to the includes.

- [ ] **Step 4: Build**

Run: `idf.py build`
Expected: PASS. Partition table shows `assets` at `0x360000` size `0xA0000`.

- [ ] **Step 5: Verify partition table output**

Run: open `build/partition_table/partition-table.csv` and confirm a row for assets. Note the CSV renders the subtype in **decimal** and the size in KB, so the row reads `assets,data,64,0x360000,640K,` — do not grep for `0x40`.

- [ ] **Step 6: Commit**

```bash
git add partitions.csv main/CMakeLists.txt main/v2/v2_main.c
git commit -m "feat(v2): add assets data partition at 0x360000"
```

---

### Task 4: Image decode and blit

**Files:**
- Create: `main/v2/v2_image.h`
- Create: `main/v2/v2_image.c`
- Create: `tools/tests/test_image.c`

**Interfaces:**
- Consumes: `v2_asset_entry_t`, `v2_asset_format_t`, `v2_assets_data()` from Task 2.
- Produces:
  - `typedef struct { uint16_t width, height; uint16_t palette[256]; uint8_t indices[]; } ` — not used; instead the staging buffer is a flat byte array.
  - `bool v2_image_decode(const v2_asset_entry_t *e, uint8_t *dst, size_t dst_len)` — decodes one frame (frame 0) into `dst` as 8-bit palette indices; returns false on any inconsistency
  - `void v2_image_blit(const uint8_t *indices, uint16_t w, uint16_t h, const uint16_t *palette, int x, int y)` — writes through `v2_display_pixel`
  - `void v2_image_blit_dim(const uint8_t *indices, uint16_t w, uint16_t h, const uint16_t *palette, int x, int y, uint8_t dim)` — blends toward black by `dim/255`
  - `const uint16_t *v2_image_palette(const v2_asset_entry_t *e)` — pointer to the palette inside the entry payload (256 or 16 entries)
  - `bool v2_image_decode_frame(const v2_asset_entry_t *e, uint16_t frame, uint8_t *dst, size_t dst_len)` — same as decode but for an arbitrary frame index, clamped

**Palette layout in payload:** first `palette_count * 2` bytes are RGB565 little-endian, then the index data (raw or RLE). `palette_count` comes from **`e->flags`**: `0` means nominal (256 for PAL8/PAL8_RLE, 16 for PAL4/PAL4_RLE); non-zero is the actual count and must not exceed nominal. `flags > nominal` or `palette_count*2 > e->length` is a hard reject — **never infer the count from payload length** (breaks under RLE/multi-frame and hides truncation).

**Frame framing:** every RLE frame, **including frame 0**, has a 4-byte little-endian length prefix. There is no unprefixed-frame special case.

- [ ] **Step 1: Write the failing test**

```c
#include "v2_image.h"
#include <string.h>

static uint8_t g_payload[512];

void test_image(void)
{
    v2_asset_entry_t e;
    memset(&e, 0, sizeof(e));
    e.type = V2_ASSET_IMAGE;
    e.format = V2_FMT_PAL8;
    e.width = 2;
    e.height = 2;
    e.frame_count = 1;

    /* palette: 2 entries, then 4 raw indices */
    g_payload[0] = 0x00; g_payload[1] = 0xF8;  /* red   */
    g_payload[2] = 0xE0; g_payload[3] = 0x07;  /* green */
    g_payload[4] = 0; g_payload[5] = 1;
    g_payload[6] = 1; g_payload[7] = 0;
    e.length = 8;

    uint8_t out[4];
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 0 && out[1] == 1 && out[2] == 1 && out[3] == 0);

    /* buffer too small -> false, no overflow */
    TEST_ASSERT(v2_image_decode(&e, out, 2) == false);

    /* index past palette count is clamped, not read past the table */
    e.format = V2_FMT_PAL8;
    g_payload[4] = 200;  /* only 2 palette entries */
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 1);  /* clamped to last palette entry index */

    /* RLE: [count][value] pairs expand */
    e.format = V2_FMT_PAL8_RLE;
    g_payload[4] = 4; g_payload[5] = 0;  /* four zeros */
    e.length = 6;
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 0 && out[3] == 0);

    /* frame index past the end is clamped to the last frame */
    e.format = V2_FMT_PAL8;
    e.frame_count = 2;
    e.length = 8;
    TEST_ASSERT(v2_image_decode_frame(&e, 99, out, sizeof(out)) == true);
}
```

- [ ] **Step 2: Run, expect link failure**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: FAIL — undefined `v2_image_decode`.

- [ ] **Step 3: Implement `v2_image.h`**

```c
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "v2_assets.h"

#define V2_IMAGE_MAX_PALETTE 256

bool v2_image_decode(const v2_asset_entry_t *e, uint8_t *dst, size_t dst_len);
bool v2_image_decode_frame(const v2_asset_entry_t *e, uint16_t frame,
                           uint8_t *dst, size_t dst_len);
const uint16_t *v2_image_palette(const v2_asset_entry_t *e);
void v2_image_blit(const uint8_t *indices, uint16_t w, uint16_t h,
                   const uint16_t *palette, int x, int y);
void v2_image_blit_dim(const uint8_t *indices, uint16_t w, uint16_t h,
                       const uint16_t *palette, int x, int y, uint8_t dim);
```

- [ ] **Step 4: Implement `v2_image.c`**

Rules the implementer must follow exactly:

- Palette count is `256` for `PAL8*`, `16` for `PAL4*`; palette occupies `count * 2` bytes at the payload start.
- `dst_len` must be at least `w * h`, else return false **before** writing anything.
- Every decoded index is clamped to `count - 1` (Review Focus #2).
- For 4bpp formats, two indices per byte, low nibble first.
- For RLE formats, stream is `[count][value]`; `count == 0` ends the stream early; if the stream ends before `w*h` pixels, the remainder stays as written so far and the function still returns true (a short stream is a truncated file, not a crash).
- `decode_frame` computes the per-frame payload stride: for non-RLE, `palette_bytes + w*h`; for RLE the frames are length-prefixed, so a 4-byte little-endian length precedes each frame's RLE stream.
- `blit_dim` multiplies each channel by `(255 - dim)` using integer math only (no float).

- [ ] **Step 5: Implement blit via `v2_display_pixel`**

Include `v2_display.h`. Clip to `[0,239] × [0,134]` inside the loop rather than relying on `put_pixel`.

- [ ] **Step 6: Run tests, expect pass**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: PASS.

- [ ] **Step 7: Commit**

```bash
git add main/v2/v2_image.h main/v2/v2_image.c tools/tests/test_image.c
git commit -m "feat(v2): palette and RLE image decode with dim blit"
```

---


### Task 5: Background paint in the UI

**Files:**
- Modify: `main/v2/v2_ui.c`
- Modify: `main/CMakeLists.txt`

**Interfaces:**
- Consumes: `v2_assets_find(V2_ASSET_IMAGE, n)`, `v2_image_decode`, `v2_image_palette`, `v2_image_blit_dim` from Tasks 2 and 4.
- Produces: `static void paint_background(void)` used by `draw_scene()`. **Until Task 8 wires the theme in, this function reads a local placeholder `static const uint8_t s_scene_bg_placeholder = V2_THEME_NO_BG;` so behaviour is unchanged; Task 8 replaces the placeholder with `v2_theme_scene_bg()`.**

- [ ] **Step 1: Add the staging buffer and paint function**

In `v2_ui.c`, add near the other statics:

```c
// 4bpp-era staging buffer: one decoded 240x135 frame of palette indices.
static uint8_t s_bg_indices[LCD_H_RES * LCD_V_RES];
static int8_t s_bg_entry = -1;
```

`paint_background()` clears to `V2_BG`, then if an image is mapped for this scene, decodes it once (cache by entry index in `s_bg_entry`) and blits with the scene's dim value.

- [ ] **Step 2: Call it from `draw_scene()`**

At the top of `draw_scene()`, before the switch, call `paint_background();`. Every existing page already calls `v2_display_clear(V2_BG)` itself, so to avoid double-clearing and losing the background, change those calls to only clear when no background is active. Introduce `static bool s_bg_active;` set by `paint_background()` and guard the existing `v2_display_clear` calls.

- [ ] **Step 3: Build**

Run: `idf.py build`
Expected: PASS, binary size grows by roughly 33 KB (the staging buffer is RAM, not flash).

- [ ] **Step 4: Verify no behaviour change**

Flash a device with **no** assets partition content. Expected: identical to today's UI, log line `assets partition missing or invalid; using built-in look`.

- [ ] **Step 5: Commit**

```bash
git add main/v2/v2_ui.c main/CMakeLists.txt
git commit -m "feat(v2): paint theme background behind UI pages"
```

---

### Task 6: Font atlas format and renderer

**Files:**
- Create: `main/v2/v2_font.h`
- Create: `main/v2/v2_font.c`
- Create: `tools/tests/test_font.c`

**Interfaces:**
- Consumes: `v2_asset_entry_t`, `v2_assets_data()`, `v2_assets_find(V2_ASSET_FONT, n)`.
- Produces:
  - `typedef struct { uint8_t glyph_h, baseline, first_char, bpp; uint16_t glyph_count; uint32_t bitmap_offset; } v2_font_hdr_t;`
  - `typedef struct { uint16_t bitmap_off; uint8_t width, advance; int8_t bearing_x, bearing_y; uint8_t reserved; } v2_glyph_t;`
  - `bool v2_font_set_active(uint16_t font_index)` — selects a mapped font; false falls back to built-in
  - `bool v2_font_active(void)`
  - `int v2_font_advance(char c, int scale)` — advance in pixels for `c` at `scale`
  - `int v2_font_text_width(const char *text, int scale)` — returns `Σadv − adv_last + width_last*pixel_w(scale)`. For the built-in 5x7 this equals the old `n*adv - last_pixel_w` exactly.
  - `void v2_font_draw(int x, int y, const char *text, int scale, v2_color_t color)` — renders through the framebuffer

- [ ] **Step 1: Write the failing test**

```c
#include "v2_font.h"
#include <string.h>

/* Build a 2-glyph atlas in a blob and point the font module at it. */
static uint8_t g_blob[1024];

void test_font(void)
{
    /* no active font -> built-in fallback, width matches the old monospace rule */
    v2_font_set_active(0);
    TEST_ASSERT(v2_font_active() == false);
    TEST_ASSERT(v2_font_advance('A', 2) == 12);          /* CHAR_ADVANCE * scale */
    TEST_ASSERT(v2_font_text_width("AB", 2) == 24 - 2);  /* built-in: Σadv - adv + w*pw */

    /* proportional font: 'A' advance 9, 'B' advance 7 */
    memset(g_blob, 0, sizeof(g_blob));
    v2_font_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.glyph_h = 7;   /* atlases must be 7 px tall; bigger type uses scale */
    h.baseline = 10;
    h.first_char = 'A';
    h.glyph_count = 2;
    h.bpp = 1;
    h.bitmap_offset = sizeof(v2_font_hdr_t) + 2 * sizeof(v2_glyph_t);
    memcpy(g_blob, &h, sizeof(h));

    v2_glyph_t g;
    memset(&g, 0, sizeof(g));
    g.width = 7; g.advance = 9;
    memcpy(g_blob + sizeof(h), &g, sizeof(g));
    g.width = 5; g.advance = 7;
    memcpy(g_blob + sizeof(h) + sizeof(g), &g, sizeof(g));

    v2_font_test_set_atlas(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_font_set_active(0) == true);
    TEST_ASSERT(v2_font_active() == true);
    TEST_ASSERT(v2_font_advance('A', 2) == 18);
    TEST_ASSERT(v2_font_advance('B', 2) == 14);
    /* scaled advances: Σadv - adv_last + width_last*pw = (18+14) - 14 + 10 = 28 */
    TEST_ASSERT(v2_font_text_width("AB", 2) == 28);

    /* glyph outside the atlas -> built-in fallback for that char only */
    TEST_ASSERT(v2_font_advance('Z', 2) == 12);

    v2_font_test_set_atlas(NULL, 0);
}
```

- [ ] **Step 2: Run, expect link failure**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: FAIL — undefined `v2_font_set_active`.

- [ ] **Step 3: Implement `v2_font.h`**

```c
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "v2_display.h"

typedef struct {
    uint8_t  version;
    uint8_t  glyph_h;
    uint8_t  baseline;
    uint8_t  first_char;
    uint16_t glyph_count;
    uint8_t  bpp;
    uint8_t  reserved;
    uint32_t bitmap_offset;
} v2_font_hdr_t;

typedef struct {
    uint16_t bitmap_off;
    uint8_t  width;
    uint8_t  advance;
    int8_t   bearing_x;
    int8_t   bearing_y;
    uint8_t  reserved;
} v2_glyph_t;

bool v2_font_set_active(uint16_t font_index);
bool v2_font_active(void);
int  v2_font_advance(char c, int scale);
int  v2_font_text_width(const char *text, int scale);
void v2_font_draw(int x, int y, const char *text, int scale, v2_color_t color);
void v2_font_test_set_atlas(const uint8_t *atlas, size_t len);
```

- [ ] **Step 4: Implement `v2_font.c`**

Rules:

- When no atlas is active, every function must reproduce today's numbers exactly: advance `6 * scale` (and `12` at scale 1), width `Σadv - adv_last + width_last*pixel_w`, which reduces to today's `n*adv - pixel_w` for the built-in 5x7.
- With an atlas, advance is `glyph->advance * scale`; at scale 1 apply the same 2× horizontal stretch as the built-in path.
- A character outside `[first_char, first_char+glyph_count)` returns the **built-in** advance (Review Focus #4).
- `v2_font_draw` must handle `bpp` 1/2/4, **MSB-first column-major**: for column `c`, row `r` is the `bpp`-wide field starting at bit `r*bpp` counted from the most significant bit of the column's first byte. This is the **opposite** of the built-in 5x7 tables, which are LSB-first (bit `row`). Say so explicitly in `v2_font.h`.
- **`glyph_h` must be 7.** Reject any atlas with another height and fall back to built-in; the UI's whole layout is 7 px cells times an integer scale. `baseline` is reserved and must be 7.
- **Review Focus #3:** a proportional font can be wider than the monospace one it replaces. `v2_display_text_right` and `draw_value_right` already step the scale down (3→2→1); after the last step they must clip at the field's right edge instead of drawing past `x = 239`. Add that clip inside `v2_font_draw` when `x` would exceed the width.
- `_Static_assert(sizeof(v2_font_hdr_t) == 12)` and `_Static_assert(sizeof(v2_glyph_t) == 8)` — the glyph struct has trailing pad after `bearing_y`; an external builder writing 7-byte records would misalign every glyph.

- [ ] **Step 5: Wire into `v2_display.c`**

Change `text_advance(scale)` to `v2_font_advance`-based, and `v2_display_text` to dispatch to `v2_font_draw` when a font is active. **Do not change the built-in path's output** — Task 6's tests plus the golden test in Task 12 pin this.

- [ ] **Step 6: Run tests and build**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: PASS.
Run: `idf.py build`
Expected: PASS.

- [ ] **Step 7: Commit**

```bash
git add main/v2/v2_font.h main/v2/v2_font.c main/v2/v2_display.c tools/tests/test_font.c
git commit -m "feat(v2): proportional font atlas with built-in fallback"
```

---

### Task 7: Theme config: order and colours

**Files:**
- Create: `main/v2/v2_theme.h`
- Create: `main/v2/v2_theme.c`
- Create: `tools/tests/test_theme.c`

**Interfaces:**
- Consumes: `v2_assets_find(V2_ASSET_THEME, 0)`, `v2_assets_data()`.
- Produces:
  - `void v2_theme_init(void)` — parses the theme entry; on failure installs defaults
  - `bool v2_theme_ready(void)`
  - `uint8_t v2_theme_page_count(void)`, `uint8_t v2_theme_page_at(uint8_t i)`
  - `uint8_t v2_theme_quick_row_at(uint8_t i)`
  - `uint8_t v2_theme_scene_bg(uint8_t scene)`, `uint8_t v2_theme_scene_dim(uint8_t scene)`
  - `v2_color_t v2_theme_color_bg(void)` and siblings for panel/accent/alert/text/text_dim

- [ ] **Step 1: Write the failing test**

```c
#include "v2_theme.h"
#include <string.h>

void test_theme(void)
{
    /* no theme asset -> defaults, page order is the built-in order */
    v2_theme_init();
    TEST_ASSERT(v2_theme_ready() == false);
    TEST_ASSERT(v2_theme_page_count() > 0);
    TEST_ASSERT(v2_theme_page_at(0) == 1);        /* SC_DASH */
    TEST_ASSERT(v2_theme_scene_bg(1) == 0xFF);    /* no background by default */
    TEST_ASSERT(v2_theme_scene_dim(1) == 0);

    /* a theme that reverses the first two pages and points DASH at image 3 */
    uint8_t blob[256];
    memset(blob, 0, sizeof(blob));
    v2_theme_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.page_count = 2;
    cfg.page_order[0] = 2;   /* SC_LINK */
    cfg.page_order[1] = 1;   /* SC_DASH */
    cfg.scene_bg[1] = 3;
    cfg.scene_dim[1] = 128;
    memcpy(blob, &cfg, sizeof(cfg));

    v2_theme_test_set_cfg(blob, sizeof(cfg));
    v2_theme_init();
    TEST_ASSERT(v2_theme_ready() == true);
    TEST_ASSERT(v2_theme_page_count() == 2);
    TEST_ASSERT(v2_theme_page_at(0) == 2);
    TEST_ASSERT(v2_theme_page_at(1) == 1);
    TEST_ASSERT(v2_theme_scene_bg(1) == 3);
    TEST_ASSERT(v2_theme_scene_dim(1) == 128);

    /* out-of-range page index returns 0xFF, never reads past the array */
    TEST_ASSERT(v2_theme_page_at(99) == 0xFF);

    v2_theme_test_set_cfg(NULL, 0);
}
```

- [ ] **Step 2: Run, expect link failure**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: FAIL.

- [ ] **Step 3: Implement `v2_theme.h`**

```c
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "v2_display.h"

#define V2_THEME_MAX_PAGES 16
#define V2_THEME_MAX_QUICK 8
#define V2_THEME_SCENE_COUNT 25   /* must equal the scene_t count in v2_ui.c (SC_SPLASH..SC_MON_DEVICE) */
#define V2_THEME_NO_BG 0xFF

typedef struct {
    uint8_t  version;
    uint8_t  page_count;
    uint8_t  quick_rows;
    uint8_t  reserved;
    uint8_t  page_order[V2_THEME_MAX_PAGES];
    uint8_t  scene_bg[V2_THEME_SCENE_COUNT];
    uint8_t  scene_dim[V2_THEME_SCENE_COUNT];
    uint8_t  quick_row_order[V2_THEME_MAX_QUICK];
    uint16_t color_bg;
    uint16_t color_panel;
    uint16_t color_accent;
    uint16_t color_alert;
    uint16_t color_text;
    uint16_t color_text_dim;
} v2_theme_cfg_t;

void v2_theme_init(void);
bool v2_theme_ready(void);
uint8_t v2_theme_page_count(void);
uint8_t v2_theme_page_at(uint8_t i);
uint8_t v2_theme_quick_row_at(uint8_t i);
uint8_t v2_theme_scene_bg(uint8_t scene);
uint8_t v2_theme_scene_dim(uint8_t scene);
v2_color_t v2_theme_color_bg(void);
v2_color_t v2_theme_color_panel(void);
v2_color_t v2_theme_color_accent(void);
v2_color_t v2_theme_color_alert(void);
v2_color_t v2_theme_color_text(void);
v2_color_t v2_theme_color_text_dim(void);
void v2_theme_test_set_cfg(const uint8_t *cfg, size_t len);
```

- [ ] **Step 4: Implement `v2_theme.c`**

Defaults must equal today's values exactly: page order `{SC_DASH, SC_LINK, SC_SCOPE, SC_HOPS, SC_DEVICE}`, all `scene_bg = 0xFF`, all `scene_dim = 0`, colours `V2_BG/PANEL/ORANGE/RED/WHITE/G3`.

- [ ] **Step 5: Run tests, expect pass**

Run: `powershell -File tools/tests/build_tests.ps1`
Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add main/v2/v2_theme.h main/v2/v2_theme.c tools/tests/test_theme.c
git commit -m "feat(v2): theme config with page order and colour overrides"
```

---

### Task 8: Wire theme into the UI (page order, quick row order, background)

**Files:**
- Modify: `main/v2/v2_ui.c`
- Modify: `main/v2/v2_main.c`
- Modify: `main/CMakeLists.txt`

**Interfaces:**
- Consumes: everything from Tasks 5, 7.
- Produces: the UI actually obeying the theme.

- [ ] **Step 1: Initialise theme before UI**

In `v2_main.c`, after `v2_assets_init()`, add `v2_theme_init();`.

- [ ] **Step 2: Apply page order to the QUICK carousel - NOT to the dead master pages**

**Correction to the earlier draft:** `SC_DASH`, `SC_LINK`, `SC_SCOPE` and `SC_HOPS` are drawn but **unreachable**. `handle_key` from `SC_DEVICE` maps LEFT/RIGHT to the quick carousel, CENTER to MODEL, DOWN to BINDING, UP to PROFILE - there is no path to those four scenes, and `V2_UI.md`'s "UP/DOWN flips pages" is stale.

Do **not** invent a page carousel. Instead: `v2_theme_page_count()` / `v2_theme_page_at(i)` order the **quick carousel pages** (currently 2: RATE/TELE/SWCH and PWR/DYN/FAN) inside `quick_page_step()` / `quick_goto()`. Entries in `page_order` that name a quick page index select which page appears first.

Add a comment at the `scene_t` definition in `v2_ui.c` noting that the four master pages are unreachable and that theme page order therefore drives the quick carousel.

- [ ] **Step 3: Replace the hard-coded quick row order**

`quick_page_defs()` and the row stepping in `draw_quick`/`quick_save` read `v2_theme_quick_row_at(i)`.

- [ ] **Step 4: Colours stay out of scope for v1**

Do **not** route `V2_BG`/`V2_PANEL`/`V2_ORANGE`/`V2_RED`/`V2_WHITE`/`V2_G3` through the theme in this task. They appear in ~200 places and changing them is a separate, riskier change with no user-facing requirement behind it. The theme config still stores colour fields (harmless; the editor's colour pickers can write them for a later version), but the firmware UI keeps using the `V2_*` constants.

- [ ] **Step 5: Background from theme**

Change `paint_background()` (Task 5) to consult `v2_theme_scene_bg()` / `v2_theme_scene_dim()` instead of the placeholder.

- [ ] **Step 6: Build and verify**

Run: `idf.py build`
Expected: PASS.
Flash with an empty assets partition. Expected: today's UI, today's order.

- [ ] **Step 7: Commit**

```bash
git add main/v2/v2_ui.c main/v2/v2_main.c main/CMakeLists.txt
git commit -m "feat(v2): drive page order, quick order and background from theme"
```

---

### Task 9: Frame-sequence animation playback

**Files:**
- Create: `main/v2/v2_anim.h`
- Create: `main/v2/v2_anim.c`
- Modify: `main/v2/v2_ui.c`
- Modify: `main/CMakeLists.txt`

**Interfaces:**
- Consumes: `v2_assets_find(V2_ASSET_ANIM, n)`, `v2_image_decode_frame`, `v2_image_blit`.
- Produces:
  - `bool v2_anim_active(void)` — true when the current scene has an animation mapped
  - `void v2_anim_tick(uint32_t now_ms)` — advances the frame index, decodes only when the index changes
  - `const uint8_t *v2_anim_indices(void)`, `uint16_t v2_anim_width(void)`, `uint16_t v2_anim_height(void)`, `const uint16_t *v2_anim_palette(void)`
  - `void v2_anim_select(uint8_t anim_index, uint32_t now_ms)` — binds an animation to the current scene

- [ ] **Step 1: Implement frame-index clamping first**

`v2_anim_tick` computes `frame = ((now_ms - t0) * fps_x10 / 1000) / 10`, then `frame %= frame_count`. Guard: if `frame_count == 0` or `fps_x10 == 0`, pin frame to 0 (Review Focus #5). Never index outside `[0, frame_count)`.

**Add a host test for this** in `tools/tests/test_image.c` (the animation frame math lives beside the image decoder so the host build can reach it without the UI):

```c
void test_anim(void)
{
    /* fps_x10 == 0 must not divide by zero or advance */
    TEST_ASSERT(v2_anim_frame_for(0, 1000, 0, 10) == 0);
    /* frame_count == 0 must clamp to 0, not index past an empty clip */
    TEST_ASSERT(v2_anim_frame_for(100, 1000, 0, 0) == 0);
    /* normal advance: 10 fps, 1s elapsed, 10 frames -> wraps to 0 */
    TEST_ASSERT(v2_anim_frame_for(100, 1000, 0, 10) == 0);
    TEST_ASSERT(v2_anim_frame_for(100, 350, 0, 10) == 3);
    /* absurd elapsed time still lands in range */
    uint16_t f = v2_anim_frame_for(100, 0xFFFFFFFFu, 0, 10);
    TEST_ASSERT(f < 10);
}
```

Expose the helper as `uint16_t v2_anim_frame_for(uint16_t fps_x10, uint32_t elapsed_ms, uint32_t t0, uint16_t frame_count)` in `v2_anim.h` so the test can call it directly, and have `v2_anim_tick` use it. Add `void test_anim(void);` to `test_main.c`'s forward declarations and call list, and include `main/v2/v2_anim.c` in `build_tests.ps1`.

- [ ] **Step 2: Add the decode cache**

**Do not add another static buffer** — static DRAM has only ~28 KB free (measured). Reuse the heap-allocated index buffer that Task 5 created for backgrounds (`s_bg_indices` / its accessor) and the `s_last_frame` counter. Keep the invariant: one decoded frame buffer per device, shared by background and animation. Decode only when the computed frame differs from `s_last_frame`.

- [ ] **Step 3: Paint from `paint_background()`**

If `v2_anim_active()`, blit the animation instead of the static image. Keep the static image as the fallback when no animation is mapped.

- [ ] **Step 4: Drive the tick from the UI loop**

In `v2_ui_task`, call `v2_anim_tick(now)` on every loop iteration. Add an animation branch to the existing frame-rate gating so an active animation redraws at `V2_UI_ANIM_FRAME_MS` and only flushes the animation rectangle via `v2_display_flush_strip` — reuse the pattern already used by `hatch_flow`.

- [ ] **Step 5: Build**

Run: `idf.py build`
Expected: PASS. Peak RAM grows by 32.4 KB (one more full-frame index buffer). **If the linker reports low DRAM, share the buffer with `s_bg_indices` from Task 5** — a scene never needs both at once.

- [ ] **Step 6: Commit**

```bash
git add main/v2/v2_anim.h main/v2/v2_anim.c main/v2/v2_ui.c main/CMakeLists.txt
git commit -m "feat(v2): frame-sequence animation playback"
```

---

### Task 10: Browser editor: format and quantization

**Files:**
- Create: `tools/simulator/js/format.js`
- Create: `tools/simulator/js/palette.js`
- Create: `tools/simulator/test/format.test.mjs`

**Interfaces:**
- Produces (ES module exports):
  - `format.js`: `MAGIC`, `VERSION`, `ASSET_TYPE`, `ASSET_FORMAT`, `packContainer(entries) -> Uint8Array`, `parseContainer(bytes) -> {header, entries}`, `crc32(bytes) -> number`
  - `palette.js`: `medianCut(imageData, maxColors) -> Uint16Array`, `quantize(imageData, palette, {dither}) -> Uint8Array`, `rleEncode(indices) -> Uint8Array`, `rgb565(r,g,b) -> number`, `rgb565ToRgb(v) -> [r,g,b]`

- [ ] **Step 1: Write the failing test**

`tools/simulator/test/format.test.mjs`, run with `node --test`:

```js
import test from 'node:test';
import assert from 'node:assert/strict';
import { packContainer, parseContainer, crc32, ASSET_TYPE, ASSET_FORMAT } from '../js/format.js';
import { rgb565, rgb565ToRgb, medianCut, quantize, rleEncode } from '../js/palette.js';

test('rgb565 round-trips within quantization step', () => {
  const v = rgb565(255, 0, 0);
  const [r, g, b] = rgb565ToRgb(v);
  assert.ok(Math.abs(r - 255) <= 8);
  assert.ok(g <= 4 && b <= 4);
});

test('container round-trips one image entry', () => {
  const payload = new Uint8Array([1, 2, 3, 4]);
  const bytes = packContainer([
    { type: ASSET_TYPE.IMAGE, format: ASSET_FORMAT.PAL8, width: 2, height: 2,
      frameCount: 1, fpsX10: 0, name: 'bg0', data: payload },
  ]);
  const parsed = parseContainer(bytes);
  assert.equal(parsed.entries.length, 1);
  assert.equal(parsed.entries[0].width, 2);
  assert.deepEqual(Array.from(parsed.entries[0].data), [1, 2, 3, 4]);
});

test('crc32 detects a flipped byte', () => {
  const bytes = packContainer([{ type: ASSET_TYPE.THEME, format: 0, width: 0, height: 0,
    frameCount: 0, fpsX10: 0, name: 't', data: new Uint8Array(32) }]);
  assert.doesNotThrow(() => parseContainer(bytes));
  bytes[bytes.length - 1] ^= 0xFF;
  assert.throws(() => parseContainer(bytes), /crc/i);
});

test('rle shrinks a flat run', () => {
  const flat = new Uint8Array(100).fill(7);
  const enc = rleEncode(flat);
  assert.ok(enc.length < flat.length);
});

test('quantize never emits an index past the palette', () => {
  const img = { width: 8, height: 8, data: new Uint8ClampedArray(8 * 8 * 4) };
  for (let i = 0; i < img.data.length; i += 4) {
    img.data[i] = i % 255; img.data[i + 1] = 64; img.data[i + 2] = 128; img.data[i + 3] = 255;
  }
  const pal = medianCut(img, 16);
  const idx = quantize(img, pal, { dither: false });
  const max = Math.max(...idx);
  assert.ok(max < 16);
});
```

- [ ] **Step 2: Run, expect module-not-found**

Run: `node --test tools/simulator/test/*.test.mjs`
Expected: FAIL — cannot find `../js/format.js`.

- [ ] **Step 3: Implement `format.js`**

Header layout must byte-match `v2_asset_header_t` and `v2_asset_entry_t` in `v2_assets.h`: **28-byte header** (`magic u32` @0, `version u16` @4, `entry_count u16` @6, `total_len u32` @8, `crc32 u32` @12, `reserved u32[3]` @16), then **40-byte entries** (`type u8` @0, `format u8` @1, `flags u16` @2, `offset u32` @4, `length u32` @8, `width u16` @12, `height u16` @14, `frame_count u16` @16, `fps_x10 u16` @18, `name char[16]` @20, `reserved u32` @36), then 4-byte-aligned payloads. CRC covers `bytes[0..12)` plus `bytes[16..total_len)` — i.e. everything except the 4-byte `crc32` field. Known-answer vector: CRC32 of ASCII `123456789` is `0xCBF43926`.

These sizes were corrected during Task 2: the earlier draft said 32/32 and a CRC range of `[0..16)`+`[20..)`, which does not match the declared field lists. `sizeof` was verified with host gcc: header 28, entry 40, `crc32` at offset 12.

- [ ] **Step 4: Implement `palette.js`**

Median cut on the RGB histogram, then nearest-colour lookup in RGB565 space. Dithering is Floyd–Steinberg in 8-bit RGB before the nearest lookup. `rleEncode` emits `[count<=255][value]` pairs and must be decodable by `v2_image.c`'s RLE path.

**Two packer rules that must match the firmware exactly**, both settled during Task 4 review:

1. Write the actual palette size into the entry's `flags` field. Do not rely on the reader inferring it, and do not write `0` unless the palette really is the nominal 256 (PAL8) or 16 (PAL4).
2. Every animation frame's RLE stream — **including frame 0** — is prefixed with a 4-byte little-endian length. There is no unprefixed first frame.
3. The theme `scene_bg` value uses the high bit as a namespace: `0xFF` = none, `0x00..0x7F` = the Nth static image, `0x80|n` = the Nth animation. `v2_assets_find()` counts per type, so without this an index would select both an image and an animation.

- [ ] **Step 5: Run tests, expect pass**

Run: `node --test tools/simulator/test/*.test.mjs`
Expected: PASS, 5 tests.

- [ ] **Step 6: Commit**

```bash
git add tools/simulator/js/format.js tools/simulator/js/palette.js tools/simulator/test/format.test.mjs
git commit -m "feat(sim): asset container packer and palette quantizer"
```

---

### Task 11: Browser editor: canvas renderer and scenes

**Files:**
- Create: `tools/simulator/js/raster.js`
- Create: `tools/simulator/js/scenes.js`
- Create: `tools/simulator/test/raster.test.mjs`

**Interfaces:**
- Produces:
  - `raster.js`: `createRaster(width, height)` returning an object with `clear`, `fill`, `rect`, `hline`, `vline`, `dashedHline`, `pixel`, `text`, `textRight`, `textCenter`, `textWidth`, `segBar`, `graph`, `flush()` (returns `ImageData`)
  - `scenes.js`: `SCENES` array of `{ id, name, draw(raster, state) }` covering `dash`, `link`, `scope`, `hops`, `device`, `quick`, `model`, `menu`

- [ ] **Step 1: Write the failing test**

```js
import test from 'node:test';
import assert from 'node:assert/strict';
import { createRaster } from '../js/raster.js';

test('text at scale 1 stretches glyphs 2px wide, matching firmware', () => {
  const r = createRaster(240, 135);
  r.clear(0);
  r.text(0, 0, 'I', 1, 0xFFFF);
  // 'I' is a 5px-wide glyph; at scale 1 it occupies 10px, not 5
  const w = r.textWidth('I', 1);
  assert.equal(w, 10);
});

test('textWidth subtracts the last pixel width, not the advance', () => {
  const r = createRaster(240, 135);
  assert.equal(r.textWidth('AB', 2), 2 * 12 - 2);
});

test('textRight never draws past x_right', () => {
  const r = createRaster(240, 135);
  r.clear(0);
  r.textRight(239, 0, 'WIDE TEXT', 3, 0xFFFF);
  const d = r.flush().data;
  let rightmost = -1;
  for (let y = 0; y < 135; y++)
    for (let x = 0; x < 240; x++)
      if (d[(y * 240 + x) * 4 + 3] !== 0) rightmost = Math.max(rightmost, x);
  assert.ok(rightmost <= 239);
});

test('every scene draws without throwing', async () => {
  const { SCENES } = await import('../js/scenes.js');
  const r = createRaster(240, 135);
  for (const s of SCENES) assert.doesNotThrow(() => s.draw(r, {}));
});
```

- [ ] **Step 2: Run, expect failure**

Run: `node --test tools/simulator/test/*.test.mjs`
Expected: FAIL — cannot find `../js/raster.js`.

- [ ] **Step 3: Implement `raster.js`**

Every primitive must match `v2_display.c` exactly:

- `text` at `scale === 1` draws each glyph pixel 2 px wide, 1 px tall.
- `textWidth` is `n * advance - lastPixelWidth`, where `lastPixelWidth` is `2` at scale 1, else `scale`.
- Glyph bitmaps are the same 5×7 column-major tables; copy them verbatim from `v2_display.c` into a JS module so there is one source of truth in the editor.
- All drawing clips to the canvas bounds.

- [ ] **Step 4: Implement `scenes.js`**

Reimplement the eight master-mode pages using only `raster.js` primitives, reading values from a plain `state` object (`lq`, `rssi`, `snr`, `rate`, `power`, `telem`, `channels`, `params`). Layout constants copied from `v2_ui.c`.

- [ ] **Step 5: Run tests, expect pass**

Run: `node --test tools/simulator/test/*.test.mjs`
Expected: PASS, 4 new tests.

- [ ] **Step 6: Commit**

```bash
git add tools/simulator/js/raster.js tools/simulator/js/scenes.js tools/simulator/test/raster.test.mjs
git commit -m "feat(sim): canvas raster primitives and scene renderers"
```

---

### Task 12: Golden-image parity test (real firmware drawing code)

**Files:**
- Already created: `tools/tests/golden/stubs/` (ESP-IDF stub headers) and `tools/tests/golden/stubs/stub_impl.c` (no-op panel/SPI/GPIO)
- Create: `tools/tests/golden/primitive_script.h` — one shared list of drawing operations
- Create: `tools/tests/golden/firmware_render.c` — runs the script through the REAL `main/v2/v2_display.c`
- Create: `tools/tests/golden/run_golden.ps1`
- Create: `tools/simulator/test/golden.test.mjs` — runs the same script through `raster.js`
- Create: `tools/tests/golden/expected/*.rgb565` (generated, committed)

**Interfaces:**
- Consumes: `raster.js` (Task 11). Produces: a byte-exact gate between the firmware renderer and the editor renderer.

**Controller note (verified before this task):** `main/v2/v2_display.c` **does** build and link on the host with the stub headers plus `stub_impl.c`, and reproduces `v2_display_text_width("AB", 2) == 22`. Do not attempt to host-compile `v2_ui.c` — it needs FreeRTOS, NVS and the CRSF driver. Scene-level parity is therefore a manual acceptance step; this task pins the **primitives**, which is where layout drift actually lives.

- [ ] **Step 1: Define one script both renderers execute**

`primitive_script.h` lists operations as a small struct array (op code + args), covering at minimum:
- `clear`
- `fill` at several rectangles, including ones that straddle the edges
- `hline`, `vline`, `rect`, `dashed_hline`
- `pixel` at (0,0), (239,0), (0,134), (239,134), and one out of bounds
- `text` of `"ACQUIRING"`, `"-65dBm"`, `"NO SIGNAL"`, `"100%"`, `"1.87M"` at scales 1, 2, 3, 4, 6
- `text_right` at x=234 and x=239 with `"1.87M"` and `"1000.0mW"`
- `text_center`
- a `seg_bar`-like series of fills and a graph-like polyline (as plain fills/lines)

- [ ] **Step 2: Firmware renderer**

`firmware_render.c` includes `v2_display.h`, applies the script, then writes the 240×135 RGB565 framebuffer to stdout (or a file given in argv). Compile it with:
`gcc -std=c17 -I tools/tests/golden/stubs -I main/v2 -I main -o out.exe firmware_render.c main/v2/v2_display.c main/v2/v2_font.c tools/tests/golden/stubs/stub_impl.c`

- [ ] **Step 3: Editor renderer**

`golden.test.mjs` runs the identical script through `raster.js`, converts the resulting `ImageData` to RGB565, and compares byte-for-byte against the committed `expected/*.rgb565`.

- [ ] **Step 4: Generate expectations and gate**

`run_golden.ps1 -Update` rewrites `expected/`. Then `node --test tools/simulator/test/*.test.mjs` must pass. Deliberately change one constant in `raster.js`, confirm the test FAILS, revert.

- [ ] **Step 5: Commit**

```bash
git add tools/tests/golden tools/simulator/test/golden.test.mjs tools/simulator/js/raster.js
git commit -m "test: golden-image parity between firmware and editor renderers"
```
### Task 13: Browser editor shell, i18n, and import UI

**Files:**
- Create: `tools/simulator/index.html`
- Create: `tools/simulator/style.css`
- Create: `tools/simulator/js/i18n.js`
- Create: `tools/simulator/js/theme.js`
- Create: `tools/simulator/js/app.js`

**Interfaces:**
- Consumes: Tasks 10–12.
- Produces: a working SPA at `tools/simulator/index.html`.

- [ ] **Step 1: Build the three-pane layout**

Left: asset list + drag-drop zone. Centre: 240×135 canvas at 4× with play/pause. Right: menu order (drag to reorder), font picker, background assignment, colour pickers. Bottom: budget bar, `Connect`, `Flash`.

- [ ] **Step 2: Implement `i18n.js`**

`t(key)` returns the string for the current language; `setLang('zh'|'en')`; default from `navigator.language`. Every visible label goes through `t()`.

- [ ] **Step 3: Implement `theme.js`**

Model holding the page order, quick row order, per-scene background and dim, colours, and the asset list. `budget()` returns `{used, capacity, breakdown}`. `toThemePayload()` serialises a `v2_theme_cfg_t`-shaped `Uint8Array`.

- [ ] **Step 4: Implement import handlers**

- Images: `createImageBitmap`, draw to an offscreen 240×135 canvas with the chosen fit mode, read `ImageData`.
- GIF: parse frames via `ImageDecoder` when available, else a bundled minimal GIF parser; cap at 64 frames.
- Video: `<video>` + seek + `drawImage` per frame at the chosen fps.
- TTF: `opentype.js` load, bake glyphs for ASCII 32–126 into a **7 px cell** (`glyph_h = 7`, `baseline = 7`) — the editor must not offer other heights, because the firmware rejects them. Emit `v2_font_hdr_t` + 8-byte glyph records + 1/2/4bpp bitmap, **MSB-first column-major** (opposite of the built-in 5x7). Compute each `advance` from the font's proportional metrics and clamp it to 1..255; reject zero.

- [ ] **Step 5: Wire live preview**

On any change, re-render the active scene into the canvas. Animation preview runs off `requestAnimationFrame` with the clip's fps.

- [ ] **Step 6: Manual verification**

Open `tools/simulator/index.html` in Chrome. Import a PNG, see it behind the DASH page, reorder pages, switch fonts, watch the budget bar. Expected: all work without console errors.

- [ ] **Step 7: Commit**

```bash
git add tools/simulator
git commit -m "feat(sim): editor shell with import, preview and budget UI"
```

---

### Task 13b: Animation import and font baking

**Files:**
- Create: `tools/simulator/js/anim-import.js`
- Create: `tools/simulator/js/fontbake.js`
- Modify: `tools/simulator/js/app.js`
- Create: `tools/simulator/test/anim-import.test.mjs`
- Create: `tools/simulator/test/fontbake.test.mjs`

**Interfaces:**
- Consumes: `palette.js`, `format.js`, `rle.js`, `theme.js` (Task 13).
- Produces: `framesToAnimEntry(frames, fps)` and `bakeFont(fontData, {bpp})`.

**Contract notes (firmware-checked, do not change):**
- Every RLE frame, including frame 0, carries a 4-byte little-endian length prefix.
- `flags` carries the real palette entry count; never 0 unless the palette is nominal.
- Fonts are 7 px cells: `glyph_h = 7`, `baseline = 7`. Bigger type comes from the firmware's integer `scale`, never from a taller cell.
- Font glyph bitmaps are **MSB-first column-major** — the opposite of the built-in 5x7 tables. Glyph records are 8 bytes; header is 12.
- Animation frames max 64; `fps_x10` is frames per second times 10.

- [ ] **Step 1: Animation import**

`framesToAnimEntry(frames, fpsX10)`: `frames` is an array of `ImageData` at 240x135. Quantize all frames against ONE shared palette (so colours do not flicker), RLE-encode each frame with its 4-byte prefix, concatenate, and return `{format: ASSET_FORMAT.PAL8_RLE, flags: palette.length, width, height, frameCount, fpsX10, data}`. Reject more than 64 frames.

- [ ] **Step 2: GIF and video sources**

In `app.js`, accept GIF via a bundled minimal decoder or `ImageDecoder` when available, and video via `<video>` + seek + `drawImage`. Cap at 64 frames and offer a frames-per-second picker (5, 8, 10, 12).

- [ ] **Step 3: Font baking**

`bakeFont(fontData, {bpp = 1})` using `opentype.js`: rasterise ASCII 32..126 into 7 px cells at the font's own scale-to-7px size, emit the 12-byte header, 8-byte glyph records with per-glyph `advance` (clamped 1..255), then the MSB-first column-major bitmap.

- [ ] **Step 4: Tests**

- `framesToAnimEntry` round-trips through `v2_image`-compatible decoding: encode 2 frames, decode with `rleDecode` after stripping each 4-byte prefix, compare to the quantised input.
- more than 64 frames is rejected.
- shared palette: every frame's decoded indices index the same palette array.
- `bakeFont` output is parsed by a Node mirror of `v2_font.c`'s `install_atlas` rules (header 12, glyph 8, `glyph_h`/`baseline` 7, advance non-zero, bitmap_offset >= table size) and accepted.
- a glyph pixel round-trips at bpp 1, 2 and 4 (set a pixel, read it back through the MSB-first rule).

- [ ] **Step 5: Verify and commit**

Run `cd tools/simulator; node --test test/*.test.mjs` and `powershell -File tools/tests/run_all.ps1`.

```bash
git add tools/simulator
git commit -m "feat(sim): animation import and 7 px font baking"
```

---

### Task 14: WebSerial flashing

**Files:**
- Create: `tools/simulator/js/flash.js`
- Modify: `tools/simulator/js/app.js`
- Modify: `tools/simulator/index.html`

**Interfaces:**
- Produces: `flashAssets(bytes, {onProgress}) -> Promise<void>` writing only the assets region.

- [ ] **Step 1: Implement the wrapper**

Load `esptool-js` from `https://unpkg.com/esptool-js/bundle.js` via a dynamic import. Create `Transport` + `ESPLoader` at 115200, `await esploader.main()`, then `writeFlash` with `fileArray: [{ data: bytes, address: 0x360000 }]`, `flashMode: 'dio'`, `flashFreq: '80m'`, `flashSize: '4MB'`, `eraseAll: false`, `compress: true`. Then `await esploader.after('hard_reset')`.

- [ ] **Step 2: Guard the size**

Refuse to flash if `bytes.length > 0xA0000`, with a clear message naming the overflow in KB.

- [ ] **Step 3: Add the UI path**

`Connect` requests the port; `Flash` shows a progress bar from `reportProgress` and a success/failure toast.

- [ ] **Step 4: Manual verification**

Connect the device, flash a small asset set. Expected: completes in a few seconds, device reboots and shows the new background.

- [ ] **Step 5: Commit**

```bash
git add tools/simulator/js/flash.js tools/simulator/js/app.js tools/simulator/index.html
git commit -m "feat(sim): flash assets partition over WebSerial"
```

---

### Task 15: Docs and delivery

**Files:**
- Create: `tools/simulator/README.md`
- Modify: `V2_UI.md`
- Modify: `HARDWARE.md`

- [ ] **Step 1: Write the simulator README**

Cover: what it does, browser requirements (Chrome/Edge), how to import each media type, the budget model, how flashing works, and the ASCII-path build caveat.

- [ ] **Step 2: Document the assets partition**

Add to `HARDWARE.md`: partition offset/size, container format, how to inspect a dumped `assets.bin`.

- [ ] **Step 3: Update `V2_UI.md`**

Document the theme options and that pages are now order-configurable.

- [ ] **Step 4: Verify a clean build from scratch**

Run: `Remove-Item -Recurse build; idf.py build`
Expected: PASS. Record the binary size.

- [ ] **Step 5: Commit**

```bash
git add tools/simulator/README.md V2_UI.md HARDWARE.md
git commit -m "docs: theme editor, assets partition and build caveats"
```





