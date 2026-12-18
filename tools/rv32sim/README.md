# `tools/rv32sim` — bare-metal firmware UI on a pure-JS RV32IMC CPU

Prototype of a **pure HTML/offline** route for the editor simulator: compile the
real firmware UI C sources to bare-metal **RV32IMC ELFs**, then execute the
compiled RISC-V instructions in a small, dependency-free JavaScript interpreter.
No WebAssembly, ESP32-C3 Wi-Fi/BLE, IDF scheduler or online service is involved.

Two layers are now implemented:

1. **Static snapshot ELF + demo** — proves the toolchain, ELF loading, real
   display/theme/font drawing and frame parity (`ui-monitor-200ms.elf`, `demo.html`).
2. **Interactive runtime** — `prebuilt/ui-interactive.elf` + `rv32-simulator.js`
   (`Rv32Simulator`), with the same host/UI stepping model as the wasm simulator:
   boot, virtual-time `step(targetMs)`, keys/held keys, container load/reload,
   theme/motion queries, panel readback. All parity checkpoints below match the
   committed `ui.wasm` simulator **byte-for-byte**.

## Status / evidence

**Static first frame:** all 14 translation units from `tools/sim/build.ps1`
(including `main/v2/v2_ui.c`, unmodified `tools/sim/host.c`, `panel.c`,
`partition.c`, `params_fixture.c`) build bare-metal with
`riscv32-esp-elf-gcc 14.2.0` + newlib. The 195,240-byte static ELF runs
**1,300,087 instructions** and draws the first monitor frame at `t=200 ms`:

```
panel SHA-256 (both engines): 10e960f68cefc1dbdcad675982ea2dfa102014fc033a0ca9d71638dcbc5d3591
panel pushes: 2 (init flush + first monitor frame), now=200 ms, scene=0 (SC_DEVICE), monitor=1
```

**Interactive runtime:** `prebuilt/ui-interactive.elf` (198,568 bytes,
`sha256:e72257317f749b82…`) does not auto-boot in `main()`. JS calls host/UI
exports through ELF symbols and advances virtual time with
`rv_step(deadline_ms)` (setjmp/longjmp around `sim_run()`). `test-interactive.mjs`
drives both `Rv32Simulator` and the committed `ui.wasm` through identical
scripts and asserts **0 pixel differences** at every checkpoint:

* boot, monitor telemetry ring, About, long-press CENTER → confirmation dialog
  → settings mode, quick pages, next/previous quick page;
* held joystick (`keyDown`/`keyUp`): debounce and auto-repeat change the selected
  row 6 times, release stops it; 60 sampled panels all identical to wasm;
* ELRS v3 theme container: custom palette, style byte, 200% motion speed,
  easing curve 2, mid-slide frames, settled slide, simulated confirmation
  particle transitions (uses `cosf`/`roundf`), 16 ms and 33 ms animated frames;
* container reload through guest `malloc`/`sim_load_assets`/`free`, freed-block
  poisoning (proves firmware copied the container), large container, corrupt
  container rejection;
* `sim_enable_uid(1)` 4.1 UID → binding → keypad; 5.4 s DOWN OTA hotspot flow
  with `sim_set_connected(0)` and `sim_ota_set(40,0)` progress bar;
* 1,000 repeated `step(now+5)` calls (5 s virtual) with stable guest stack.

`node tools/rv32sim/test-interactive.mjs`: **6 passed, 0 failed** (see output
below). Heavy transition steps execute 40–110M guest instructions; normal
16 ms animation frames average ~0.24M instructions (details in Performance).

Open [`demo.html`](demo.html) directly from disk (works under `file://`, no
server, no network) to see the static real frame: it embeds the interpreter and
static ELF and paints the 240×135 panel on a canvas. It shows the firmware's
monitor home page (`ELRS 2.4GHz`, RSSI/LQ/POWER/BAT, `MODEL 12 CONNECTED`), not a
mock drawn in JS. (A browser interactive page is not included; `demo.html` is
the single-frame proof.)

## Files

