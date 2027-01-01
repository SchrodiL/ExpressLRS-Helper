# ELRS Helper

**English** | [中文](#中文)

> **🔗 在线工具 · Online tools**
>
> - 🌐 **主题编辑器 / Theme editor (PWA)** — <https://schrodil.github.io/ExpressLRS-Helper/>
> - ⚡ **固件烧写器 / Firmware flasher** — <https://schrodil.github.io/ExpressLRS-Helper/flash.html>
> - 📦 **下载固件 · 制板 · 3D 打印 / Firmware, PCB, 3D print** — <https://github.com/SchrodiL/ExpressLRS-Helper/releases/latest>
> - 📱 **下载 Android APP / Android app** — <https://github.com/SchrodiL/ELRS-Helper-App/releases/latest>
> - 💬 **QQ 群 / QQ group** — <https://qm.qq.com/q/LIcQjd0Ec>

## English

ELRS Helper is an ESP32-C3 bridge board that sits inline between a FlySky PL18U / ST16 radio's CRSF2 port and an ExpressLRS or TBS Crossfire TX module (both auto-detected). It forwards RC channels and telemetry transparently and adds a 240×135 colour screen for live link monitoring, on-board module settings and WiFi firmware updates. An Android app (BLE) and browser tools (theme editor and firmware flasher) complete the kit.

### Highlights

- **Transparent CRSF2 ↔ module bridge** — radio side CRSF2 (416000 baud, 8N0.5, GPIO7) to the module bay on GPIO0, where ELRS (3.75 Mbaud, inverted) and TBS Crossfire (400 kbaud, either polarity) are probed at boot; telemetry returns to the radio.
- **Live monitor** — module and firmware, RSSI, LQ, TX power (mW), battery, model ID and ELRS state, plus six telemetry pages: link stats, battery, 16 channels (bars / values), GPS, attitude & flight mode, monitor counters.
- **On-board settings host** — long-press CENTER to enter; ELRS adds quick settings, three profile slots, MODEL ID / MATCH, BIND and binding phrase (4.1+), while TBS opens the shared parameter tree with a long press of UP. RC forwarding keeps running.
- **WiFi OTA** — hold DOWN for 5 s on the home page, confirm, then upload firmware at `http://10.0.0.1` (hotspot `ELRS-HELPER`).
- **Android app** — BLE telemetry, voice alerts, Betaflight / INAV flight-mode announcements, full parameter editor, theme editor, update checks and built-in WiFi OTA.
- **Theme editor & browser flasher** — restyle the UI (backgrounds, GIF animations, fonts, page order) and flash firmware over USB without ESP-IDF.

### Hardware

- ESP32-C3 (ESPC3-12-N4, 4 MB flash), ST7789V 240×135 SPI LCD, 5-way ADC key, USB-Serial-JTAG on GPIO18 (D−) / GPIO19 (D+).
- Power: radio module bay (measured 5.7 V, on-board 3.3 V LDO) or external 5.7 V. **Never connect USB 5 V and radio-bay power at the same time.**
- USB flashing needs only D− (white → DN), D+ (green → DP) and GND (black); leave the red USB 5 V wire off.
- IO9 is a boot-strapping pin and stays unconnected.
- Pinout, power and display details: [HARDWARE.md](HARDWARE.md). PCB Gerber and 3D-print STL files: [v1.0.0 release](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.0).

### Download and flash

| Release asset | Release | Use |
|---|---|---|
| `elrshelper-v1.0.1.bin` | [v1.0.1](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.1) | Firmware app image for OTA (app or `http://10.0.0.1`) |
| `elrshelper-v1.0.1-full.bin` | [v1.0.1](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.1) | 4 MB full image for a blank chip (first USB flash) |
| `ELRS-Helper-1.0.0.apk` | [ELRS-Helper-App v1.0.0](https://github.com/SchrodiL/ELRS-Helper-App/releases/tag/v1.0.0) | Android app (Android 8.0+) |
| `ELRS-Helper-V1.0-PCB-Gerber.zip` | [v1.0.0](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.0) | PCB fabrication files |
| `ELRS-Helper-V1.0-3D-Print.zip` | [v1.0.0](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.0) | Enclosure STL files |

The Android app is developed and released from its own repository: [SchrodiL/ELRS-Helper-App](https://github.com/SchrodiL/ELRS-Helper-App).

**First flash: no IO9 grounding needed.** The board is programmed through the ESP32-C3's built-in USB-Serial-JTAG. esptool, `idf.py flash` and the browser flasher reset the chip into download mode automatically, so a blank board can be flashed straight away — leave IO9 unconnected. Manual download mode is only needed if GPIO18/19 were repurposed or the chip does not enumerate; this firmware never repurposes those pins (they stay the USB-Serial-JTAG console).

1. **Browser flasher (no tools)** — desktop Chrome or Edge → <https://schrodil.github.io/ExpressLRS-Helper/flash.html>; writes the firmware and keeps themes and settings. Steps: *User guide → 3. Web → Firmware flasher*.
2. **Full image, blank chip** — download `elrshelper-v1.0.1-full.bin` and write it with esptool:

   ```bash
   python -m esptool --chip esp32c3 -p COMx write-flash 0x0 elrshelper-v1.0.1-full.bin
   ```

3. **From source** (ESP-IDF v6.0):

   ```bash
   idf.py build
   idf.py -p COMx flash
   ```

4. **OTA** — upload `elrshelper-v1.0.1.bin` (or `build/elrshelper.bin`) on the board's WiFi OTA page or through the Android app; only the app image is replaced. Steps: *User guide → 1. Module → Firmware update (WiFi OTA)*.

> **Upgrading from v1.0.0:** the v1.0.0 firmware treats the normal end of an OTA upload as a truncated transfer and answers `update failed` after every upload (fixed in v1.0.1). Do the first upgrade over USB — browser flasher (1), full image (2) or `idf.py -p COMx flash` (3); WiFi OTA works again once v1.0.1 is running.

> OTA never rewrites the partition table. If a board was upgraded only through OTA from an older layout, do one full USB flash (methods 1–3) so the `assets` theme partition exists.

### User guide

#### 1. Module (on-board screen and 5-way key)

**Setup** — seat the board in the radio module bay (it is powered from the bay). On a supported radio (FlySky PL18U or ST16) enable **External RF** and select **CRSF2**. The board boots straight into forwarding / monitor mode; with no module attached the home page shows `NO MODULE`.

**Monitor mode**
- **LEFT / RIGHT** step through the device home page and six telemetry pages: `LINK STATS`, `BATTERY`, `CHANNELS`, `GPS`, `ATTITUDE`, `MONITOR` (the ring wraps around). Long-press LEFT or RIGHT to jump back to the home page.
- The home page shows module name, RSSI, LQ, TX power (mW), battery, MODEL ID and ELRS state (`ARMED` / `MISMATCH` / `CONNECTED` / `UNCONNECTED`).
- **UP** opens the About page (GitHub and QQ group QR codes); **DOWN** returns.
- On `CHANNELS`, short-press **CENTER** toggles the 16-channel bar / numeric view.

**Settings mode**
- Long-press **CENTER** on any monitor page, then choose `CONFIRM` on the `ENTERING SETUP` page (UP/DOWN selects, CENTER accepts, LEFT cancels). RC forwarding keeps running; configuration frames are only inserted between forwarded frames.
- Device home: LEFT / RIGHT cycle the quick-setting pages — `RF MODE`, `RF POWER`, `RF LINK`, `VTX`, `WIFI/BLE`, `BACKPACK` (pages the module does not offer are skipped); **UP** opens `PROFILE`, **DOWN** opens `BINDING`, **CENTER** opens `MODEL`.
- Quick pages: UP/DOWN selects a row; CENTER edits a value or runs a command; LEFT/RIGHT changes the value; CENTER saves. Long-press LEFT/RIGHT (when not editing) returns to device home. A `WIFI/BLE` command opens a locked status page; press CENTER there to stop it.
- `MODEL`: MODEL ID (0–63) and MATCH. `PROFILE`: three slots — SAVE / OVERWRITE / APPLY. `BINDING`: run BIND, or SET BINDING PHRASE (ELRS 4.1+, 6-digit keypad).
- Long-press CENTER again and confirm `EXITING SETUP` to return to monitor mode.

**Firmware update (WiFi OTA)**
1. On the monitor home page hold **DOWN** for 5 s and confirm `ENTER OTA UPDATE`.
2. Join WiFi `ELRS-HELPER` (password `elrshelper`) from a phone or PC and open <http://10.0.0.1>.
3. Choose the app image (`elrshelper-v1.0.1.bin` or `build/elrshelper.bin`) and click **Upload & update**; the board restarts when the update is complete.
- The hotspot switches BLE off while it is active. Press CENTER on the OTA page while idle to close the hotspot (it also closes when the module connects again).

**Logs (optional)** — the USB-Serial-JTAG console is silent by default. Send `read` + Enter on the COM port to enable logs; send `stop` + Enter or unplug USB to disable them.

#### 2. Android app

**Install** — download `ELRS-Helper-1.0.0.apk` from the [ELRS-Helper-App v1.0.0 release](https://github.com/SchrodiL/ELRS-Helper-App/releases/tag/v1.0.0) and install it (Android 8.0 or newer; allow installation from unknown sources).

**Connect and pair**
1. On first launch grant the permission the app asks for (Android 12+: Nearby devices; Android 8–11: location, with precise location required on Android 10/11) and turn Bluetooth on.
2. The app scans for 12 s for `ELRS-Helper-XXXX` devices and connects automatically to the strongest one, or pick a device and tap 连接.
3. On the first connection choose 配对 or 只读连接. Pairing shows the same 6-digit code on the phone and on the module screen; confirm it on the module with UP/DOWN + CENTER (LEFT cancels) — nothing needs to be tapped on the phone.
4. The token is stored, so later connections pair automatically (one module remembers up to 8 phones). 只读连接 can only view telemetry. 取消配对 removes the token; 连接管理 renames the module's BLE name and lists or deletes paired phones (全部删除 also needs confirmation on the module screen).

**Telemetry and alerts** — the 实时遥测 card shows link (RSSI, LQ, SNR, RF mode, TX power in mW), ELRS state, battery (voltage, current, %, cells, per-cell), GPS, attitude / flight mode and 16 channels; data older than 2 s becomes `--`. The speaker button mutes voice alerts; 阈值 sets low LQ (default 70 %), low RSSI (−90 dBm), low and critical cell voltage (3.70 V / 3.50 V) and whether an alert is spoken once (1–10 times) or repeated (every 1–120 s). Alerts cover module lost, telemetry lost, link lost, GPS lost, low RSSI, low LQ, low battery and critical battery.

**Flight-mode announcements (通道功能播报)** — tap 读取 FC 功能 to read Betaflight / INAV flight modes through MSP-over-CRSF (the FC needs MSP over telemetry and CRSF output). Each mode shows its AUX channel and 900–2100 µs range (drag the ends to adjust in 25 µs steps); choose voice or vibration, a count/duration preset and "mode only" or "mode on/off".

**Configure the module (参数配置)** — tap 进入配置模式 to load the module's full CRSF parameter tree (RC forwarding and telemetry keep running). Edit options, numbers, floats and text, run commands, toggle Model Match, change MODEL ID (0–63), set the Binding Phrase (ELRS 4.1+; the module restarts briefly), save or apply the three profile slots, or tap 重载参数 to reload. 退出配置模式 (or disconnecting) ends the session.

**Theme editor (主题编辑器)** — the browser editor embedded in the app: import backgrounds, GIFs and fonts, preview with the five on-screen keys, reorder quick pages and export `assets.bin` (up to 640 KB). It cannot flash; use the web / PWA editor or the firmware flasher for that.

**Software settings (软件设置)** — dark / light theme, voice volume, version check for the app and the connected module (manual, plus automatic on start / on connect, using `update.json`) and About links. An update dialog offers 「更新」 (opens the project GitHub page) and 「去更新」 (opens the built-in WiFi OTA): when a module firmware update is found, 「去更新」 downloads and verifies the firmware first, then walks you through holding DOWN for 5 s to start the board's hotspot, joining `ELRS-HELPER` (password `elrshelper`) and tapping 上传更新.

**Notes** — the app runs in the foreground only (alerts stop if Android suspends it), one phone per module at a time, portrait layout, Chinese-only interface, and a dropped connection is retried up to 3 times.

#### 3. Web

**Theme editor / PWA** — <https://schrodil.github.io/ExpressLRS-Helper/> (desktop Chrome or Edge; click **Install** to install it as an offline app; the page has a 中文 / EN switch).

1. Import a background (PNG/JPEG, resized to 240×135), an optional GIF animation (up to 64 frames) and / or a font (TTF/OTF, baked to a 7 px bitmap), or start from a preset (ELRS Light, Classic Dark, Top Gun, Night Ops, Amber CRT, Mono Paper).
2. Pick the page to edit and drag the six quick-page thumbnails (or use ▲ / ▼) to change their order; row order is fixed by the firmware.
3. Preview with the on-screen Up / Left / Select / Right / Down buttons, or arrow keys + Enter (hold Shift for a long press). Thumbnails are rendered by the real firmware runtime, so they match the device; an imported font only shows on the device.
4. Keep the Storage bar under 640 KB. **Export** downloads `assets.bin`; **Flash** writes the assets partition (`0x360000`) over USB WebSerial, leaving firmware and settings untouched, then reboots the board.
- **Flash** requires desktop Chrome/Edge over https or localhost and firmware with the current partition table (otherwise do one full USB flash first). Fonts cover ASCII only; page layout and parameter names cannot be changed.

**Firmware flasher** — <https://schrodil.github.io/ExpressLRS-Helper/flash.html> (desktop Chrome or Edge).

1. Connect the board with a USB data cable (D− → DN, D+ → DP, GND; no IO9 grounding needed).
2. Click **Install firmware** and select the serial port.
3. Keep the cable connected until the board restarts.

The flasher verifies and writes the bootloader (`0x0`), partition table (`0x8000`), OTA data (`0xf000`) and app (`0x20000`) built from the current `main`; theme assets and saved settings stay in place, and chips outside the ESP32-C3 family (ESP32-C3 / ESP8685 / ESP8686) are rejected. Once installed as the PWA, the flasher also works offline.

**Board OTA page** — while the board is in OTA mode, <http://10.0.0.1> serves a small upload page (see *Module → Firmware update*). The Android app's update check reads `update.json` from the project's GitHub Pages site: <https://schrodil.github.io/ExpressLRS-Helper/update.json>.

### Build from source

- **Firmware** — ESP-IDF v6.0: `idf.py build`, `idf.py -p COMx flash`. `idf.py menuconfig` → **ELRS Helper → Supported TX module families** selects ExpressLRS only, TBS Crossfire only, or both (default); `sdkconfig.elrs.defaults` and `sdkconfig.tbs.defaults` are one-line variants. Details in [HARDWARE.md](HARDWARE.md).
- **Android** — source in [ELRS-Helper-App](https://github.com/SchrodiL/ELRS-Helper-App): JDK 17 and Android SDK 35, `git submodule update --init`, then `./gradlew assembleDebug` (Windows: `gradlew.bat`) → `app/build/outputs/apk/debug/app-debug.apk`. Details in the [app README](https://github.com/SchrodiL/ELRS-Helper-App#readme).
- **Web** — after `idf.py build`, run `node tools/flasher/pack-firmware.mjs`, serve `tools/simulator` (for example `python -m http.server 8000`) and open <http://localhost:8000>. Details in [tools/simulator/README.md](tools/simulator/README.md).

### Documentation

- [HARDWARE.md](HARDWARE.md) — pinout, power, display and flashing notes
- [UI.md](UI.md) — screens and key gestures
- [CRSF2.md](CRSF2.md) — CRSF2 / PL18U protocol notes
- [docs/ble-protocol.md](docs/ble-protocol.md) — BLE GATT protocol v1
- [ELRS-Helper-App README](https://github.com/SchrodiL/ELRS-Helper-App#readme) — app behaviour and architecture
- [tools/simulator/README.md](tools/simulator/README.md) — theme format and editor internals

### Community

- GitHub: <https://github.com/SchrodiL/ExpressLRS-Helper>
- QQ group: <https://qm.qq.com/q/LIcQjd0Ec>

## 中文

[English](#english) | **中文**

ELRS Helper 是一套 ESP32-C3 转发板方案，串接在 FlySky PL18U / ST16 遥控器的 CRSF2 接口与 ExpressLRS 或 TBS Crossfire 高频头之间（两者自动识别）。它透明转发遥控通道与回传遥测，并通过一块 240×135 彩屏提供实时链路监视、板载模块设置和 WiFi 固件更新；配套 Android APP（BLE）与网页工具（主题编辑器、浏览器烧写器）组成完整套件。

### 特性

- **透明 CRSF2 ↔ 模块转发**：遥控器侧 CRSF2（416000 baud、8N0.5、GPIO7）↔ 高频头模块仓（GPIO0：ELRS 3.75 Mbaud 反相，TBS Crossfire 400 kbaud 两种极性，上电自动探测），回传帧返回遥控器。
- **实时监视**：模块与固件版本、RSSI、LQ、发射功率（mW）、电池、MODEL ID 与 ELRS 状态，以及六个遥测页：链路统计、电池、16 通道（条形 / 数值）、GPS、姿态与飞行模式、监视计数。
- **板载设置主机**：长按中键进入；ELRS 可改快捷设置、三档配置档、MODEL ID / MATCH、BIND 与绑定短语（需 ELRS 4.1+），TBS 下长按 UP 打开通用参数树；RC 转发不中断。
- **WiFi OTA**：在首页长按 DOWN 5 s 并确认，然后在 `http://10.0.0.1` 上传固件（热点 `ELRS-HELPER`）。
- **Android APP**：BLE 实时遥测、语音告警、Betaflight / INAV 飞行模式播报、完整参数编辑、主题编辑器、版本更新检查与内置 WiFi OTA。
- **主题编辑器与浏览器烧写器**：自定义界面（背景图、GIF 动画、字体、页面顺序），并可在浏览器里通过 USB 刷写固件，无需安装 ESP-IDF。

### 硬件

- ESP32-C3（ESPC3-12-N4，4 MB Flash）、ST7789V 240×135 SPI 屏、五向 ADC 按键，USB-Serial-JTAG 位于 GPIO18（D−）/ GPIO19（D+）。
- 供电：遥控器模块仓（实测 5.7 V，经板载 3.3 V LDO）或外部 5.7 V。**不要同时接通 USB 5 V 和遥控器仓供电。**
- USB 烧录只需接 D−（白线 → DN）、D+（绿线 → DP）和 GND（黑线），不要接 USB 的 5 V 红线。
- IO9 是启动 strapping 脚，保持悬空不接。
- 引脚、供电与显示屏细节见 [HARDWARE.md](HARDWARE.md)；PCB 制板文件与 3D 打印外壳见 [v1.0.0 发布页](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.0)。

### 下载与烧录

| 发布文件 | 发布页 | 用途 |
|---|---|---|
| `elrshelper-v1.0.1.bin` | [v1.0.1](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.1) | 固件应用镜像，用于 APP 或 `http://10.0.0.1` 的 OTA |
| `elrshelper-v1.0.1-full.bin` | [v1.0.1](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.1) | 4 MB 完整镜像，用于空白芯片首次烧录 |
| `ELRS-Helper-1.0.0.apk` | [ELRS-Helper-App v1.0.0](https://github.com/SchrodiL/ELRS-Helper-App/releases/tag/v1.0.0) | Android APP（Android 8.0+） |
| `ELRS-Helper-V1.0-PCB-Gerber.zip` | [v1.0.0](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.0) | PCB 制板文件 |
| `ELRS-Helper-V1.0-3D-Print.zip` | [v1.0.0](https://github.com/SchrodiL/ExpressLRS-Helper/releases/tag/v1.0.0) | 外壳 3D 打印文件 |

Android APP 的源码与 APK 发布在独立仓库：[SchrodiL/ELRS-Helper-App](https://github.com/SchrodiL/ELRS-Helper-App)。

**首次刷写不需要将 IO9 接地。** 开发板通过 ESP32-C3 内置的 USB-Serial-JTAG 烧录，esptool、`idf.py flash` 和浏览器烧写器都会自动让芯片复位进入下载模式，空白芯片到手即可直接刷写，IO9 保持悬空即可。只有 GPIO18/19 被挪作他用或芯片无法枚举时，才需要手动进入下载模式；本固件不会把这两个引脚改作他用（始终作为 USB-Serial-JTAG 控制台）。

1. **浏览器烧写（免安装工具）**：桌面版 Chrome 或 Edge 打开 <https://schrodil.github.io/ExpressLRS-Helper/flash.html>，写入固件并保留主题和设置。具体步骤见「网页使用 → 固件烧写器」。
2. **空白芯片完整镜像**：下载 `elrshelper-v1.0.1-full.bin`，用 esptool 写入：

   ```bash
   python -m esptool --chip esp32c3 -p COMx write-flash 0x0 elrshelper-v1.0.1-full.bin
   ```

3. **从源码编译烧录**（ESP-IDF v6.0）：

   ```bash
   idf.py build
   idf.py -p COMx flash
   ```

4. **OTA**：在板载 WiFi OTA 页面或 Android APP 里上传 `elrshelper-v1.0.1.bin`（或 `build/elrshelper.bin`），只替换应用镜像。具体步骤见「模块使用 → 固件更新（WiFi OTA）」。

> **从 v1.0.0 升级**：v1.0.0 固件会把正常传完的 OTA 上传判为传输中断，每次上传都以 `update failed` 结束（V1.0.1 已修复）。首次升级请走 USB：浏览器烧写器（1）、完整镜像（2）或 `idf.py -p COMx flash`（3）；升级到 V1.0.1 后 WiFi OTA 恢复正常。

> OTA 不会重写分区表。如果开发板只从旧分区布局经 OTA 升级过，需要先用上面 1–3 的方法完整 USB 烧录一次，`assets` 主题分区才会出现。

### 使用教程

#### 1. 模块使用（板载屏幕与五向键）

**准备**：把转发板装入遥控器模块仓（由模块仓供电）；在支持的遥控器（FlySky PL18U 或 ST16）上开启 **外置射频** 并选择 **CRSF2**。上电即进入转发 / 监视模式；未接高频头时首页显示 `NO MODULE`。

**监视模式**
- **LEFT / RIGHT** 在设备首页与六个遥测页之间循环切换：`LINK STATS`、`BATTERY`、`CHANNELS`、`GPS`、`ATTITUDE`、`MONITOR`（首尾相接）；长按 LEFT 或 RIGHT 直接回到首页。
- 首页显示模块名、RSSI、LQ、发射功率（mW）、电池、MODEL ID 和 ELRS 状态（`ARMED` / `MISMATCH` / `CONNECTED` / `UNCONNECTED`）。
- **UP** 打开关于页（GitHub 与 QQ 群二维码），**DOWN** 返回。
- 在 `CHANNELS` 页短按 **CENTER** 切换 16 通道条形 / 数值视图。

**设置模式**
- 在任意监视页长按 **CENTER**，在 `ENTERING SETUP` 确认页选择 `CONFIRM`（UP/DOWN 选择，CENTER 确认，LEFT 取消）。RC 转发保持正常，配置帧只在转发空隙中插入。
- 设备首页：LEFT / RIGHT 切换快捷设置页——`RF MODE`、`RF POWER`、`RF LINK`、`VTX`、`WIFI/BLE`、`BACKPACK`（模块未提供的页面自动跳过）；**UP** 进入 `PROFILE`，**DOWN** 进入 `BINDING`，**CENTER** 进入 `MODEL`。
- 快捷设置页：UP/DOWN 选择行；CENTER 编辑数值或执行命令；LEFT/RIGHT 修改数值；CENTER 保存。非编辑时长按 LEFT/RIGHT 返回设备首页。`WIFI/BLE` 命令会进入锁定状态页，按 CENTER 停止。
- `MODEL`：MODEL ID（0–63）与 MATCH。`PROFILE`：三个槽位，SAVE / OVERWRITE / APPLY。`BINDING`：执行 BIND，或 SET BINDING PHRASE（需 ELRS 4.1+，6 位数字键盘）。
- 再次长按 CENTER 并确认 `EXITING SETUP` 返回监视模式。

**固件更新（WiFi OTA）**
1. 在监视首页长按 **DOWN** 5 s，确认 `ENTER OTA UPDATE`。
2. 用手机或电脑连接 WiFi `ELRS-HELPER`（密码 `elrshelper`），打开 <http://10.0.0.1>。
3. 选择应用镜像（`elrshelper-v1.0.1.bin` 或 `build/elrshelper.bin`），点击 **Upload & update**，完成后开发板自动重启。
- 热点开启期间 BLE 会暂时关闭。空闲时在 OTA 页按 CENTER 可关闭热点（高频头重新连接时也会自动退出）。

**日志（可选）**：USB-Serial-JTAG 控制台默认不输出日志；在 COM 口发送 `read` 加回车打开日志，发送 `stop` 加回车或拔掉 USB 关闭。

#### 2. APP 使用

**安装**：从 [ELRS-Helper-App v1.0.0 发布页](https://github.com/SchrodiL/ELRS-Helper-App/releases/tag/v1.0.0) 下载 `ELRS-Helper-1.0.0.apk` 安装（Android 8.0 及以上，需允许安装未知来源应用）。

**连接与配对**
1. 首次启动按提示授予权限（Android 12+：附近设备；Android 8–11：位置信息，其中 Android 10/11 需精确位置）并打开蓝牙。
2. APP 会扫描 12 s，自动连接信号最强的 `ELRS-Helper-XXXX`；也可以在下拉列表里选择设备后点 连接。
3. 首次连接弹出 配对 / 只读连接。选择 配对 后，手机与模块屏幕会显示同一组 6 位配对码，在模块屏幕上用 UP/DOWN + CENTER 确认（LEFT 取消）即可，手机端无需再点确认。
4. 配对 token 会保存，之后连接自动认证（一个模块最多记住 8 台手机）。只读连接只能查看遥测。取消配对 会删除 token；连接管理 可修改模块蓝牙名称、查看并删除已配对手机（全部删除 还需在模块屏幕上再确认一次）。

**实时遥测与告警**：实时遥测 卡片显示链路（RSSI、LQ、SNR、RF 模式、发射功率 mW）、ELRS 状态、电池（电压、电流、百分比、电芯数、单芯电压）、GPS、姿态 / 飞行模式与 16 通道；超过 2 s 无数据时显示 `--`。喇叭按钮一键静音；阈值 可设置低 LQ（默认 70 %）、低 RSSI（−90 dBm）、低电量 / 严重低电量单芯电压（3.70 V / 3.50 V），以及告警是单次播报（1–10 次）还是持续重复（1–120 s）。告警覆盖模块断开、遥测丢失、链路丢失、GPS 丢失、RSSI 弱、LQ 低、电量低与严重低电量。

**飞控模式播报（通道功能播报）**：点击 读取 FC 功能，通过 MSP-over-CRSF 读取 Betaflight / INAV 的飞行模式（飞控需开启 MSP over telemetry 并以 CRSF 输出）。每个模式显示对应的 AUX 通道与 900–2100 µs 区间（可拖动两端，25 µs 步进），可选语音或振动、次数 / 时长预设，以及「仅模式」或「模式开/关」。

**配置模块（参数配置）**：点击 进入配置模式 即可读取模块的完整 CRSF 参数树（RC 转发与遥测保持正常）。可编辑选项、数值、小数和文本，执行命令，切换 Model Match，修改 MODEL ID（0–63），设置 Binding Phrase（需 ELRS 4.1+，模块会短暂重启），保存 / 应用三个配置档槽位，或点 重载参数 重新读取。退出配置模式（或断开连接）结束会话。

**主题编辑器（主题编辑器）**：APP 内嵌的网页编辑器，可导入背景图、GIF 与字体，用屏幕上的五个按键预览，调整快捷页顺序，并导出 `assets.bin`（最大 640 KB）。APP 内不能烧写，烧写请用网页 / PWA 版或固件烧写器。

**软件设置（软件设置）**：深色 / 浅色主题、语音音量、APP 与模块的版本检查（可手动检查，也可在启动时 / 连接模块时自动检查，读取 `update.json`）以及关于链接。发现更新时，更新弹窗提供「更新」（打开项目 GitHub 页面）和「去更新」（进入内置 WiFi OTA）：模块固件有更新时，「去更新」会先下载并校验固件，然后引导模块长按 DOWN 5 s 开启热点 → 手机连接 `ELRS-HELPER`（密码 `elrshelper`）→ 点 上传更新。

**注意**：APP 仅在前台运行（被系统挂起后不会播报告警），同一时间只连接一台手机，锁定竖屏，界面为中文；连接断开后自动重试最多 3 次。

#### 3. 网页使用

**主题编辑器 / PWA**：<https://schrodil.github.io/ExpressLRS-Helper/>（桌面版 Chrome 或 Edge；点 安装 可离线安装为桌面应用；页面内可切换 中文 / EN）。

1. 导入背景图（PNG/JPEG，自动缩放到 240×135）、可选的 GIF 动画（最多 64 帧）和 / 或字体（TTF/OTF，烘焙为 7 px 点阵），也可以从预设主题开始（ELRS 浅色、经典深色、壮志凌云、夜间行动、琥珀 CRT、黑白纸张）。
2. 选择要编辑的页面，拖动六个快捷页缩略图（或用 ▲ / ▼）调整顺序；行顺序由固件固定，不可改。
3. 用屏幕上的 上 / 左 / 确认 / 右 / 下 按钮预览，也可用方向键 + 回车（按住 Shift 为长按）。缩略图由真实固件运行时渲染，与设备一致；导入的字形只在设备上生效。
4. 保持底部存储条不超过 640 KB。导出 下载 `assets.bin`；烧写 通过 USB WebSerial 只写入 `assets` 分区（`0x360000`），不动固件和设置，写完自动重启。
- 烧写 需要桌面版 Chrome/Edge（https 或 localhost），且设备已烧录带新分区表的固件（否则先完整 USB 烧录一次）。字体只覆盖 ASCII 字符；页面布局和参数名称不能修改。

**固件烧写器**：<https://schrodil.github.io/ExpressLRS-Helper/flash.html>（桌面版 Chrome 或 Edge）。

1. 用 USB 数据线连接开发板（D− → DN、D+ → DP、GND；不需要将 IO9 接地）。
2. 点击 安装固件 并选择串口。
3. 保持线缆连接，直到开发板重启。

烧写器会先校验，再写入由当前 `main` 构建的引导程序（`0x0`）、分区表（`0x8000`）、OTA 数据（`0xf000`）和应用固件（`0x20000`）；主题素材和已保存的设置保留；非 ESP32-C3 系列芯片会被拒绝。安装为 PWA 后，烧写页面离线也可用。

**板载 OTA 页面**：开发板处于 OTA 模式时，<http://10.0.0.1> 会提供一个上传页面（见「模块使用 → 固件更新」）。Android APP 的更新检查读取项目 GitHub Pages 上的 `update.json`：<https://schrodil.github.io/ExpressLRS-Helper/update.json>。

### 从源码构建

- **固件**：ESP-IDF v6.0，`idf.py build`、`idf.py -p COMx flash`；`idf.py menuconfig` → **ELRS Helper → Supported TX module families** 可选只适配 ExpressLRS、只适配 TBS Crossfire 或两者（默认），`sdkconfig.elrs.defaults` / `sdkconfig.tbs.defaults` 是一行变体。详见 [HARDWARE.md](HARDWARE.md)。
- **Android**：源码在 [ELRS-Helper-App](https://github.com/SchrodiL/ELRS-Helper-App)，JDK 17 与 Android SDK 35，先 `git submodule update --init`，再 `./gradlew assembleDebug`（Windows 用 `gradlew.bat`）→ `app/build/outputs/apk/debug/app-debug.apk`，详见 [APP README](https://github.com/SchrodiL/ELRS-Helper-App#readme)。
- **网页**：`idf.py build` 后执行 `node tools/flasher/pack-firmware.mjs`，再把 `tools/simulator` 作为静态站点启动（如 `python -m http.server 8000`），打开 <http://localhost:8000>，详见 [tools/simulator/README.md](tools/simulator/README.md)。

### 文档

- [HARDWARE.md](HARDWARE.md)：引脚、供电、显示屏与烧录说明
- [UI.md](UI.md)：界面与按键说明
- [CRSF2.md](CRSF2.md)：CRSF2 / PL18U 协议笔记
- [docs/ble-protocol.md](docs/ble-protocol.md)：BLE GATT 协议 v1
- [ELRS-Helper-App README](https://github.com/SchrodiL/ELRS-Helper-App#readme)：APP 行为与架构
- [tools/simulator/README.md](tools/simulator/README.md)：主题格式与编辑器内部说明

### 交流

- GitHub：<https://github.com/SchrodiL/ExpressLRS-Helper>
- QQ 群：<https://qm.qq.com/q/LIcQjd0Ec>
