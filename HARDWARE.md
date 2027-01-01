# 硬件与固件说明（ESP32-C3 ELRS helper）

工程只有转发板固件，板级代码在 `main/v2/`，CRSF 协议和半双工驱动在 `main/` 下共用：

| 代码 | 屏幕 | 按键 |
|---|---|---|
| `main/v2/` | ST7789V SPI 240×135 | 五向键（无拨轮） |

板子是**转发板（bridge board）**：遥控器 SPORTI 与高频头 SPORTO 同时接入
ESP32-C3，固件默认双向转发和被动监视；长按中键进入设置/CONFIG 会话后，由 helper
在不暂停 RC 转发的条件下于模块总线空隙中插入帧来读取/写入参数。

构建 `idf.py build`，烧录 `idf.py -p COMx flash`；`build/` 就是转发板固件，VSCode 的
ESP-IDF 插件默认也用它。`sdkconfig.defaults` 已写入转发板控制台设置
（`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`、`CONFIG_ESP_CONSOLE_SECONDARY_NONE=y`），
删除 `sdkconfig` 或全新 checkout 后直接构建仍是转发板配置；根目录的 `elrshelper-ota.bin`
也已用 `build/elrshelper.bin` 覆盖。

## CRSF 单线

| 项目 | 值 |
|---|---|
| UART | `UART_NUM_1` |
| 引脚 | GPIO0（板上网络 SPORTO） |
| 主机波特率 | ELRS 3.75 Mbaud / TBS 400 kbaud（115200 兜底），运行时自动探测 |
| 极性 | ELRS 反相（S.Port 空闲低）；TBS 不反相或反相，随候选自动切换 |
| 半双工 | `main/halfduplex_uart.c`，对齐 ExpressLRS `duplex_set_TX/RX` |

候选表在 `main/module_link.c`：0 号是 ELRS 3.75 M 反相（与开机默认一致），之后是
TBS 400k 不反相/反相、115200 不反相/反相。锁定规则与编译开关见
`main/module_config.h`。

### 为什么切方向后必须重接 matrix

`gpio_set_direction(OUTPUT)` 会调用 `gpio_output_enable()`，进而
`gpio_hal_matrix_out_default()` 把 `FUNCx_OUT_SEL` 指向 GPIO 锁存器，断开 UART。
所以顺序必须是：

1. `gpio_set_direction()`；
2. `gpio_matrix_out(pin, U1TXD_OUT_IDX, inverted)`（反相时 bit 取反）。

RX 同理：`gpio_set_direction(INPUT)` 释放输出后，再
`gpio_matrix_in(pin, U1RXD_IN_IDX, inverted)`。

## 转发板

| 功能 | 引脚 / 说明 |
|---|---|
| 遥控器侧 SPORTI | GPIO7（RMT RX/TX，416000 baud 8N0.5 不反相，半双工） |
| 高频头侧 SPORTO | GPIO0（UART1 半双工，3.75 Mbaud 8N1 反相） |
| 屏 SCLK | GPIO6（板上 SCL） |
| 屏 MOSI | GPIO5（板上 SDA） |
| 屏 CS / DC / RES / BLK | GPIO10 / GPIO4 / GPIO1 / GPIO3 |
| 五向键 | GPIO2（ADC1_CH2，R3 10k 上拉） |
| 控制台 / 日志 | USB-Serial-JTAG 主控制台（GPIO18/19），`/dev/usbserjtag` |
| 供电 | VCC = 5.7 V（实测）→ XC6206 → 3.3 V |

> GPIO20/21 原来是 UART0 控制台引脚；转发板把控制台切到 USB-Serial-JTAG
> （`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`、`CONFIG_ESP_CONSOLE_SECONDARY_NONE=y`），
> 这两个脚在本板空闲未用。IO9 是启动 strapping 脚，不得接任何信号；IO8 保持高电平。

构建：

```bash
idf.py build                 # 默认构建转发板固件
idf.py -p COMx flash
```

### 首次烧录（空白 ESPC3-12-N4）