| Path | Purpose |
|---|---|
| `rv32.js` | Dependency-free ES module (Node + browsers): RV32I + M + C + Zicsr interpreter, CSR/trap handling, instruction budget, MMIO callbacks, ELF32 loader/symbols, `callFunction`. |
| `rv32-simulator.js` | Interactive ES module: `Rv32Simulator` (same high-level API as `tools/simulator/js/simulator.js`), `ex` compatibility object, `KEY_ADC`, `paintPanel`. Browser + Node safe, no Node-only imports. |
| `bare/start.S`, `bare/link.ld`, `bare/rv_host.c` | Tiny `_start`, RAM linker script (`0x80000000`, 8 MiB, QEMU-`virt`-style), newlib syscall glue (`_sbrk`, `_write`, `__getreent = NULL`), and three compile-time modes: static auto-run, fragment main, interactive `rv_step()`/no-auto-boot. |
| `tests/guest.S` | Self-checking RV32I/M/C/Zicsr/trap/memory guest program. |
| `tests/fragment.c` | Real `v2_display.c` + `v2_font.c` + `v2_theme.c` fragment with `snprintf`. |
| `tests/make-wasm-reference.mjs` | Regenerates the static reference panel from committed `tools/simulator/vendor/ui.wasm`. |
| `tests/reference-panel-200ms.bin` | 64,800-byte RGB565 reference frame from `ui.wasm` at `sim_boot(); sim_run(200)`. |
| `prebuilt/guest-tests.elf` | Built `guest.S` (debug-stripped, symbols kept). |
| `prebuilt/ui-fragment.elf` | Built real display/font/theme fragment + newlib. |
| `prebuilt/ui-monitor-200ms.elf` | Built full real UI + existing wasm host stubs, static boot to 200 ms. |
| `prebuilt/ui-interactive.elf` | Same 14 real firmware TUs + host stubs; interactive symbols + `rv_step`. |
| `build.mjs` | Reproducible build of all four ELFs. |
| `test.mjs` | Core interpreter + static ELF tests (`node tools/rv32sim/test.mjs`). |
| `test-interactive.mjs` | Interactive runtime + `Rv32Simulator` parity/API tests (`node tools/rv32sim/test-interactive.mjs`). |
| `bench.mjs` | Warm micro-benchmarks. |
| `make-demo.mjs` → `demo.html` | Generates the self-contained offline browser demo. |
| `package.json` | `"type": "module"` and convenience scripts. |

The editor integration copies `rv32.js` and `rv32-simulator.js` into
`tools/simulator/js/` and `ui-interactive.elf` into
`tools/simulator/vendor/ui.rv32.elf`. `tools/simulator/js/simulator.js` now
re-exports the RV32 engine as `Simulator`, and the PWA shell pre-caches the new
files (cache `elrs-theme-v4`).

## Commands

From the repository root:

```powershell
node tools/rv32sim/test.mjs              # 9 core/static tests
node tools/rv32sim/test-interactive.mjs  # 6 interactive parity/API tests (~15 s)
node tools/rv32sim/bench.mjs             # warm synthetic + firmware benchmarks
node tools/rv32sim/build.mjs             # rebuild all 4 ELFs (needs ESP GCC)
node tools/rv32sim/make-demo.mjs         # regenerate demo.html from static ELF
node tools/rv32sim/tests/make-wasm-reference.mjs   # regenerate reference panel
```

`build.mjs` locates the toolchain at
`C:/esp/espressif/tools/riscv32-esp-elf/esp-14.2.0_20241119/riscv32-esp-elf/bin`
or `RV32_GCC_BIN`; intermediate objects go to `%TEMP%/opencode/rv32sim-build`.
Prebuilt ELFs are checked in so both test scripts run offline without GCC.

## Toolchain feasibility

Compiler and flags:

```
riscv32-esp-elf-gcc.exe (crosstool-NG esp-14.2.0_20241119) 14.2.0
Flags: -march=rv32imc_zicsr_zifencei -mabi=ilp32 -mno-relax -Os
       -ffunction-sections -fdata-sections -nostartfiles
       -T tools/rv32sim/bare/link.ld -Wl,--gc-sections -lm
```

* **Critical multilib detail.** The full canonical arch string
  `rv32imc_zicsr_zifencei` is required for GCC's multilib selector to choose
  `rv32imc_zicsr_zifencei/ilp32`. With `-march=rv32imc_zicsr` GCC reported
  multilib directory `.` and linked the top-level `libm.a`, whose `roundf`/
  `cosf` use **hardware-F** instructions (`fmv.w.x`, `fadd.s`). That only
  surfaced in the interactive flow when the confirmation particle transition
  ran (the static t=200 ms frame never called libm). With `_zifencei` present,
  the soft-float multilib `libm.a`/`libgcc.a`/newlib are selected; every
  instruction executed, including transitions, is RV32IMC. (The static panel
  hash stayed identical; instruction counts moved by a few instructions because
  libc/libgcc implementations changed.)
