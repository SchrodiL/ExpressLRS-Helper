# ELRS Helper (V2 Bridge Board)

**English** | [中文](#中文)

## English

ELRS Helper is ESP32-C3 firmware for an inline bridge board between a CRSF2 radio (e.g. FlySky PL18 Ultra) and an ExpressLRS TX module. It forwards channel and telemetry frames transparently while providing a 240×135 color UI for link monitoring, module configuration, and wireless firmware updates.

### Features

- **Transparent forwarding**: radio CRSF2 (416000 baud, 8N0.5, GPIO7) ↔ ELRS module bay (3.75 Mbaud, 8N1 half-duplex inverted, GPIO0), with telemetry returned to the radio.
- **Live monitor**: device status (module/firmware, RSSI, LQ, TX power, battery, model ID, ELRS state), link stats, battery, 16-channel bar/numeric view, GPS, attitude/flight mode and monitor counters.
- **Settings host**: long-press CENTER to enter settings mode with confirmation; the helper acts as a CRSF host on the module side to browse and edit parameters and MODEL ID.
- **About page**: press UP in monitor mode to show the GitHub project and QQ group QR codes.
- **Idle OTA update**: after 60 s without RF activity or key input, the board opens WiFi AP `ELRS-HELPER` (password `elrshelper`, web UI `http://10.0.0.1`) for firmware upload.

### Hardware

- ESP32-C3 (4 MB flash), ST7789V 240×135 SPI LCD, 5-way ADC key (no encoder).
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

### Usage

- Power the board from the radio module bay; it boots into forwarding/monitor mode.
- **Monitor**: LEFT/RIGHT cycle the home page and six telemetry pages; UP opens ABOUT, DOWN/LEFT returns; on CHANNELS, short-press CENTER toggles bar/numeric view.
- **Settings**: long-press CENTER and confirm ENTERING SETUP; navigate with the 5-way key and short-press CENTER to edit/save; long-press CENTER again to exit.
- **Logs** (USB-Serial-JTAG): silent by default; send `read` + Enter to enable, `stop` + Enter or unplug USB to disable.
- UI details: [V2_UI.md](V2_UI.md) · CRSF2 protocol notes: [CRSF2.md](CRSF2.md).

### Community

- GitHub: <https://github.com/SchrodiL/ExpressLRS-Helper>
- QQ group: <https://qm.qq.com/q/LIcQjd0Ec>

## 中文

ELRS Helper 是运行在 ESP32-C3 转发板上的固件，串接在 CRSF2 遥控器（如 FlySky PL18 Ultra）与 ExpressLRS 高频头之间。它透明转发通道与回传帧，并通过 240×135 彩屏提供链路监视、模块设置和无线固件更新。

### 功能

- **透明转发**：遥控器侧 CRSF2（416000 baud、8N0.5、GPIO7）↔ 高频头侧模块仓（3.75 Mbaud、8N1 半双工反相、GPIO0），并将回传帧返回遥控器。
- **实时监视**：设备状态（模块/固件、RSSI、LQ、发射功率、电池、MODEL ID、ELRS 状态）、链路统计、电池、16 通道条形/数值视图、GPS、姿态/飞行模式及监视计数。
- **设置模式**：长按中键并确认后进入设置模式，helper 在模块侧作为 CRSF 主机，浏览/修改参数和 MODEL ID。
- **About 页面**：监视模式下按 UP 显示 GitHub 项目与 QQ 群二维码。
- **空闲 OTA 更新**：60 s 内无链路活动且无按键时，自动打开 WiFi 热点 `ELRS-HELPER`（密码 `elrshelper`，网页 `http://10.0.0.1`）用于上传固件。

### 硬件

- ESP32-C3（4 MB Flash）、ST7789V 240×135 SPI 屏、五向 ADC 按键（无拨轮）。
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

### 使用说明

- 由遥控器模块仓供电，开机直接进入转发/监视模式。
- **监视模式**：LEFT/RIGHT 循环切换首页与六个回传页；UP 进入 ABOUT，DOWN/LEFT 返回；在 CHANNELS 页短按中键切换条形/数值视图。
- **设置模式**：长按中键并确认 `ENTERING SETUP`；五向键导航，短按中键修改/保存；再次长按中键确认退出。
- **日志**（USB-Serial-JTAG）：默认不输出；在串口发送 `read` 加回车打开，发送 `stop` 加回车或拔掉 USB 关闭。
- 界面说明：[V2_UI.md](V2_UI.md) · CRSF2 协议说明：[CRSF2.md](CRSF2.md)。

### 交流

- GitHub：<https://github.com/SchrodiL/ExpressLRS-Helper>
- QQ 群：<https://qm.qq.com/q/LIcQjd0Ec>
