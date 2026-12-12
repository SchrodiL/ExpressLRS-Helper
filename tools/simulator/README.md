# ELRS Helper 主题编辑器（浏览器）

给 V2 板做背景图、字体和菜单顺序，实时预览，然后直接烧进设备。
不需要安装任何东西，不需要 ESP-IDF。

- 目标固件：`main/v2/`（ESP32-C3 + ST7789 240×135）
- 主题素材存在独立的 `assets` 分区（`0x360000`，640 KB），**换主题不需要重编译固件**

## 运行

浏览器不允许从 `file://` 加载 ES 模块，所以要起一个本地静态服务（任选其一）：

```powershell
# 有 Python
cd tools/simulator
python -m http.server 8000
```

```powershell
# 有 Node
cd tools/simulator
npx --yes serve -l 8000
```

然后打开 <http://localhost:8000>。用 **Chrome 或 Edge**（WebSerial 必需）。

## 能做什么

| 项目 | 说明 |
|---|---|
| 背景图 | PNG / JPEG，自动缩放到 240×135，量化到 8 位调色板 + RLE |
| 动画 | GIF（最多 64 帧），所有帧共用一套调色板，避免闪色 |
| 字体 | TTF / OTF，烘焙成 7 px 点阵，比例宽度 |
| 菜单顺序 | 6 个快捷页的轮播顺序，以及每页最多 8 行的行序 |

**字号说明**：字身固定 7 px，因为固件所有排版都按 7 px 的整数倍算。想要大字用 `scale`（2–6），不要指望导入更大的字身——固件会拒绝。

**关于 2/4 bpp**：固件对非零点阵一律画实心色，不做抗锯齿，所以编辑器固定烘焙 1 bpp。

## 预算

底部有一条 640 KB 的预算条，实时显示用量。参考大小：

| 内容 | 大约 |
|---|---|
| 主题配置 | 0.1 KB |
| 一张静态背景（8bpp + RLE） | 10–20 KB |
| 一帧动画（4bpp + RLE，同一套调色板） | 6–15 KB |
| 一套字体（95 字形，1 bpp） | ~1 KB |

## 烧写

1. USB 接上设备的 D−/D+（H1 第 7/8 孔）并给板子供电
2. 点 **烧写**，在弹窗里选串口

只写 `0x360000` 起的素材分区，不碰固件。写完自动复位。

**前提**：设备必须已经烧过一次带新分区表的固件。OTA 不会重写分区表，所以只通过 OTA 升级过的机器看不到 `assets` 分区——需要整片 USB 烧录一次。

ESP32-C3 的 USB-Serial-JTAG 能自动进下载模式，正常情况**不需要**短接 IO9。只有在固件把 GPIO18/19 挪作他用或芯片没跑起来时，才需要手动进下载模式。

## 固件里对应的东西

| 模块 | 作用 |
|---|---|
| `main/v2/v2_assets.c` | 分区映射、容器校验（magic/CRC/边界）、按类型查找 |
| `main/v2/v2_image.c` | 调色板 + RLE 解码、dim 混合、blit |
| `main/v2/v2_font.c` | 7 px 点阵字体图集，回退到内置 5×7 |
| `main/v2/v2_theme.c` | 页序、行序、每场景背景与暗化 |
| `main/v2/v2_anim.c` | 动画帧索引（时间 → 帧号，带钳制） |

**素材缺失或损坏时，固件回退到原来的黑底界面**，不会黑屏也不会崩。

## 格式约定（两端必须一致）

容器 28 字节头 + 40 字节条目：

- magic `0x41524C45`（"ELRA"），version 1，小端
- CRC32（IEEE 802.3，反射，初值 `0xFFFFFFFF`，末尾取反）覆盖 `[0..12)` + `[16..total_len)`，即跳过 `crc32` 字段本身
- 已知答案：`crc32("123456789") == 0xCBF43926`

图像条目：

- 载荷 = 调色板（RGB565 小端）+ 索引数据
- `flags` 存**实际调色板条目数**，`0` 表示名义值（PAL8 为 256，PAL4 为 16）
- PAL4 每字节两个像素，**低半字节在前**
- RLE = `[count][value]` 对
- **每一帧（包括第 0 帧）都以 4 字节小端长度前缀开始**

字体条目：

- 头 12 字节：version 1、`glyph_h` **必须 7**、`baseline` **必须 7**、first_char、glyph_count、bpp、reserved、bitmap_offset
- 字形记录 8 字节：bitmap_off u16、width、advance、bearing_x、bearing_y、reserved、pad
- 点阵按列存、**MSB 优先**（与内置 5×7 的 LSB 优先相反）
- `advance` 必须非 0

主题条目（90 字节）：

- 偏移 0–3：version、page_count、quick_rows、reserved（必须 0）
- 4–19：`page_order[16]`（快捷页索引 0–5）
- 20–44：`scene_bg[25]`
- 45–69：`scene_dim[25]`
- 70–77：`quick_row_order[8]`
- 78–89：六个 u16 颜色

`scene_bg` 的编码：

| 值 | 含义 |
|---|---|
| `0xFF` | 无背景 |
| `0x00–0x7F` | 第 N 张静态图 |
| `0x80 \| n` | 第 N 段动画 |

这个命名空间是必要的：`v2_assets_find()` 按类型计数，不加区分的话同一个索引会同时命中第 N 张图和第 N 段动画。

## 测试

```powershell
# 全部 host 检查：固件逻辑 + 编辑器单测 + 跨语言互通 + 黄金图
powershell -File tools/tests/run_all.ps1

# 浏览器端到端（需要 Chrome + Python）
powershell -File tools/tests/browser-smoke.ps1
```

其中**跨语言互通测试**最关键：Node 用浏览器端代码打包一个容器，再让真实的 `v2_assets.c` / `v2_theme.c` / `v2_image.c` / `v2_font.c` 解析它。两边各自的单测都过、但字节理解不一致的情况，只有这个测试能抓到。

**黄金图测试**把同一份绘制脚本分别喂给真实的 `v2_display.c`（host 编译）和编辑器的 `raster.js`，逐字节比较 240×135 帧缓冲。

## 已知限制

- 只支持 Chrome / Edge（WebSerial 与 `ImageDecoder`）
- 界面文字只有英文可换字体；内置字体只覆盖 ASCII 32–126，**不支持中文**（界面文案本来就是英文）
- 固件里 `SC_DASH` / `SC_LINK` / `SC_SCOPE` / `SC_HOPS` 四页目前不可达，编辑器因此不提供它们的预览
- 动画在 flow-only 快速路径下仍会按 33 ms 刷新，不会冻结，但帧率上限约 30 fps