* **Small standalone ELF/QEMU smoke test.** A `hello.c` using `snprintf` plus
  minimal `_start`/syscall stubs compiled to a 51 KB ELF in
  `%TEMP%/opencode/rv32smoke` (not checked in). QEMU loaded the ELF directly:

  ```powershell
  qemu-system-riscv32.exe -machine virt -bios none -kernel hello.elf `
      -display none -monitor none -serial stdio -no-reboot
  # -> hello RV32IMC 42 newlib      (exit code 0)
  ```

  Console is the 16550 UART at `0x10000000`; exit is the SiFive test finisher at
  `0x100000` (write `0x5555`). This validates the ELF layout, newlib, and QEMU
  `-kernel` ELF loading path.
* **Firmware dependencies.** `v2_ui.c` uses newlib `snprintf` (~190 sites),
  `malloc`/`calloc`/`free`, string routines, `math.h` (`cosf`, `roundf`, …),
  and 64-bit divide helpers. `v2_display.c` needs string/ctype plus ESP
  LCD/SPI/GPIO symbols supplied by `tools/sim/panel.c`. `v2_font.c`/`v2_theme.c`
  use the asset partition under `ESP_PLATFORM` or defaults otherwise. With
  `-mabi=ilp32` soft-float, libgcc soft-float helpers and libm are pure integer
  code; no F/D interpreter support is needed.
* **Full 14-TU build** uses the same sources, defines
  (`-DESP_PLATFORM -DV2_GOLDEN_TEST` only for `v2_display.c`) and include order
  as `tools/sim/build.ps1`. GCC 14 warns/errors on missing prototypes in
  `v2_key.c` (`xTaskGetTickCount`) and `tools/sim/host.c`
  (`v2_display_golden_fb`); `-Wno-error=implicit-function-declaration` /
  `-Wno-error=int-conversion` suffice and are ABI-safe on RV32 (int and pointer
  are both 32 bits). No firmware or `tools/sim` source was edited.
* **Newlib.** `-nostartfiles` + custom `_start`; `_sbrk` manages heap from end
  of BSS to 128 KiB below stack top. `_write` emits to optional UART MMIO at
  `0x10000000`. `rv_host.c` supplies the NULL-returning `__getreent()` the
  toolchain's linker stub used; tested `snprintf`/`calloc`/`malloc` paths work.
* **Host seam.** `tools/sim/host.c`'s `vTaskDelay()` calls `js_yield()`.
  `rv_host.c` implements `js_yield()` via `longjmp()`. The static ELF sets a
  `setjmp` in `main()`; the interactive ELF sets it inside each `rv_step()`
  call. `start.S` clears BSS, calls `main()`, and halts on `ebreak`. QEMU was
  not used for the full UI because this harness halts via `ebreak`.

Prebuilt artifacts (debug-stripped, `.symtab` kept):

| Artifact | File bytes | `.text` | `.data` | `.bss` | SHA-256 (16 hex) |
|---|---:|---:|---:|---:|---|
| `prebuilt/guest-tests.elf` | 9,116 | 3,120 | 64 | 0 | `1e2d5655158d1b8d` |
| `prebuilt/ui-fragment.elf` | 68,444 | 55,054 | 256 | 65,384 | `cb9d574ba9ea2ca8` |
| `prebuilt/ui-monitor-200ms.elf` | 195,240 | 162,362 | 280 | 174,788 | `47088fd6998d4219` |
| `prebuilt/ui-interactive.elf` | 198,568 | 163,714 | 284 | 174,828 | `e72257317f749b82` |

### Interactive ELF design

* `bare/rv_host.c` compiled with `-DRV_INTERACTIVE`:
  * `main()` just `return 0;` (no `sim_boot`). `_start` clears BSS, calls
    `main()`, and hits its startup `ebreak`; JS then calls ELF symbols directly
    through `callFunction()`.
  * `uint32_t rv_step(uint32_t deadline_ms)` arms a static `jmp_buf`, calls
    `sim_run(deadline_ms)`, and returns 0 if `sim_run` returns normally. When
    `vTaskDelay()` reaches the deadline it calls `js_yield()`, which
    `longjmp()`s back to `rv_step`'s `setjmp`; `rv_step` returns 1 to JS. The
    abandoned `v2_ui_task` frames unwind, while all UI/host state (file-scope
    statics in `v2_ui.c`, host.c fixtures, heap) persists in guest RAM. Each JS
    `callFunction()` starts from a fresh interpreter stack (`sp` at RAM top), so
    nothing leaks across steps; `sim.regs[2] == 0x807ffff0` after every return.
  * `js_yield()` only longjmps while `s_step_active`; an unexpected yield
    outside `rv_step` falls into `ebreak`, not an invalid jump.
  * `sim_theme_color_bg()` is a thin wrapper added in `rv_host.c` because
    `tools/sim/host.c` only exports `sim_color_bg()` for that colour.
* `--undefined=` retention list in `build.mjs` covers `rv_step`, `malloc`,
  `free`, every `sim_*` export, `panel_fb`, `panel_pushes`, `sim_fb`,
  `sim_set_monitor`, and `v2_display_golden_fb`. `--gc-sections` removes only
  unreachable code. `nm` on `ui-interactive.elf` shows all required symbols as
  defined (`T`).
* Existing `ui-monitor-200ms.elf` is still built from the same 14 objects with
  `-DRV_RUN_MS=200`; its hash is unchanged between rebuilds.

## Interactive API (`rv32-simulator.js`)

```js
import { Rv32Simulator, KEY_ADC } from './tools/rv32sim/rv32-simulator.js';

