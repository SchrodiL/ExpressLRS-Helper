# 硬件与固件说明（ESP32-C3 ELRS helper）

工程只保留新板固件，板级代码在 `main/v2/`，CRSF 协议和半双工驱动在 `main/` 下共用：

| 代码 | 屏幕 | 按键 |
|---|---|---|
| `main/v2/` | ST7789V SPI 240×135 | 五向键 + SW3 旁路开关 |

构建 `idf.py build`，烧录 `idf.py -p COMx flash`；`build/` 就是新板固件，VSCode 的
ESP-IDF 插件默认也用它。

## CRSF 单线

| 项目 | 值 |
|---|---|
| UART | `UART_NUM_1` |
| 引脚 | GPIO0（板上网络 SPORTO） |
| 主机波特率 | 3.75 Mbaud（模块 autobaud） |
| 极性 | 反相（`CRSF_TXRX_INVERTED 1`，S.Port 空闲低） |
| 半双工 | `main/halfduplex_uart.c`，对齐 ExpressLRS `duplex_set_TX/RX` |

### 为什么切方向后必须重接 matrix

`gpio_set_direction(OUTPUT)` 会调用 `gpio_output_enable()`，进而
`gpio_hal_matrix_out_default()` 把 `FUNCx_OUT_SEL` 指向 GPIO 锁存器，断开 UART。
所以顺序必须是：

1. `gpio_set_direction()`；
2. `gpio_matrix_out(pin, U1TXD_OUT_IDX, inverted)`（反相时 bit 取反）。

RX 同理：`gpio_set_direction(INPUT)` 释放输出后，再
`gpio_matrix_in(pin, U1RXD_IN_IDX, inverted)`。

## 新板 V2

| 功能 | 引脚 / 说明 |
|---|---|
| CRSF | GPIO0（SPORTO） |
| 屏 SCLK | GPIO6（板上 SCL） |
| 屏 MOSI | GPIO5（板上 SDA） |
| 屏 CS / DC / RES / BLK | GPIO10 / GPIO4 / GPIO1 / GPIO3 |
| 五向键 | GPIO2（ADC1_CH2，R3 10k 上拉） |
| 旁路检测 | GPIO7（SW3 第一刀，低=旁路） |
| USB D− / D+ | GPIO18 / GPIO19（H1 第 7/8 孔，无 VBUS） |
| 供电 | VCC = 5.7 V（实测）→ XC6206 → 3.3 V |

构建：

```bash
idf.py build                 # 默认就是 V2
idf.py -p COM13 flash monitor
```

### 首次烧录（空白 ESPC3-12-N4）

板上没有 USB 座、没有 VBUS、没有 BOOT/EN 按键，唯一的下载口是 H1 排针的
**第 7/8 个孔**（网络 DN/DP → GPIO18/19；PCB 上这两个孔的编号重复显示成 5/6）。

1. 接线（USB-A 剪线或 USB 测试钩），H1 是 8 个连续的 2.54 mm 孔，
   从 **SPORTO 那一端**数：1=SPORTO，2=GND，3=VCC，4/5/6=空，7=DN，8=DP。
   - 第 7 孔（DN）→ USB **D−**（白线）
   - 第 8 孔（DP）→ USB **D+**（绿线）
   - 第 2 孔（GND）→ USB **GND**（黑线）
   - 板子供电：第 3 孔 VCC 接 **5.7 V** 稳压电源（或插进遥控器仓）；
     **不要把 USB 的 5 V 红线上板**，也不要同时接仓电源和 USB 5 V。
   - D± 接反不会枚举，先万用表确认网络 DN/DP。
2. 空白芯片需要强制进下载模式：用细线/探针把 **U1 第 18 脚（IO9）焊盘**短到 GND，
   保持短接上电。PC 出现 “USB JTAG/serial debug unit (COMx)” 或串口打印
   `waiting for download` 后可以松开。
   （不短接也有机会成功，但会因 RTC 看门狗反复复位、USB 反复枚举而不稳定。）
3. 刷写：

```bash
idf.py -p COMx flash
```

或直接 esptool：

```bash
python -m esptool --chip esp32c3 -p COMx -b 460800 \
  write_flash --flash_mode dio --flash_size 4MB --flash_freq 80m \
  0x0 build\bootloader\bootloader.bin \
  0x8000 build\partition_table\partition-table.bin \
  0x10000 build\elrshelper.bin
```