下载口是 USB-Serial-JTAG（GPIO18 = D−、GPIO19 = D+），支持自动进入下载模式，
**首次刷写不需要把 IO9 接地**。板子如无 USB 座/VBUS，按板子丝印的
DN/DP/GND 接线（USB D− 白线、D+ 绿线、GND 黑线）；板子由遥控器仓或外部 5.7 V
供电，**不要把 USB 的 5 V 红线上板**，也不要同时接仓电源和 USB 5 V。
D± 接反不会枚举，先万用表确认网络 DN/DP。IO9 是启动 strapping 脚，保持悬空。

1. 用 USB 线连接电脑，出现 “USB JTAG/serial debug unit (COMx)” 即可刷写。
2. 刷写（`idf.py`、esptool 和浏览器烧写器都会自动让芯片复位进入下载模式）：

```bash
idf.py -p COMx flash
```

或直接 esptool（偏移与 `partitions.csv` / `build/flash_args` 一致）：

```bash
python -m esptool --chip esp32c3 -p COMx -b 460800 \
  write_flash --flash_mode dio --flash_size 4MB --flash_freq 80m \
  0x0 build\bootloader\bootloader.bin \
  0x8000 build\partition_table\partition-table.bin \
  0xf000 build\ota_data_initial.bin \
  0x20000 build\elrshelper.bin
```

3. 只有固件把 GPIO18/19 挪作他用或芯片完全没跑起来时，才需要手动进入下载模式：
   用细线/探针把 **U1 第 18 脚（IO9）焊盘**短到 GND 后上电，PC 出现
   “USB JTAG/serial debug unit (COMx)” 或串口打印 `waiting for download` 后松开。
   本板固件不会把 GPIO18/19 改作他用（始终作为 USB-Serial-JTAG 控制台）。

烧录用 esptool / `idf.py flash` 就够，**不需要 OpenOCD**。VSCode 里请用
ESP-IDF 的 “Build, Flash and Monitor”（UART），不要点 OpenOCD/JTAG 调试。
本板只有飞线到 H1 的 D±，USB-JTAG 对线材和驱动很敏感；OpenOCD 报
`libusb_bulk_write error: LIBUSB_ERROR_IO` 是 JTAG 通道失败，不影响 esptool 烧录。

固件使用 USB-Serial-JTAG 主控制台（`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`），
但开机默认**不输出任何日志**（bootloader 日志关闭，应用默认日志级别 NONE）。
在同一个 COM 口发送 `read` 加回车后才打开日志，发送 `stop` 加回车或拔掉 USB 会关闭。
之后再次烧录同样不需要短接 IO9。

转发板不再使用 UART0（GPIO20/21 空闲），只能通过 USB-Serial-JTAG 烧录/看日志。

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

五向键电阻网络（10k 上拉到 3.3 V，按键对地）：

| 脚 | 电阻 | 实测原始 ADC（4 次平均） | 校准电压 mV | 方向 |
|---|---|---|---|---|
| F1 | 1k | ~744 | 554 | CENTER |
| F2 | 4.7k | ~2196 | 1614 | UP |
| F3 | 10k | ~3032 | 2209 | RIGHT |
| F4 | 15k | ~3431 | 2483 | LEFT |
| F5 | 20k | ~3694 | 2658 | DOWN |
| 空闲 | — | 4095 | 2915 | NONE |

本板没有拨轮。按键识别使用 ESP32-C3 曲线拟合 ADC 校准后的 mV 值（每次 4 次采样
平均，映射到最近中心），无校准数据时回退到原始 ADC 计数；`V2_KEY_IDLE_ABOVE`
为 3950（DOWN 的 3825 与空闲 4095 之间）。按键采用 30 ms 时间去抖。
`V2_KEY_LOG_ADC` 默认关闭；重标定时把它改为 1 后编译，上电后通过 USB-Serial-JTAG
打印 `ADC <raw> mV <mv> KEY <name>`（变化时及至少每秒一次），按住各键读取稳定值。

> 按实测电压由高到低对应电阻由大到小，当前 LEFT（~2483 mV）接的是 15k、RIGHT（~2209 mV）接的是 10k，即开关左右方向与 F3/F4 的编号或 10k/15k 两只电阻位置相反；标定按实测方向记录，不影响识别。

### 转发模式