const sim = await Rv32Simulator.load('prebuilt/ui-interactive.elf'); // fetch URL
// or: const sim = Rv32Simulator.fromBytes(elfArrayBufferOrUint8Array);
// or: await Rv32Simulator.load(arrayBuffer) / load(responseLike)

sim.boot(containerBytes);           // optional ELRA container; defaults otherwise
sim.step(200);                      // virtual ms deadline -> rv_step(200)
sim.press('right', sim.now + 30, 120);
sim.longPress('center', sim.now + 20);
sim.keyDown('down');                // held level; sim.keyUp() releases
const px = sim.readPanel();         // fresh Uint16Array(240*135) copy
sim.pageCount;                      // firmware theme page count
sim.ex.sim_scene();                 // compatibility getters
sim.reset();                        // fresh RAM/BSS/heap/host state
```

Class methods (same shape as `tools/simulator/js/simulator.js`):

| Member | Behaviour |
|---|---|
| `static async load(urlOrBytes, opts)` | `fetch(url)` (checks `response.ok`, parses ELF from `arrayBuffer()`), or accepts `ArrayBuffer`/typed array/Response-like. |
| `static fromBytes(bytes, opts)` | Synchronous construction from ELF bytes. Options: `stepBudget` (default 250M, cap for `rv_step`), `hostBudget` (20M per host call), `ramSize` (8 MiB). |
| `step(targetMs)` | Calls guest `rv_step(trunc(targetMs))` via `callFunction`; requires clean return of value 1 (yield). Throws with `haltReason`/`haltInfo` on trap/budget; updates `now = targetMs`, `lastStepInstructions`, `totalInstructions`. |
| `boot(containerBytes?)` | `sim_boot`, `sim_clear_script`, `sim_load_params` (warning only on fixture failure), optional `loadContainer`; sets `ready=true`, `now=0`. |
| `loadContainer(bytes)` | `ex.malloc(len)` → `sim.writeBytes(ptr, bytes)` → `ex.sim_load_assets(ptr,len)` → always `ex.free(ptr)`. Throws `/rejected/` and records `lastError` if firmware rejects; returns `true` on acceptance. |
| `press(key, atMs=this.now, holdMs=120)` | Queues `sim_add_press(at,hold,KEY_ADC[key])`; throws unknown key. |
| `longPress(key, atMs=this.now)` | `press(key, atMs, 900)`. |
| `keyDown(key)` / `keyUp()` | `sim_key_down(KEY_ADC[key])` / `sim_key_up()`. |
| `readPanel()` | Copies `panel_fb()` from guest RAM as little-endian RGB565 words (240×135). |
| `get pageCount()` | `ex.sim_page_count()`. |
| `reset()` | Recreates RV32, loads the stored ELF, runs `_start` to BSS-clear/park, resets counters/clock/ready. Keeps the same `ex` object. |
| `readMemory(addr,len)` / `writeMemory(addr,bytes)` | Interpreter memory helpers (guest absolute addresses). |

State/statistics: `ex`, `sim` (raw `RV32`), `elf`, `now`, `ready`, `lastError`,
`lastStepInstructions` (instructions of the last `rv_step`, excluding JS
getters), `totalInstructions` (sum of all host calls since construction/reset),
`memory` shim (`buffer` is the raw guest RAM starting at `base = 0x80000000`,
plus `readBytes/writeBytes`).

`ex` compatibility object methods (all callable from JS; tested):

`sim_boot`, `sim_clear_script`, `sim_load_params`, `sim_params_loaded`,
`sim_load_assets(ptr,len)`, `sim_set_connected`, `sim_enable_uid`,
`sim_ota_set(pct,done)`, `sim_add_press(at,hold,adc)`, `sim_key_down(adc)`,
`sim_key_up()`, `sim_run(ms)`, `sim_now()`, `panel_fb()`, `sim_fb()`,
`sim_scene()`, `sim_quick_page()`, `sim_quick_row()`, `sim_slide_active()`,
`sim_monitor_mode()`, `sim_ui_style()`, `sim_theme_color_bg/panel/accent/alert/text/text_dim()`,
`sim_theme_anim_speed/curve()`, `sim_page_count()`, `sim_page_at(i)`,
plus `malloc`, `free`, `sim_color_bg` (host.c's original spelling),
`panel_pushes`, and `memory`.

Important differences from the wasm `ex`:

* `ex.sim_run(ms)` is routed through `rv_step(ms)` (so `js_yield` is armed and
  `simulator.now` stays in sync). It returns normally after the yield, as
  `Simulator.step()` does; it does not throw a wasm `Budget`.
* Signed `int` getters are returned signed (matching wasm i32 JS results);
  pointer getters (`malloc`, `panel_fb`, `sim_fb`) return unsigned 32-bit guest
  addresses (≥ `0x80000000`), not offsets into a WebAssembly linear memory.
* `ex.memory.buffer` is the raw guest RAM `ArrayBuffer` starting at guest
  address `0x80000000`; wasm-style `new Uint8Array(ex.memory.buffer, ptr, len)`
  with absolute pointers is **not** valid. Use `sim.readMemory/writeMemory`
  (or `ex.memory.readBytes/writeBytes`). `readPanel()`/`loadContainer()` already
  encapsulate this. `__stack_pointer` is not exported as a wasm global.

`KEY_ADC` matches the wasm module: `center 1615, up 2330, left 2540, right 3325,
down 3820, none 4095`. `paintPanel(canvas, pixels)` is exported with the same
RGB565→RGBA canvas behaviour.

## Editor preview integration (applied)

The shipped editor now runs this engine as its main preview:

* `tools/simulator/js/simulator.js` is a compatibility wrapper exporting
  `Rv32Simulator as Simulator`, `KEY_ADC` and `paintPanel` from
  `tools/simulator/js/rv32-simulator.js` (with `js/rv32.js` beside it).
* `tools/simulator/js/app.js` loads `vendor/ui.rv32.elf` instead of
  `vendor/ui.wasm` in `initSimulator()` and `scheduleSimulatorReboot()`.
* `tools/simulator/sw.js` pre-caches the two JS modules and the ELF, with
  `CACHE_NAME = 'elrs-theme-v4'`. `vendor/ui.wasm` remains for the legacy
  byte-parity tests in `tools/sim/test/`.

The existing editor API is unchanged: `sim.boot(model.buildContainer())`,
`sim.step(...)`, `sim.press/longPress/keyDown/keyUp`, `sim.readPanel()`,
`sim.pageCount`, `sim.now`, `sim.ex.sim_*`, and `paintPanel`.

### Responsiveness note for integration

`step(targetMs)` runs synchronously until virtual time reaches `targetMs`.
Normal 16 ms preview ticks are cheap (~10k–250k instructions), but the editor's
existing single-call transitions can be large:

* `enterSettingsMode()` in `app.js` calls `step(now+20+900+700)` then
  `step(now+20+120+700)`: about 40–66M guest instructions each once particle
  transitions start (~0.5–0.9 s warm on this host, more on slower devices).
* The OTA 5.4 s DOWN hold is ~110M guest instructions (~1.4 s in Node here).
* The boot-to-settings sequence in `renderSimulator()` totals ~7–9M instructions.

If that blocks the editor's frame loop, split these jumps into smaller absolute
deadlines (e.g. advance `step(now + 50)` repeatedly; each call yields at its
deadline and paints/diff-checks between chunks) or move stepping into a Web
Worker. Correctness is identical because virtual time and UI state persist
across `rv_step` calls.

## Test evidence

### Core + static firmware: `node tools/rv32sim/test.mjs`

```
ok 1 - RVC immediate/expansion matrix (offsets verified against GNU as) (20 addi16sp, 4 addi4spn, 16 load/store encodings checked)
ok 2 - bare-metal guest.S ISA + M + RVC + Zicsr/trap self-tests (run_base_tests=277 instr, run_compressed_tests=228 instr, run_trap_test=52 instr)
ok 3 - RV32M randomized/edge fuzz against BigInt reference (8 ops) (2312 ops over 289 operand pairs (incl. div-by-zero and INT_MIN/-1))
ok 4 - handcrafted RV32 program, memory, budget/resume, ebreak (budget, resume, ebreak, unaligned/stack memory)
ok 5 - MMIO callbacks, access faults, fetch faults, illegal instructions
ok 6 - mtvec/ecall/mret CSR path and read-only CSR write trapping
ok 7 - ELF parser rejects invalid inputs and extracts symbols
ok 8 - real firmware UI fragment renders expected bytes through the CPU (225622 instr, 10.8 ms (20.8 MIPS), sha256:bd4f32658fe7)
ok 9 - full UI boots and draws monitor frame at t=200ms, byte-identical to ui.wasm (1300087 instr, 36.0 ms (36.1 MIPS), sha256:10e960f68cef == wasm reference, pushes:2)