烧录用 esptool / `idf.py flash` 就够，**不需要 OpenOCD**。VSCode 里请用
ESP-IDF 的 “Build, Flash and Monitor”（UART），不要点 OpenOCD/JTAG 调试。
本板只有飞线到 H1 的 D±，USB-JTAG 对线材和驱动很敏感；OpenOCD 报
`libusb_bulk_write error: LIBUSB_ERROR_IO` 是 JTAG 通道失败，不影响 esptool 烧录。

4. 刷完拔掉 IO9 的短接线，重新上电。固件默认带 USB-Serial-JTAG 二级控制台
   （`CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y`），同一个 COM 口可以看日志，
   之后再次烧录也不需要再短 IO9（除非固件没跑起来）。

没有 H1 时也可以飞线：UART0 = GPIO20(RX0, U1 第 21 脚) / GPIO21(TX0, 第 22 脚)，
配 3.3 V USB-UART，IO9 拉低上电即可。下一版 PCB 建议把 IO9 引出成 BOOT 测试点，
并给 EN 加 RC + 复位键。

### 显示屏

FPC1：8P / 0.5 mm / 4 线 SPI，ST7789V 240×135。

| FPC 脚 | 网络 | C3 |
|---|---|---|
| 1 | BLK | GPIO3 |
| 2 | GND | GND |
| 3 | RES | GPIO1 |
| 4 | DC | GPIO4 |
| 5 | SDA/MOSI | GPIO5 |
| 6 | SCL/SCK | GPIO6 |
| 7 | 3V3 | 3V3 |
| 8 | CS | GPIO10 |

配置在 [main/v2/v2_config.h](main/v2/v2_config.h)：

- `LCD_SWAP_XY 1`，横屏 240×135；
- `LCD_X_GAP/LCD_Y_GAP 40/52`（1.14" 135×240 玻璃在 240×320 控制器上的偏移，
  横屏后两个方向互换）；
- `LCD_MIRROR_X/Y`：画面上下/左右反了改这里；
- `LCD_INVERT_COLOR`：IPS 通常 1，白底黑字就改 0；
- `LCD_USE_LITTLE_ENDIAN 1`：帧缓冲是 CPU 原生小端 RGB565；颜色错乱改成 0。

**注意 BLK**：如果所选屏的 BLK 是背光 LED 阳极而不是逻辑使能，GPIO3 直驱可能
电流不够或过流，需要外加三极管/限流电阻；先确认屏的 FPC 定义。

### 五向键

| 脚 | 电阻 | 实测 ADC | 方向 |
|---|---|---|---|
| F1 | 1k | ≈750 | CENTER |
| F2 | 2.2k | ≈1060 | UP |
| F3 | 4.7k | ≈1220 | LEFT |
| F4 | 10k | ≈2000 | RIGHT |
| F5 | 20k | ≈2500 | DOWN |
| 空闲 | — | ≈4095 | NONE |

（C3 的 ADC 在 12 dB 衰减下低端非线性明显，所以实测值不等于理想分压值；
以上是 2026-12 在实物上测到的中心值，`s_cal` 已按这个更新。）

方向是初判。标定方法：串口（USB-JTAG 控制台）每 100 ms 实时打印一行当前值，
形如 `I (xx) key: raw=738 -> UP`；五个方向各按一次记下 raw，把
[main/v2/v2_key.c](main/v2/v2_key.c) 里 `s_cal` 的 center 换成实测值（判定为“离哪个中心最近就是哪个”，raw > 3300 视为空闲）。标定完把
标定完成后把 `V2_KEY_LOG_ADC` 设回 0（默认值），回到正常按键驱动。

启动时还会打一行接线自检（内部下拉探针）：
`key: probe idle=4095 pulldn=2700 float=4095`。
- `pulldn` 明显低于 `idle`（约 2700）：GPIO2 确实连着 R3/BUTN，MCU 侧正常；
- `pulldn` 仍是 4095：GPIO2 没接到按键网络，查 R3、U1 第 4 脚、BUTN 走线；
- `idle` 接近 0：BUTN 被短到 GND（开关公共脚或焊盘问题）。

### 旁路 / 主机开关（SW3）

- **主机档**：SPORTI 断开，MCU 作为 handset 与模块通信；上一级菜单可读写模块参数。
- **旁路档**：SPORTI↔SPORTO 短接，遥控器直接和模块通话；IO7 为低，固件进入
  **listen-only**（不发送任何字节），UART 切到监听波特率（默认 400 kbaud），
  UI 显示 `SILENT MONITOR`。

