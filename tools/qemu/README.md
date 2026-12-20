# ESP32-C3 QEMU boot check (`tools/qemu/`)

Real CPU-level simulation of the ELRS Helper firmware using Espressif's
`qemu-system-riscv32.exe` (`esp32c3` machine, QEMU `9.0.0`,
`esp_develop_9.0.0_20240606`). The real `build/elrshelper.elf` / `.bin` runs on
the emulated RV32IMC core: ESP-ROM, 2nd-stage bootloader and early ESP-IDF
startup execute, then the CPU spins **before `app_main`** in the first
unmodelled peripheral (APB SAR ADC). UI/display/RMT/UART init are not reached.

## Verified (2026-12-18)

| Item | Value |
|---|---|
| QEMU | `C:\esp\espressif\tools\qemu-riscv32\esp_develop_9.0.0_20240606\qemu\bin\qemu-system-riscv32.exe` (`QEMU emulator version 9.0.0 (esp_develop_9.0.0_20240606)`) |
| GDB | `C:\esp\espressif\tools\riscv32-esp-elf-gdb\14.2_20240403\riscv32-esp-elf-gdb\bin\riscv32-esp-elf-gdb.exe` (`GNU gdb (esp-gdb) 14.2_20240403`) |
| Binutils | `C:\esp\espressif\tools\riscv32-esp-elf\esp-14.2.0_20241119\riscv32-esp-elf\bin\riscv32-esp-elf-{addr2line,nm}.exe` |
| Firmware | `build/elrshelper.elf` (10,978,352 B), `build/elrshelper.bin` (1,079,888 B), `build/qemu_flash.bin` (4,194,304 B), `build/qemu_efuse.bin` (1,024 B, byte 38 = `0x0c`) |

Serial log reaches all three expected boot milestones and then stops:

```
ESP-ROM:esp32c3-api1-20210207
...
I (274) app_init: Application information:
I (274) app_init: Project name:     elrshelper
I (274) app_init: App version:      9e3453b-dirty
...
I (285) spi_flash: detected chip: gd
I (285) spi_flash: flash io: dio
W (286) eFuse: calibration efuse version does not match, set default version to 0
```

### Where the CPU actually hangs (GDB evidence)

`run_boot_check.ps1` attaches `riscv32-esp-elf-gdb` to QEMU's gdbstub and stops
QEMU via QMP before reading registers. At t = 6 s:

* `info threads`: only `Thread 1.1 (CPU#0 [running])` at PC `0x42093a14`
  (`adc_oneshot_ll_get_event`, `event_mask=1073741824` = `0x40000000` = ADC2 done).
  The FreeRTOS scheduler has not started yet, so there is no UI/bridge task to
  switch to (a single RISC-V hart always appears as one QEMU gdb thread).
* `thread apply all bt`:

```
#0  adc_oneshot_ll_get_event (event_mask=1073741824) at hal/esp32c3/include/hal/adc_ll.h:893
#1  read_cal_channel (adc_n=ADC_UNIT_2) at hal/adc_hal_common.c:136
#2  adc_hal_self_calibration (adc_n=ADC_UNIT_2, atten=ADC_ATTEN_DB_12, internal_gnd=true) at hal/adc_hal_common.c:173
#3  adc_calc_hw_calibration_code (adc_n=ADC_UNIT_2, atten=ADC_ATTEN_DB_12) at esp_hw_support/adc_share_hw_ctrl.c:85
#4  adc2_init_code_calibration () at esp_hw_support/port/esp32c3/adc2_init_cal.c:25
#5  do_global_ctors () at esp_system/startup.c:104
#6  start_cpu0_default () at esp_system/startup.c:206
#7  call_start_cpu0 () at esp_system/port/cpu_start.c:849
```

`addr2line -e build/elrshelper.elf -f -C -i 0x42093a14` confirms:

```
adc_oneshot_ll_get_event at C:/esp/esp-idf/components/hal/esp32c3/include/hal/adc_ll.h:893
read_cal_channel at C:/esp/esp-idf/components/hal/adc_hal_common.c:136
```