9 passed, 0 failed
```

* **Fragment (`ui-fragment.elf`):** 225,622 instructions, halts at `ebreak`.
  Pixel checks: `(0,0)=0x0000`, `(20,15)=0xfb03`, `(5,5)=0xef7e`,
  `(6,6)=0x0000`, `(124,44)=0xef7e`, `(200,100)=0x1234`, `(229,119)=0x1234`,
  `(230,119)=0x0000`. Exact histogram: `0x0000:28759`, `0xfb03:1677`,
  `0xef7e:960`, `0x1234:600`, `0x8411:404` (dim text from
  `snprintf("RV32IMC %dx%d",240,135)`). SHA-256 `bd4f32658fe72130c0be7df8e4efd8880f766bb363b74366a13f0b664ce40af7`.
  `v2_display_text_width("RV32IMC 240x135", 1) == 178`.
* **Full UI (`ui-monitor-200ms.elf`):** 1,300,087 instructions (250k budgets),
  `sim_now()=200`, `panel_pushes()=2`, `scene=0`, `monitor_mode=1`, no UART
  output, `panel_fb == sim_fb == tests/reference-panel-200ms.bin`. Histogram:
  `0x0000:17221`, `0xef7e:11488`, `0xfb03:3249`, `0x8411:442`. SHA-256
  `10e960f68cefc1dbdcad675982ea2dfa102014fc033a0ca9d71638dcbc5d3591`.

### Interactive runtime: `node tools/rv32sim/test-interactive.mjs`

```
ok 1 - API surface, load paths, default boot frame, ex getters, reset (147 ms)
       boot+200 step 45.4 ms, 663449 instr (14.6 MIPS)