旁路档下 UI 仍可解析两侧的 CRSF 帧：链路统计、16 通道、帧计数、原始帧。

### 供电

实测 VCC = 5.7 V，在 XC6206 的 6 V 上限内但只剩 0.3 V 余量：

- U2 输入必须加 10 µF/16 V + 100 nF（当前板上没有输入电容）；
- 5.7 V→3.3 V、100 mA 约 0.24 W，SOT-23 会明显发热，量产前摸一下；
- 如果仓电压可能超过 6 V（2S=8.4 V），必须换宽压 Buck 或 12 V LDO。

#### LDO 发热怎么判断

线性 LDO 的耗散就是压差乘负载电流：

```
P = (Vin - 3.3) × I
5.7 V 输入：每 10 mA 约 24 mW
8.4 V 输入：每 10 mA 约 51 mW（2S 仓会翻倍）
```

XC6206 SOT-23 的封装额定耗散约 **250 mW（25 °C）**，θJA ≈ 300–400 °C/W，
结温上限 125 °C。按 5.7 V 估：

| 3V3 负载 | 耗散 | 外壳大致温度 | 判断 |
|---|---|---|---|
| 30 mA | 72 mW | ~50 °C | 温的，正常 |
| 60 mA | 144 mW | ~70–85 °C | 烫手，勉强 |
| 100 mA | 240 mW | ~95–120 °C | 到封装极限，不正常 |
| 150 mA | 360 mW | 超额定 | 不能这样用 |

3V3 上的负载 = ESP32-C3（约 30 mA）+ 屏逻辑 + **背光**（FPC 只给了 3V3，
背光电流也算在 LDO 上，常见 20–40 mA）。所以刷好固件、背光点亮后变烫是预期内的。

排查顺序：

1. 量 U2 输入脚实际电压（5.7 V 还是仓电池 8.4 V）；
2. 量输出是否稳定 3.3 V——没有输入电容时 LDO 可能振荡，振荡会额外发热；
3. 拔掉 FPC1 再上电，摸 U2；再对比插上 FPC 的情况，判断背光占多少；
4. 串电流表量 VCC 总电流，用上面的公式算耗散。

处理：

- VIN 补 10 µF/16 V + 100 nF，VOUT 补 100 nF（必做）；
- 背光尽量不从 3V3 取电，或加限流电阻 / 用 LEDC PWM 降亮度；
- 负载超过 70–80 mA 或要长期稳定：换 Buck（MP2315、AP63203、TPS562201 之类），
  5.7→3.3 V 效率 85–90%，基本不热；
- XC6206 没有热关断，只有限流/短路保护，过热会一直烤到自己失效。

## 参考

- [CRSFDude: Custom CRSF Module with ESP32-C3](https://www.rngtng.com/CRSFDude/BLOGPOST)
- [CRSF Physical Layer (crsf-wg wiki)](https://github-wiki-see.page/m/crsf-wg/crsf/wiki/Physical-Layer)
- ExpressLRS `src/lib/Handset/CRSFHandset.cpp`
- EdgeTX `radio/src/pulses/crossfire.cpp`
- ExpressLRS 新 UI 草案（PR #3884 / `feature/cool-ui`）：
  https://github.com/ExpressLRS/ExpressLRS/pull/3884

## 主题素材分区（assets）

V2 固件把背景图、字体和菜单顺序放在一个**独立的数据分区**里，换主题不需要重新编译固件。

| 项目 | 值 |
|---|---|
| 偏移 | `0x360000`（`ota_1` 结束处） |
| 大小 | `0xA0000`（640 KB，到 4 MB 末尾） |
| 类型 / 子类型 | `data` / `0x40` |
| 标签 | `assets` |
| 访问方式 | `esp_partition_mmap` 只读映射，不占 RAM、不用文件系统 |

写入只有一个地址：`esptool -p COMx write_flash 0x360000 assets.bin`，或者浏览器编辑器里的"烧写"。

**OTA 不会重写分区表。** 已经通过 OTA 升级过的机器仍保留旧分区表，看不到 `assets` 分区，主题会一直回退到默认外观。这类机器需要整片 USB 烧录一次。

**素材缺失或校验失败时固件正常启动**，用回退的内置外观，只在串口打一行警告：

```
W (xxx) main_v2: assets partition missing or invalid; using built-in look
```

容器格式、调色板/RLE、字体图集和主题字段的完整约定见
[tools/simulator/README.md](tools/simulator/README.md)。