**Conclusion:** the hang is in a global C++/C constructor **before `app_main`**,
not in the UI task. `app_main`, `log_gate_start`, `v2_app_main`, `v2_key_init`,
`v2_ui_start`, `v2_display_init`, `v2_bridge_start` and `v2_radio_link_init`
never run; the app never reaches display init or the ADC key polling task.

### Root cause of the hang

1. `build/elrshelper.map` shows `esp-idf/esp_wifi/libesp_wifi.a(wifi_init.c.obj)`
   references `adc2_cal_include`. That pulls in the constructor
   `adc2_init_code_calibration()` (`esp_hw_support/port/esp32c3/adc2_init_cal.c:25`),
   which runs from `do_global_ctors()` before `app_main`.
2. The default eFuse image has ADC calibration version 0, so
   `adc_calc_hw_calibration_code()` logs `calibration efuse version does not
   match` and takes the self-calibration branch
   (`SOC_ADC_SELF_HW_CALI_SUPPORTED`).
3. `read_cal_channel(ADC_UNIT_2)` spins in
   `while (!adc_oneshot_ll_get_event(event))` on `APB_SARADC.int_raw.val & 0x40000000`
   (`adc2_done`, bit 30).
4. QEMU's `esp32c3` machine (`hw/riscv/esp32c3.c` at tag
   `esp-develop-9.0.0-20240606`) has **no APB SAR ADC model**. Address
   `0x60040000` is covered by the catch-all `esp32c3.iomem` region whose
   read handler returns 0, so the done bit never appears and the loop never exits.

**Second ADC blocker:** even if the constructor is bypassed, the first UI loop
calls `v2_key_poll()` -> `adc_oneshot_read(ADC1_CH2)` ->
`adc_oneshot_hal_convert()` -> the same wait on the ADC1 done bit. Unmodified
firmware therefore needs SAR ADC emulation (or a QEMU-target firmware variant).

## Reproduce

### One-command boot check (recommended)

```powershell
pwsh -NoProfile -File .\tools\qemu\run_boot_check.ps1
```

Options: `-QemuBin <exe>`, `-BuildDir <dir>`, `-LogDir <dir>`,
`-WaitSeconds 6`, `-GdbTimeoutSeconds 15`, `-NoBacktrace`.
Environment overrides: `ELRS_QEMU_BIN`, `ELRS_RISCV_BIN`, `ELRS_IDF_PYTHON`.
Exit codes: `0` = all 3 boot milestones found; `1` = milestones missing/QEMU
exited early; `2` = setup error. Logs land in `tools/qemu/logs/` (git-ignored).

What the script does:

* locates QEMU below `C:\esp\espressif\tools\qemu-riscv32` (or `ELRS_QEMU_BIN`);
* checks `build/elrshelper.elf`, `.bin`, `flash_args`;
* regenerates `build/qemu_flash.bin` with
  `python -m esptool --chip esp32c3 merge_bin --output qemu_flash.bin --fill-flash-size=4MB '@flash_args'`
  (cwd `build/`) when missing/stale, and `build/qemu_efuse.bin` from
  `QEMU_TARGETS['esp32c3'].default_efuse` (1024 B; pinned fallback = 1024 zero
  bytes with byte 38 = `0x0c`); existing images are reused;
* launches QEMU hidden with `-display none -serial file:... -monitor none`
  plus QMP and GDB on two dynamically chosen free loopback ports;
* waits `-WaitSeconds` (default 6), runs a bounded GDB batch backtrace,
  QMP `stop` + HMP `info registers`, then QMP `quit` (and force-kills on timeout
  in `finally`, so it cannot leave QEMU running);
* prints the serial tail, milestone PASS/FAIL, PC, `addr2line -f -C -i`,
  nearest `nm -n -C` symbols, GDB backtrace and QEMU stderr.

Observed output (condensed; exit code `0`):