ok 2 - monitor navigation, long-press settings, quick pages and key hold match wasm byte-for-byte (5127 ms)
       87 steps, quick pages 2->1, hold changed row 6x; rv step time 4896 ms, max 65,981,632 instr/step, avg 4,314,271
ok 3 - v3 theme container, motion/colour queries, 16/33ms frame parity, reload and low-level ex APIs (2727 ms)
       16ms frames: 4 unique, avg 242,275 instr/frame; 33ms frames: 5 unique, avg 646,411 instr/frame
ok 4 - sim_enable_uid opens the 4.1 UID/keypad path, matching wasm (3311 ms)
       UID flow reached KEYPAD (scene 4); rv step time 3142 ms
ok 5 - sim_set_connected and sim_ota_set drive the OTA hotspot flow, matching wasm (3295 ms)
       OTA flow reached scene 11, progress bar changed; rv step time 3022 ms
ok 6 - 1000 repeated 5ms steps (5s virtual) resume cleanly with stable stack, matching wasm (585 ms)
       1000 steps / 5s virtual, 33,196,393 instr in 457 ms (72.6 M instr/s), per step min 347 avg 33196 max 684016, sp stable 0x807ffff0

6 passed, 0 failed in 15.2 s
```

Timings are one representative run; they vary with JIT state and machine load.
The test's wasm driver restores `__stack_pointer` exactly like
`tools/simulator/js/simulator.js`; `Rv32Simulator` gets the equivalent effect
from `callFunction()`'s fresh stack per call and `rv_step`'s `setjmp`/`longjmp`.

What the interactive tests cover beyond the printed lines:

* **Test 1:** required `ex.*` methods exist; `load(ArrayBuffer)`,
  `load(URL)` via stubbed fetch, `load(Response-like)` and HTTP 404 error;
  boot stock palette/page table/params; `sim_clear_script` cancels a queued
  RIGHT; `ex.sim_run(200)` reproduces the 200 ms reference SHA; unknown keys
  throw; bad `step` targets throw; `panel_fb`/`sim_fb` readback equals the
  panel; `readPanel` returns a copy; `reset()` clears state and can boot/step
  again; rejected container sets `lastError` without changing `pageCount`.
* **Test 2:** monitor ring (`TLM_LINK=16`, `TLM_BAT=17`), Left back, About=22,
  Down close, long CENTER → `MODE_CONFIRM=15`, CENTER → `monitor_mode=0`,
  quick pages `2→1`, `sim_slide_active()==0` when settled, `sim_fb ==
  panel_fb`, 60 held-key samples; **every checkpoint panelDiff == 0 vs wasm**.
* **Test 3:** v3 getters/colors/speed/curve/style/page_at, editor's exact
  `longPress`/`step` timings, ELRS motion slide samples (some `slide_active==1`,
  settled scene 2), 16 ms ×8 and 33 ms ×5 animated frames with multiple unique
  hashes all matching wasm, low-level `ex.malloc`/`writeMemory`/
  `sim_load_assets`/`free`, reload to speed 100/curve 1/style classic/pages 3,
  same-size freed-block poisoning, a >24 KB image container, and corrupt
  container rejection (all continuation panels match wasm).
* **Test 4:** `sim_enable_uid(1)`, binding page scene 3, RIGHT to UID row,
  CENTER → KEYPAD scene 4; all panels match wasm.
* **Test 5:** `sim_set_connected(0)` visibly changes monitor home; 5.4 s DOWN
  opens `MODE_CONFIRM=15`, CENTER opens `OTA_WIFI=11`; `sim_ota_set(40,0)` makes
  a visible upload change (>20 px) matching wasm; `sim_ota_set(-1,0)` and OK
  CLOSE return to monitor home scene 0; all panels match wasm.
* **Test 6:** 1,000 `step(now+5)` calls (1000 `js_yield` unwinds / resume via
  `rv_step`), guest `sp` equals `0x807ffff0` after every call, periodic panels
  and final state match wasm.

## Performance

`node tools/rv32sim/bench.mjs` on this host (Intel Core Ultra 9 275HX, Node
25.2.1, median of 5 timed runs after one warmup; timings fluctuate ~10–20%):

```
node v25.2.1 on Intel(R) Core(TM) Ultra 9 275HX/x64
synthetic loop (RV32I):           25,000,000 instr in 321.4 ms = 77.8 M instr/s
firmware fragment (run+render):   225,622 instr in 6.6 ms = 33.9 M instr/s
full UI boot+frame (real 14 TUs): 1,300,087 instr in 17.8 ms = 72.9 M instr/s
```

Interactive observations from `test-interactive.mjs` (same host, one process):

* **Boot + first 200 ms step:** `step(200)` alone is **663,449 instructions**
  (after `sim_boot()`'s ~0.46M); cold step measured **34–48 ms** (13–19M instr/s)
  while V8 warms. Warmed whole-run rates in the long tests are ~50–75M instr/s.
* **Animated 16 ms frames** on the ELRS v3 quick page: avg **242,275
  instructions/frame** (range roughly 0.1–0.7M). **33 ms frames:** avg
  **646,411 instructions/frame**.
* **Heavy transitions:** 40–66M guest instructions for the settings
  confirmation flow (particle transitions + full redraws), max **65,981,632**
  in one `step` in test 2; OTA 5.4 s hold reached ~110M (test 5 total ~3.2 s
  RV32 step time for all OTA steps). Warm single-step time is ~0.5–1.4 s on
  this host.
* **Steady 5 ms loop:** 1,000 steps / 5 s virtual = **33,196,393 instructions
  in ~0.45–0.51 s** (65–74M instr/s), per-step min 347, avg 33,196, max 684,016
  (monitor frame draws), stack stable every call.
* **Static browser demo:** headless Edge on this machine measured
  `1,300,087 instructions in 48.4 ms (26.9 M instr/s)` for boot+frame when
  opening the rebuilt `demo.html` via `file://` (cold page/JIT). Mobile/browser
  performance for interactive transitions has not been measured yet.

