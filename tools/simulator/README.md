# ELRS Helper 主题编辑器（可安装网页）

给 V2 板做背景图、字体和菜单顺序，实时预览，然后直接烧进设备。
不需要安装任何东西，不需要 ESP-IDF。

- 目标固件：`main/v2/`（ESP32-C3 + ST7789 240×135）
- 主题素材存在独立的 `assets` 分区（`0x360000`，640 KB），**换主题不需要重编译固件**

## 安装（推荐）

打开 <https://schrodil.github.io/ExpressLRS-Helper/>，点右下角 **安装**，浏览器会把它装成本地应用。
装好之后**完全离线可用**：所有代码、字体烘焙库和烧写库都在应用自己的缓存里，断网照样能导入素材和烧写。

从桌面或开始菜单启动即可，不再需要起本地服务。

## 本地运行（改代码时）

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
| 菜单顺序 | 6 个快捷页的轮播顺序——**直接拖动页面缩略图**调整，不是拖标签 |

**行顺序不可自定义**：固件对 6 个快捷页共用一套 `quick_row_order`，按位置取前 N 个；而各页行数是 3/3/3/4/5/8，任何按页重排都会让别的页丢行。所以编辑器只提供**页序**，导出的行序始终是恒等 `0..7`、`quick_rows` 固定 8，与原生界面一致。

**字号说明**：字身固定 7 px，因为固件所有排版都按 7 px 的整数倍算。想要大字用 `scale`（2–6），不要指望导入更大的字身——固件会拒绝。

**预览的字形**：240×135 预览用的是固件内置的 5×7 字体。导入的字体**在设备上生效**（主题里记字体序号，开机安装），预览不会替换字形——所以字体的实际效果要烧进设备才能看到。字宽是比例宽度，窄字母不占满一格。

**布局精度**：预览的**绘制原语**与固件逐字节一致（见下面的黄金图测试），但`scenes.js` 里各页面的排版是**代表性还原**，不是逐像素复刻 `v2_ui.c`。壁纸的观感可信，个别文字的落点可能与真机差一两个像素。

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
# 全部 host 检查：固件逻辑 + 编辑器单测 + 跨语言互通 + 黄金图 + 离线可用性
powershell -File tools/tests/run_all.ps1

# 浏览器端到端（需要 Chrome + Python）
powershell -File tools/tests/browser-smoke.ps1
```

其中**跨语言互通测试**最关键：Node 用浏览器端代码打包一个容器，再让真实的 `v2_assets.c` / `v2_theme.c` / `v2_image.c` / `v2_font.c` 解析它。两边各自的单测都过、但字节理解不一致的情况，只有这个测试能抓到。

**黄金图测试**把同一份绘制脚本分别喂给真实的 `v2_display.c`（host 编译）和编辑器的 `raster.js`，逐字节比较 240×135 帧缓冲。

**离线测试**（`tools/tests/pwa-offline.mjs`）走 DevTools 协议：加载页面、等服务线程激活、逐个核对缓存条目，然后**关掉服务器并清空 HTTP 缓存**再重新打开。它必须真的能从缓存启动才算通过——否则"可安装"只是个空承诺。

配套的三个测试各自守住一种"通过了但其实坏了"的情形：

| 测试 | 守住什么 |
|---|---|
| `pwa-update.mjs` | 部署后已安装的客户端真能拿到新版本（读 CacheStorage 里的实际字节，不是读浏览器缓存） |
| `pwa-poison.mjs` | 服务器临时 5xx 不会覆盖掉好的离线副本 |
| `pwa-cache-isolation.mjs` | 清理缓存时不误删同源下其它应用的数据 |
| `html-freshness-control.mjs` | 部署能到达 `index.html` 本身，不只是 JS 模块；带"无服务工作线程"的对照 |

`check-shell.mjs` 是静态检查，`check-shell.mutations.mjs` 证明它确实会拒绝坏情况（20 个变异样本，缺文件、漏预缓存、七种远程加载、清单非法）。

## 发布

推送到 `main` 且改动落在 `tools/simulator/**` 时，`.github/workflows/pages.yml` 会把该目录发布到 GitHub Pages。

工作流有两条前置检查，任何一条失败都不会发布：

1. `sw.js` 的预缓存清单里每个文件都必须存在（防止改名后出现"半个离线应用"）
2. 页面和脚本不得引用任何远程 URL（否则断网即废）

**首次发布前需要仓库所有者在 Settings → Pages 里把 Source 设为 "GitHub Actions"**，否则工作流会因 Pages 未启用而失败（`configure-pages` 默认不会自动开启，而自动开启需要一个有 Pages 写权限的 PAT，不能用 `GITHUB_TOKEN`）。

改动 `tools/simulator` 下的**文件内容**不需要动 `CACHE_NAME`——服务工作线程用 stale-while-revalidate，下次启动会自动换成新内容。只有**增删了被预缓存的文件**（改了 `sw.js` 里的 `SHELL` 列表）才需要把 `CACHE_NAME` 加一，因为旧缓存里会残留已删除的条目。

## 已知限制

- 只支持 Chrome / Edge（WebSerial 与 `ImageDecoder`）
- 界面文字只有英文可换字体；内置字体只覆盖 ASCII 32–126，**不支持中文**（界面文案本来就是英文）
- 固件里 `SC_DASH` / `SC_LINK` / `SC_SCOPE` / `SC_HOPS` 四页目前不可达，编辑器因此不提供它们的预览
- 动画在 flow-only 快速路径下仍会按 33 ms 刷新，不会冻结，但帧率上限约 30 fps