```
[setup] Using existing C:\Users\ASUS\Desktop\elrs-helper\build\qemu_flash.bin
[setup] Using existing C:\Users\ASUS\Desktop\elrs-helper\build\qemu_efuse.bin
[qemu] C:\esp\espressif\tools\qemu-riscv32\esp_develop_9.0.0_20240606\qemu\bin\qemu-system-riscv32.exe
...
--- Serial log tail (last 12 lines) ---
  | W (286) eFuse: calibration efuse version does not match, set default version to 0
--- Boot milestones ---
  [PASS] ESP-ROM:esp32c3
  [PASS] app_init
  [PASS] Project name: elrshelper
--- CPU state ---
CPU halted at PC = 0x42093a14
addr2line (-f -C -i):
  adc_oneshot_ll_get_event at C:/esp/esp-idf/components/hal/esp32c3/include/hal/adc_ll.h:893
  read_cal_channel at C:/esp/esp-idf/components/hal/adc_hal_common.c:136
nm nearest symbol: read_cal_channel [t] at 0x420939ca (+0x4a)
nm next symbol   : adc_hal_set_controller at 0x42093a88
--- GDB backtrace (riscv32-esp-elf-gdb, target remote) ---
  #0 ... adc_oneshot_ll_get_event ... #4 adc2_init_code_calibration ... #5 do_global_ctors ...
--- QEMU stderr ---
  Adding SPI flash device
RESULT: BOOT EVIDENCE FOUND (3/3 milestones)
```

The missing-image path was tested in a temp copy of the build inputs: the
script regenerated both images (4,194,304 B and 1,024 B) with SHA-256 hashes
identical to the existing `build/qemu_flash.bin` / `build/qemu_efuse.bin` and
still exited `0`.

### Manual QEMU + GDB commands

```powershell
$qemu = 'C:\esp\espressif\tools\qemu-riscv32\esp_develop_9.0.0_20240606\qemu\bin\qemu-system-riscv32.exe'
& $qemu -M esp32c3 `
  -drive file=build/qemu_flash.bin,if=mtd,format=raw `
  -drive file=build/qemu_efuse.bin,if=none,format=raw,id=efuse `
  -global driver=nvram.esp32c3.efuse,property=drive,value=efuse `
  -global driver=timer.esp32c3.timg,property=wdt_disable,value=true `
  -nic user,model=open_eth -nographic -monitor none `
  -serial file:tools/qemu/logs/manual-serial.log -gdb tcp:127.0.0.1:1234
```

Then (after ~3 s, from another shell):

```powershell
$gdb = 'C:\esp\espressif\tools\riscv32-esp-elf-gdb\14.2_20240403\riscv32-esp-elf-gdb\bin\riscv32-esp-elf-gdb.exe'
& $gdb -q -batch -nx build\elrshelper.elf `
  -ex 'set pagination off' -ex 'set confirm off' `
  -ex 'target remote 127.0.0.1:1234' `
  -ex 'info threads' -ex 'thread apply all bt' `
  -ex 'monitor info registers' -ex 'detach'
```

`-nographic` and `-display none` both produce the same boot log and stop point.

## What QEMU `esp32c3` models vs what this firmware needs

Source inspected: Espressif QEMU tag `esp-develop-9.0.0-20240606`
(commit `abb5ce24386972e048b401f9eca10e90b8427a20`, sparse clone kept outside the
repo). `hw/riscv/esp32c3.c` instantiates: 1x ESP-RISCV CPU, SPI1 flash, UART0/1,
GPIO, interrupt matrix, cache/XTS, eFuse, clock, SHA/AES/RSA/HMAC/DS, GDMA,
TIMG0/1, systimer, RTC_CNTL, USB-Serial-JTAG, `display.esp.rgb`, OpenCores ETH.

Missing peripherals needed by the firmware:

| Firmware use | MMIO | QEMU today | Minimal model needed |
|---|---|---|---|
| ADC2 self-cal in constructor; ADC1 oneshot key poll (`v2_key.c`, channel 2, idle > 3950) | `APB_SARADC` `0x60040000` | absent; reads return 0 via `esp32c3.iomem` | Register model for `int_raw`/`int_clr`/`int_ena` (`adc2_done` bit 30, `adc1_done` bit 31), `onetime_sample`, `ctrl`/`ctrl2`/`fsm_wait`/`apb_adc_clkm_conf`/filter/threshold regs, and `apb_saradc1/2_data_status` (12-bit result). On start, set done bit and return a value (4095 = no key). Optional IRQ `ETS_APB_ADC_INTR_SOURCE`. IDF refs: `hal/esp32c3/include/hal/adc_ll.h`, `hal/adc_hal_common.c`, `soc/esp32c3/register/soc/apb_saradc_struct.h`. |
| ST7789V 240x135 LCD over 4-wire SPI2 with DMA (`v2_display.c`): SCLK=6, MOSI=5, CS=10, DC=4, RST=1, BL=3 | `SPI2` `0x60024000`; GDMA `0x6003f000` exists | SPI2 absent; GDMA model exists (channels 0-2, API `esp32c3_gdma_get_channel_periph/read_channel/write_channel`, `GDMA_SPI2 = 0`) | SPI2 master (GPSPI2) register model supporting USR/CMD transfers and GDMA TX/RX via existing GDMA helpers, IRQ `ETS_SPI2_INTR_SOURCE`; decode FIFO bytes + DC pin into ST7789V command/RAMWR state machine; render 240x135 RGB565 into a `QemuConsole` (reuse `esp_rgb.c` surface pattern) or a RAM framebuffer dump. |
| CRSF2 radio link on GPIO7 using RMT TX/RX (`v2_radio_link.c`, 416000 8N0.5 at 80 MHz RMT, 192 ticks/bit, 64-symbol blocks) | `RMT` `0x60016000` | absent | RMT register file + 192-word memory per channel, channel config, IRQ `ETS_RMT_INTR_SOURCE`. Boot stub: complete TX (dummy idle symbol + `rmt_tx_wait_all_done`) immediately and keep RX armed. Full sim: encode/decode CRSF2 frames to/from a virtual PL18 radio peer wired to GPIO7. |
| LCD control pins, SPI2/RMT/UART1 pin routing | GPIO `0x60004000`; IO_MUX/GPIO matrix inside `esp32c3.iomem` | `hw/gpio/esp32_gpio.c` is a stub: only reads `strap_mode`; all writes ignored; no matrix/pad state | GPIO + IO_MUX/GPIO matrix model (out/in select, func out/in, enables, levels) or direct pad hooks from peripheral models; at minimum outputs for DC/RST/BL/CS and routing for SCLK/MOSI, GPIO7 RMT, GPIO0 UART1. |
| CRSF module UART1 half-duplex on GPIO0, 3.75 Mbaud inverted (`halfduplex_uart.c`, `user_config.h`) | `UART1` `0x60010000` | UART0/1 exist as simple byte-FIFO chardev (`esp32c3_uart.c`), but no GPIO matrix routing, inversion or half-duplex pad contention | Existing byte pipe is enough for boot/logs (pass a second `-serial` for UART1); GPIO0 module emulation needs pad/matrix wiring or a CRSF peer on the UART1 chardev. |

Other notes: serial console is UART0 (`CONFIG_ESP_CONSOLE_UART_NUM=0`, so
`log_gate.c` reads `/dev/secondary`); `-serial` in the boot script maps only
`serial0`. Wi-Fi is enabled (`CONFIG_ESP_WIFI_ENABLED=y`) and OpenCores ETH is
available with `-nic user,model=open_eth`.

## `esp_rgb` virtual display and `screendump`

Source (`hw/display/esp_rgb.c`, `include/hw/display/esp_rgb.h` at the same tag):

* QEMU always instantiates `display.esp.rgb` on `esp32c3`; `info mtree` shows
  `display.esp.rgb` at `0x21000000-0x2100001b` and `esp32c3-rgb-vram` at
  `0x20000000-0x201d4bff` under both `-display none` and `-nographic`.