## Remaining work / integration notes

1. **Editor + PWA wiring (done):** `tools/simulator` now loads
   `vendor/ui.rv32.elf` via the RV32 engine; the PWA cache is `elrs-theme-v4`.
   The wasm artifact stays only for legacy parity tests.
2. **Keep it responsive:** long synchronous transitions block the main thread
   for ~0.5–1.4 s on this machine (more on mobile). Chunk big virtual-time jumps
   in `app.js` (multiple smaller `step` deadlines) or move `Rv32Simulator` to a
   Web Worker; optionally paint between chunks. The runtime itself always
   preserves virtual time/state across calls.
3. **Coverage migration:** `test-interactive.mjs` covers the main
   editor/theme/input/OTA/UID flows with byte-identical wasm panels. The old
   wasm-specific tests under `tools/sim/test/` still poke
   `ex.__stack_pointer.value` and `ex.memory.buffer` directly; an adapter or
   port of those raw-host assertions is needed if they should run against
   `Rv32Simulator` too (simulator-level behavior is already covered).
4. **Keep prebuilts fresh:** rebuild `ui-interactive.elf` (and static ELFs when
   needed) whenever `main/v2/*` or `main/crsf_params.c` changes; run both test
   suites. Consider adding a CI check that rebuilds and compares hashes/panels.
