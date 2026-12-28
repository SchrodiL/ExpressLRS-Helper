# ELRS Helper

**English** | [中文](#中文)

## English

ELRS Helper is ESP32-C3 firmware for an inline bridge board between a CRSF2 radio (supported: FlySky PL18U and ST16) and an ExpressLRS TX module. It forwards channel and telemetry frames transparently while providing a 240×135 color UI for link monitoring, module configuration, and wireless firmware updates.

### Features

- **Transparent forwarding**: radio CRSF2 (416000 baud, 8N0.5, GPIO7) ↔ ELRS module bay (3.75 Mbaud, 8N1 half-duplex inverted, GPIO0), with telemetry returned to the radio.
- **Live monitor**: device status (module/firmware, RSSI, LQ, TX power, battery, model ID, ELRS state), link stats, battery, 16-channel bar/numeric view, GPS, attitude/flight mode and monitor counters.
- **Settings host**: long-press CENTER to enter settings mode with confirmation; the helper acts as a CRSF config host on the module side to browse and edit parameters and MODEL ID while RC forwarding stays active (configuration frames are interleaved in module-bus gaps).
- **About page**: press UP in monitor mode to show the GitHub project and QQ group QR codes.
- **OTA update**: hold DOWN on the monitor home page for 5 s and confirm `ENTER OTA UPDATE`; the board opens WiFi AP `ELRS-HELPER` (password `elrshelper`, web UI `http://10.0.0.1`) for firmware upload. The Android app can also run this flow from its settings page; the GitHub Pages deployment publishes `update.json` (app version, firmware version, download URL, size and SHA-256) for its update checks.

### Hardware

- ESP32-C3 (4 MB flash), ST7789V 240×135 SPI LCD, 5-way ADC key.
- Wiring, pinout and power notes: [HARDWARE.md](HARDWARE.md).
- Do not supply USB 5 V and radio-bay power at the same time.

### Build and flash

Requires ESP-IDF v6.0.

```bash
idf.py build
idf.py -p COMx flash
```

For a blank chip, short IO9 to GND while powering up to enter download mode; see [HARDWARE.md](HARDWARE.md) for details.

For OTA, upload the built `build/elrshelper.bin` from the `http://10.0.0.1` web page.

Browser install (no ESP-IDF needed): open <https://schrodil.github.io/ExpressLRS-Helper/flash.html> in desktop Chrome or Edge, connect the board over USB, and click **Install firmware**. It writes the bootloader, partition table, application and OTA data built from the same commit; theme assets and saved settings stay in place. For theme changes only, use the [Theme editor](https://schrodil.github.io/ExpressLRS-Helper/). To try the flasher locally, run `idf.py build`, then `node tools/flasher/pack-firmware.mjs`, and serve `tools/simulator`.

### Usage

- Power the board from the radio module bay; it boots into forwarding/monitor mode.
- On the radio (PL18U or ST16), enable **External RF** and select **CRSF2** mode.
- **Monitor**: LEFT/RIGHT cycle the home page and six telemetry pages; long-press LEFT or RIGHT returns to device home. UP opens ABOUT, DOWN returns; on CHANNELS, short-press CENTER toggles bar/numeric view.
- **OTA update**: on the monitor home page hold DOWN for 5 s, choose `CONFIRM`/`EXIT` with UP/DOWN and press CENTER to confirm `ENTER OTA UPDATE`, then upload firmware at `http://10.0.0.1`; press CENTER on the OTA page (when idle) to close the hotspot.
- **Enter/exit settings**: long-press CENTER from any monitor page, then confirm `ENTERING SETUP` with UP/DOWN + CENTER (LEFT cancels). RC forwarding continues while the helper sends configuration frames in module-bus gaps. Long-press CENTER again and confirm `EXITING SETUP` to return to monitor mode.
- **Logs** (USB-Serial-JTAG): silent by default; send `read` + Enter to enable, `stop` + Enter or unplug USB to disable.
- UI details: [UI.md](UI.md) · CRSF2 protocol notes: [CRSF2.md](CRSF2.md).

#### Settings mode

- **Device home**: LEFT/RIGHT cycle quick-setting pages (`RF MODE`, `RF POWER`, `RF LINK`, `VTX`, `WIFI/BLE`, `BACKPACK`); pages the module does not expose are skipped, and stepping past either end returns to device home. UP opens PROFILE, DOWN opens BINDING, CENTER opens MODEL.
- **Quick-setting pages**: UP/DOWN select a row; CENTER enters edit for select/number rows or executes commands; LEFT/RIGHT change the value; CENTER saves. In non-editing state, long-press LEFT or RIGHT returns to device home. WIFI/BLE commands switch to a locked status page; press CENTER there to stop.
- **MODEL**: UP/DOWN select `ID` or `MATCH`; CENTER enters edit; LEFT/RIGHT change the ID or toggle match; CENTER sends/applies; LEFT/RIGHT while browsing returns to device home.
- **PROFILE**: LEFT/RIGHT choose one of 3 slots, CENTER opens it; UP/DOWN select `OVERWRITE`/`SAVE` or `APPLY` (empty slots only offer `SAVE`); CENTER opens the confirmation page, CENTER confirms and LEFT cancels; LEFT/RIGHT return from a slot, DOWN returns from the slot list to device home.
- **BINDING**: LEFT/RIGHT switch between `BIND` and `SET BINDING PHRASE` (ELRS 4.1+); CENTER triggers binding or opens the 3×4 keypad (UP/DOWN/LEFT/RIGHT move, CENTER types/RTN/OK, RTN deletes or exits); UP returns to device home.

### Community

- GitHub: <https://github.com/SchrodiL/ExpressLRS-Helper>
- QQ group: <https://qm.qq.com/q/LIcQjd0Ec>

## 中文

ELRS Helper 是运行在 ESP32-C3 转发板上的固件，串接在 CRSF2 遥控器（支持 FlySky PL18U 和 ST16）与 ExpressLRS 高频头之间。它透明转发通道与回传帧，并通过 240×135 彩屏提供链路监视、模块设置和无线固件更新。

### 功能

- **透明转发**：遥控器侧 CRSF2（416000 baud、8N0.5、GPIO7）↔ 高频头侧模块仓（3.75 Mbaud、8N1 半双工反相、GPIO0），并将回传帧返回遥控器。
- **实时监视**：设备状态（模块/固件、RSSI、LQ、发射功率、电池、MODEL ID、ELRS 状态）、链路统计、电池、16 通道条形/数值视图、GPS、姿态/飞行模式及监视计数。
- **设置模式**：长按中键并确认后进入设置模式，helper 在模块侧作为 CRSF 配置主机，在转发空隙中读写参数和 MODEL ID，RC 转发不中断。
- **About 页面**：监视模式下按 UP 显示 GitHub 项目与 QQ 群二维码。
- **OTA 更新**：在监视首页长按 DOWN 5 s 并确认 `ENTER OTA UPDATE` 后，打开 WiFi 热点 `ELRS-HELPER`（密码 `elrshelper`，网页 `http://10.0.0.1`）用于上传固件。Android APP 的软件设置页也可走同一流程完成内置 WiFi OTA；GitHub Pages 部署会同时发布 `update.json`（APP 版本、固件版本、下载地址、大小与 SHA-256）供 APP 检查更新。

### 硬件

- ESP32-C3（4 MB Flash）、ST7789V 240×135 SPI 屏、五向 ADC 按键。
- 接线、引脚与供电注意事项见 [HARDWARE.md](HARDWARE.md)。
- 不要同时接通 USB 5 V 和遥控器仓供电。

### 编译与烧录

需要 ESP-IDF v6.0。

```bash
idf.py build
idf.py -p COMx flash
```

空白芯片首次烧录时，上电前将 IO9 短接到 GND 进入下载模式，详细步骤见 [HARDWARE.md](HARDWARE.md)。

OTA 更新：在 `http://10.0.0.1` 页面上传编译生成的 `build/elrshelper.bin`。

网页安装（无需 ESP-IDF）：用桌面版 Chrome 或 Edge 打开 <https://schrodil.github.io/ExpressLRS-Helper/flash.html>，用 USB 连接开发板，点击 **安装固件**。页面写入由同一提交构建的引导程序、分区表、应用固件和 OTA 数据；主题素材和已保存的设置会保留。只改主题请用[主题编辑器](https://schrodil.github.io/ExpressLRS-Helper/)。本地预览烧写页：先运行 `idf.py build`，再执行 `node tools/flasher/pack-firmware.mjs`，然后启动静态服务器打开 `tools/simulator`。

### 使用说明

- 由遥控器模块仓供电，开机直接进入转发/监视模式。
- 在遥控器（PL18U 或 ST16）上开启**外置射频**并选择 **CRSF2** 模式。
- **监视模式**：LEFT/RIGHT 循环切换首页与六个回传页，长按 LEFT 或 RIGHT 直接回到设备首页；UP 进入 ABOUT，DOWN 返回；在 CHANNELS 页短按中键切换条形/数值视图。
- **OTA 更新**：在监视首页长按 DOWN 5 s，UP/DOWN 选择 `CONFIRM`/`EXIT` 并用中键确认 `ENTER OTA UPDATE`，再在 `http://10.0.0.1` 上传固件；空闲时在 OTA 页按中键关闭热点。
- **进入/退出设置**：在任意监视页长按中键，UP/DOWN 选择并用中键确认 `ENTERING SETUP`（LEFT 取消）。进入后 RC 转发保持正常，helper 在模块总线空隙中插入配置帧；再次长按中键并确认 `EXITING SETUP` 返回监视模式。
- **日志**（USB-Serial-JTAG）：默认不输出；在串口发送 `read` 加回车打开，发送 `stop` 加回车或拔掉 USB 关闭。
- 界面说明：[UI.md](UI.md) · CRSF2 协议说明：[CRSF2.md](CRSF2.md)。

#### 设置模式

- **设备首页**：LEFT/RIGHT 循环切换快捷设置页（`RF MODE`、`RF POWER`、`RF LINK`、`VTX`、`WIFI/BLE`、`BACKPACK`），模块未提供的页面自动跳过，越过首尾返回设备首页；UP 进入配置档 PROFILE，DOWN 进入绑定 BINDING，CENTER 进入 MODEL。
- **快捷设置页**：UP/DOWN 选择行；CENTER 对选项/数值行进入编辑，对命令行直接执行；LEFT/RIGHT 修改数值；CENTER 保存。非编辑状态下长按 LEFT 或 RIGHT 返回设备首页。WIFI/BLE 命令会进入锁定状态页，按 CENTER 停止。
- **MODEL**：UP/DOWN 选择 `ID` 或 `MATCH`；CENTER 进入编辑；LEFT/RIGHT 修改 ID 或切换 MATCH；CENTER 发送/应用；浏览时按 LEFT/RIGHT 返回设备首页。
- **PROFILE**：LEFT/RIGHT 选择 3 个槽位之一，CENTER 进入；UP/DOWN 选择 `OVERWRITE`/`SAVE` 或 `APPLY`（空槽只有 `SAVE`）；CENTER 进入确认页，CENTER 确认、LEFT 取消；槽位内 LEFT/RIGHT 返回槽位列表，槽位列表按 DOWN 返回设备首页。
- **BINDING**：LEFT/RIGHT 在 `BIND` 和 `SET BINDING PHRASE`（需 ELRS 4.1+）之间切换；CENTER 执行绑定或打开 3×4 键盘（UP/DOWN/LEFT/RIGHT 移动，CENTER 输入/RTN/OK，RTN 删除或退出）；按 UP 返回设备首页。

### 交流

- GitHub：<https://github.com/SchrodiL/ExpressLRS-Helper>
- QQ 群：<https://qm.qq.com/q/LIcQjd0Ec>