* `esp_rgb_init()` calls `graphic_console_init()` unconditionally, so the
  console exists headless. Guest protocol: 32-bit MMIO registers `RGB_VERSION`
  (0x00), `RGB_WIN_SIZE` (0x04, max 800x600), `RGB_UPDATE_FROM` (0x08),
  `RGB_UPDATE_TO` (0x0c), `RGB_UPDATE_CONTENT` (0x10, source address),
  `RGB_UPDATE_STATUS` (0x14, ENA bit triggers an update and self-clears),
  `RGB_BPP_VALUE` (0x18, 16 or 32 bpp). Pixels are DMA-copied from VRAM
  (`0x20000000`) or internal RAM into the console surface when `rgb_update` runs.
* Headless liveness tested with QMP `human-monitor-command` under `-display none`:
  `xp /8wx 0x21000000` returned `0x00000002` (version minor 2) and `0x03200258`
  (window 800x600); `pmemsave 0x20000000 4096 <file>` created a 4096-byte raw
  dump of the VRAM. So memory/register access works headless without pixman.
* **`screendump` is not available in the shipped binary.** Empirical checks:
  * `-display none` + HMP `help screendump` / `screendump ...` -> `unknown command: 'screendump'`
  * `-nographic` + HMP `screendump ...` -> same `unknown command`
  * QMP `query-commands` (205 commands) contains no `screendump`; QMP
    `screendump` -> `{"error": {"class": "CommandNotFound", ...}}`
  * `-display help` lists only `none` and `sdl`.
  Source explanation: `hmp-commands.hx` registers `screendump` inside
  `#ifdef CONFIG_PIXMAN`; Espressif's Windows CI script
  `.github/workflows/scripts/configure-win.sh` configures with
  `--without-default-features` (no pixman), and the binary has no
  `hmp_screendump`/`qmp_screendump` symbol. A pixman-enabled custom build would
  restore `screendump`; headless `-display none` still supports the console.
* The firmware does not use `esp_rgb` at all (no `esp_rgb`/framebuf register
  code in `main/`); it renders into a local 240x135 RGB565 framebuffer and pushes
  it through ST7789-over-SPI2. Even with a working `screendump`, the `esp_rgb`
  console would stay black for the unmodified firmware. With the current binary,
  the practical capture workaround is `pmemsave` over QMP/HMP of a RAM
  framebuffer region (or VRAM if a QEMU-target variant draws into `esp_rgb`).

## Building Espressif QEMU from source on this machine

Environment inventory:

* Present: `git 2.52.0`; MinGW-Builds `gcc 15.2.0` + `mingw32-make 4.4.1`
  (`C:\Tools\MinGW64\bin`); ESP-IDF bundled `cmake 3.30.2` and `ninja 1.12.1`;
  Python 3.12 + IDF Python 3.14; Git's perl; Docker CLI; WSL (only
  `docker-desktop` distro, no Linux distro); HTTPS via proxy
  `http://127.0.0.1:7897` works (GitHub clone/ls-remote succeeded).
* Missing: MSYS2 (`C:\msys64` absent), `pacman`, `make`, `meson` (Python 3.12
  has no `mesonbuild`), `clang`, glib/pixman/gcrypt/libslirp development
  packages; Docker daemon is not running.

Upstream QEMU `docs/about/build-platforms.rst` supports Windows builds via
MSYS2, and Espressif's CI (`.github/workflows/build.yml`) builds on
`windows-2022` with `msys2/setup-msys2` (`MSYSTEM=MINGW64`) and
`configure-win.sh` (`--static --without-default-features --enable-sdl
--enable-gcrypt --enable-iconv --enable-slirp`). The standalone MinGW-Builds
gcc + `mingw32-make` here lacks the MSYS2 sysroot, glib/pixman/gcrypt/slirp
headers/libraries and meson, so **compilation from source is blocked on missing
toolchain/dependencies on this machine; no build was attempted** (per the
instruction not to install MSYS2/large toolchains).

### Next implementation steps (option A: custom QEMU models)