5. **Assets/memory:** 8 MiB RAM leaves ~7.7 MiB heap; tested a >24 KB image
   container and theme containers, not the largest real editor pack/animations.
   If future packs grow, increase `ramSize` and linker `LENGTH` together.
6. **Measure on target devices:** current numbers are desktop Node/Edge on one
   machine; check mobile browsers and real animation frame budgets before
   removing the wasm fallback.

## Known limitations / honest notes

* **Interactive ELF is driven via legacy host exports, not a new event bus.**
  There is no threaded/async stepping: each `step()` is a synchronous JS call
  that may execute tens of millions of guest instructions. Interrupts, Flash
  wait states and real-time scheduling are not modelled.
* **No ESP32-C3 hardware emulation.** No Wi-Fi/BLE/802.15.4, RMT, SPI, flash,
  NVS flash, interrupts, timers, TRNG, eFuse or IDF scheduler. The firmware runs
  single-threaded in M-mode through existing `tools/sim` shims; CRSF/OTA/host
  data come from deterministic host fixtures. That is sufficient to execute the
  compiled UI state machine and rendering.
* **ISA subset.** RV32I, M, C, Zicsr/Zifencei subset only; no F/D (soft-float
  libm/libgcc integer code works and matched wasm through `cosf`/`roundf`
  transition frames), A, V, B, or privileged U/S modes, PMP, MMU, interrupt
  controller, vectored `mtvec` or timer interrupts. `mret` handles only simple
  MIE/MPIE/MPP state.
* **Timing/CSR approximations.** `cycle`/`time`/`instret` advance once per
  instruction (not a real-time cycle model); `mcycle`/`minstret` writes are
  ignored; `wfi` is a no-op; unaligned loads/stores are emulated instead of
  trapped; MMIO is synchronous.
* **Newlib scope.** `snprintf`, `malloc`, `calloc`, `free` and the no-argument
  `__getreent` path are exercised; arbitrary stdio (`FILE*`, `fopen`, `printf`
  edge cases) and exit paths are not. No long-running heap fragmentation stress
  beyond reload/poison/large-container tests.
* **Memory layout is QEMU-like, not ESP32-C3.** Linked/loaded at `0x80000000`,
  8 MiB; real ESP32-C3 SRAM/cache and `0x3FC...` addresses are not reproduced.
* **ELF assumptions.** Static non-PIE ELF32 LE RISC-V, one RAM region, `p_paddr`
  loading; constructors are not run. `callFunction()` uses a sentinel fetch
  fault and needs `mtvec==0` at return. `rv_step` is not re-entrant.
* **Raw `ex` differences.** `ex.sim_run` returns normally (no wasm `Budget`
  throw); pointers are absolute guest addresses; `ex.memory.buffer` is not a
  wasm-style linear-memory base; `__stack_pointer` is not a wasm global. The
  `Rv32Simulator` class and high-level `ex.sim_*` surface are compatible.
* **Compiler sensitivity.** Prebuilt hashes and pinned instruction counts are
  tied to GCC 14.2.0 with the flags above; a substantially different toolchain
  can change counts/code layout. The panel parity checks are the semantic gate.
* **Browser demo is static.** `demo.html` shows the real static t=200 ms frame;
  an interactive browser page/demo is not included, though `rv32-simulator.js`
  is browser-safe and uses only `fetch`/standard JS.
* **Single-threaded UI tests** cover the committed firmware as of this build;
  theme/font/image edge cases beyond those listed, and all pages/animations,
  are not exhaustively parity-tested.