- 遥控器 SPORTI → GPIO7：RMT 软件收发 416000 baud、8N0.5、不反相。
  解码按每字节起始位重新对齐，CRC-8（0xD5）校验；发送用精确 8N0.5 波形，
  仅在遥控器释放总线后的回传窗口内驱动，其余时间 GPIO7 为输入+上拉。
- 高频头 SPORTO → GPIO0：UART1 半双工，默认 3.75 Mbaud 8N1 反相，探测/锁定时可运行时切换（`halfduplex_uart_set_line_config()`）。
- 转发流程（`v2_bridge.c`）：
  1. 收到遥控器 0xEE 通道帧后立即原样转发给高频头，并喂给被动监视解析；
  2. 高频头回复的帧（首字节 0xC8）在首字节改为 0xEA 后排队，在遥控器窗口内发出
     （窗口起点 = 本帧接收完成 + 350 µs ≈ 帧起点后 970 µs，晚于 800 µs 释放点；
     终点 = 估计帧周期 − 2500 µs，且不超过 5 ms）；
  3. 周期用相邻有效帧的完成时间间隔做 EMA（约 15 ms），需要连续两帧才允许回发；
     总线静默超过 50 ms 会清空旧回传队列并重新学习周期；
  4. 发回传时暂停 RMT RX，发完恢复并重新武装；
  5. `crsf_driver` 解析两侧帧，更新监视/链路统计；helper 只在模块 UART 空闲间隙
     主动发短帧，遥控器帧转发始终优先且从不因配置会话暂停；
  6. 模块查询：启动时先发模型选择帧（`0x32/0x10/0x05`，与 EdgeTX 首槽一致），随后在
     空隙（已转发帧后 ≥3 ms、模块 RX 静默 ≥1 ms、距下一遥控帧按预测完成时间留裕量）
     发设备 ping（0x28）；设备信息未完成前约每 10 ms 重试 ping，完成后约每秒 ping
     并约每秒发一次 ELRS 状态请求（参数 0 写 0，0x2D）。模块回给 helper 的
     0x29/0x2B/0x2D/0x2E/0x7B/0x7C（目的地址 0xEA）只喂给 `crsf_driver`，不再转发给
     遥控器；正常模块遥测仍回传。遥控侧 200 ms 无帧且模块还没应答过时，每 100 ms
     连发 16 帧 ping 产生足够 RX 边沿，触发模块 ELRS autobaud 切到 3.75 Mbaud；
  7. 设置/CONFIG 会话（本地长按中键或 BLE CONFIG）不暂停转发：参数读写
     （0x2C/0x2D，首字节 0xEE 对齐 EdgeTX Lua）、UID/绑定短语 MSP、RX Model ID 查询
     与 model ID/状态/ping 一起由同一空隙调度器发送。模块重启或退出会话后会重新
     发送 model ID。模块透传的电池（0x08）、GPS、遥测透传帧也会被动解析
     （见 CRSF2.md 第 7 节）。
- 模块探测：启动或掉线时按 `main/module_link.c` 的候选表轮询（0 号 3.75 M 反相 →
  400k 不反相/反相 → 115200 不反相/反相），每档在总线空隙发 ping，收到两个 CRC
  合法帧即锁定；锁定后 3 秒无有效帧回到探测。TBS 家族下不发送 ELRS 专属帧
  （模型选择、状态请求、绑定短语、RX Model ID）。
- UI 固定为 `SC_DEVICE` 主界面；监视首页长按 DOWN 5 s 并确认 `ENTER OTA UPDATE`
  后以粒子转场进入 OTA WiFi 页并打开热点，页面空闲时按 CENTER 关闭或检测到模块连接时自动退出。
- 日志（`read` 打开）每 3 s 输出一行 `BRG r= ev= bad= fwd= fail= m= crc= tx=
  tf= drop= per= q=`：两侧有效帧数、RMT 收到的突发数与解码失败数、转发失败、
  模块帧/CRC 错、回传发送数、回传队列丢弃、学习到的周期和队列长度。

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

固件把背景图、字体和菜单顺序放在一个**独立的数据分区**里，换主题不需要重新编译固件。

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
