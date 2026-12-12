# ExpressLRS Helper (ESP32-C3)

一块串在遥控器和高频头之间的 ESP32-C3 小设备：240×135 屏幕、五向键、一个主机/旁路拨动开关。
它用单线半双工 CRSF 当"遥控器"去读写 ELRS 高频头的参数，也能在旁路档只监听、不解码发送。

## 目录

| 路径 | 内容 |
|---|---|
| `main/` | CRSF 驱动、参数解析、半双工 UART、WiFi OTA |
| `main/v2/` | 板级代码：ST7789 屏、五向键、界面状态机、主题 |
| `tools/simulator/` | 浏览器主题编辑器（背景 / 字体 / 菜单顺序 + 直接烧写） |
| `tools/tests/` | host 测试：固件逻辑、跨语言互通、黄金图、浏览器冒烟 |
| `docs/` | 设计文档、实施计划、接线图 |

## 构建

需要 ESP-IDF **v5.4**。工程路径必须是纯 ASCII（中文路径会让 ccache 和 kconfgen 失败）。

```powershell
$env:IDF_TOOLS_PATH="C:\esp\espressif"
$env:IDF_PATH="C:\esp\esp-idf"
& $env:IDF_PATH\export.ps1
idf.py build
idf.py -p COMx flash monitor
```

烧录与首次上电的硬件细节见 [HARDWARE.md](HARDWARE.md)。

## 测试（不需要板子）

```powershell
powershell -File tools/tests/run_all.ps1
```

包含四层：

1. **固件逻辑**（gcc）：容器格式与 CRC、图像解码、字体图集、主题配置
2. **编辑器单测**（node）：打包、量化、绘制原语、动画、字体烘焙
3. **跨语言互通**：Node 打包 → 真实固件解析器加载，验证 C 与 JS 字节一致
4. **黄金图**：同一份绘制脚本分别跑真实 `v2_display.c` 和编辑器 `raster.js`，逐字节比对

浏览器端到端另有 `powershell -File tools/tests/browser-smoke.ps1`（需要 Chrome + Python）。

## 文档

- [HARDWARE.md](HARDWARE.md) — 引脚、烧录、供电、CRSF 电平、`assets` 分区
- [V2_UI.md](V2_UI.md) — 界面页面、按键、主题定制
- [tools/simulator/README.md](tools/simulator/README.md) — 主题编辑器用法与素材格式
- [CRSF_PARAM_ANALYSIS.md](CRSF_PARAM_ANALYSIS.md) — CRSF 参数协议解析
- [CRSF2.md](CRSF2.md) — PL18 Ultra 的 CRSF2 物理层差异