1. **Build environment**: install MSYS2 (or use a Linux/WSL/Docker build
   container) with QEMU's Windows prerequisites (`gcc`, `pkgconf`, `glib2`,
   `pixman`, `gcrypt`, `libslirp`, `sdl2`, `meson`, `ninja`) and check out tag
   `esp-develop-9.0.0-20240606`; configure `--target-list=riscv-softmmu` with
   `--enable-pixman` added (to get `screendump`).
2. **APB SAR ADC** (`hw/misc/esp32c3_saradc.c`, add to `hw/misc/meson.build`
   under `CONFIG_RISCV_ESP32C3`, add state to `Esp32C3MachineState`, realize and
   map at `DR_REG_APB_SARADC_BASE` = `0x60040000` in `esp32c3_machine_init`).
   Implement the registers listed in the table above; return 4095 for ADC1_CH2.
   Re-run `run_boot_check.ps1`; expect the constructor to finish and `app_main`
   to run, revealing the next hang (probably SPI2).
3. **GPIO matrix/pads** (`hw/gpio/esp32_gpio.c` currently ignores all writes):
   implement GPIO OUT/EN/IN registers, IO_MUX and GPIO matrix selectors plus
   named GPIO lines, or wire devices directly to pad state; needed for LCD
   control pins and peripheral routing.
4. **SPI2 + GDMA + ST7789V**: add `hw/ssi/esp32c3_spi2.c` (register in
   `hw/ssi/meson.build` under `CONFIG_RISCV_ESP32C3`), map at
   `DR_REG_SPI2_BASE` = `0x60024000`, connect IRQ `ETS_SPI2_INTR_SOURCE`, use
   `esp32c3_gdma_get_channel_periph()/read_channel()/write_channel()` from
   `include/hw/dma/esp32c3_gdma.h` (`GDMA_SPI2 = 0`). Add an ST7789V panel
   decoder/renderer in `hw/display/` (240x135 RGB565 -> `QemuConsole` surface or
   RAM buffer); verify `v2_display_init()` and capture via `screendump`/`pmemsave`.
5. **RMT** (`hw/misc/esp32c3_rmt.c` at `DR_REG_RMT_BASE` = `0x60016000`, IRQ
   `ETS_RMT_INTR_SOURCE`): boot-complete TX/RX stub first, then a virtual CRSF2
   radio peer on GPIO7 (8N0.5, 416000 baud, 192 RMT ticks/bit).
6. **UART1 half-duplex** on GPIO0: pass a second `-serial` chardev/tcp for
   module CRSF2 traffic, and route/invert via the GPIO matrix if pad-level
   behaviour is required.

### Alternatives

* **Option B - QEMU-target firmware variant (no QEMU fork):** build a separate
  simulation config where (a) the ADC2-cal constructor is not linked (e.g. Wi-Fi
  disabled for the sim build, or provide a custom eFuse image with a valid ADC
  calibration version/init code so the constructor takes the eFuse branch), (b)
  `v2_key_poll` returns a fixed no-key value or an injectable value instead of
  calling ADC oneshot, (c) the display backend renders to the already-present
  `display.esp.rgb` MMIO/VRAM (`0x21000000` / `0x20000000`) instead of ST7789
  SPI2, optionally dumping frames via `pmemsave`, (d) RMT/radio link is replaced
  by a loopback/stub or UART1 chardev peer. This boots the existing QEMU binary
  quickly and preserves all UI/app logic, at the cost of not exercising the real
  ADC/SPI/RMT/GPIO drivers and needing host-side raw-frame conversion (no
  `screendump` in the shipped binary).
* **Option C - RV32 interpreter / emulator:** hook MMIO in a small C/Python RV32
  interpreter (or Unicorn); still requires the same SARADC/SPI2/ST7789/RMT
  models and is more work than extending QEMU; not recommended unless QEMU
  source builds remain blocked.

## Files here

* `tools/qemu/run_boot_check.ps1` - reproducible bounded boot/CPU/GDB check.
* `tools/qemu/logs/` - generated output of the last run (`serial.log`,
  `gdb-backtrace.txt`, `cpu-registers.txt`, QEMU stdout/stderr); git-ignored.
* `tools/qemu/.gitignore` - ignores `logs/`.
