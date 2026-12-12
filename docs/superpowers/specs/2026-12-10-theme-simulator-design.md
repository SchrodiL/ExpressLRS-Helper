# ELRS Helper 主题编辑器与模拟器 — 设计文档

日期：2026-12-10
状态：待审批

## 1. 意图与原因

现在的 V2 固件界面完全写死在 `main/v2/v2_ui.c`（5788 行）：背景是纯黑、只有一套 5×7 点阵字体、主界面页序和 QUICK 页行序硬编码。玩家想换个二次元壁纸、换字体、按自己习惯重排菜单，只能改 C 代码再重新编译。

目标：给玩家一个**零安装的浏览器工具**，导入背景图 / 动图 / 字体，实时看到 240×135 屏幕上的真实效果，调整菜单顺序，然后**点一下直接烧进设备**。

关键约束（来自项目所有者）：

- 以烧录为主，改动不频繁，不需要运行时热加载
- 可编辑的只有三样：**背景、字体、菜单顺序**
- 菜单项本身固定，就是 ELRS 暴露的那套参数，不能增删定义
- 动画优先做 **A 方案（帧序列）**，B 方案（分层骨骼）作为后续阶段
- 编辑、预览、烧写要做在同一个工具里

## 2. 目标 / 非目标

### 目标

1. 素材与固件代码解耦：换壁纸/字体/菜单顺序**不重新编译**，只重写一段 flash
2. 浏览器内所见即所得预览，像素级对齐 `v2_display.c` 的绘制规则
3. 浏览器通过 WebSerial 直接烧写素材分区
4. 帧序列动画可导入、可预览、可在设备上播放
5. 素材缺失或损坏时，固件回退到当前硬编码外观，不黑屏不崩

### 非目标

- 不支持真正的 Live2D / Cubism `.moc3`（C3 无 FPU、无 PSRAM、图集尺寸远超 flash，且格式闭源）
- 不支持运行时从 SD 卡 / 网络加载素材
- 不支持中文字库（界面文案全英文，ASCII 32–126 足够）
- 不支持在设备上编辑素材（编辑只在浏览器里）
- 不改动 CRSF 协议层、参数解析层、OTA 固件升级逻辑

### 反目标（即使技术上做成了也算失败）

- 玩家必须装 Python / ESP-IDF 才能换壁纸
- 加一张图就吃掉 app 分区，导致以后加功能没空间
- 预览效果和真机不一致（字号、字宽、位置对不上）
- 素材写坏后设备变砖或黑屏

## 3. 硬件与预算（实测数据）

ESP32-C3，4MB flash，无 PSRAM，SRAM 400KB，无 FPU（RV32IMC）。

分区表现状（`partitions.csv`）：

| 分区 | 偏移 | 大小 |
|---|---|---|
| nvs | 0x9000 | 24KB |
| otadata | 0xF000 | 8KB |
| phy_init | 0x11000 | 4KB |
| ota_0 | 0x20000 | 1.625MB |
| ota_1 | 0x1C0000 | 1.625MB |
| **空闲** | **0x360000** | **640KB** |

新增 `assets` 分区：`0x360000`，大小 `0xA0000`（640KB），类型 `data`，子类型 `0x40`（`ESP_PARTITION_SUBTYPE_ANY`）。用 `esp_partition_mmap` 只读映射，不占 RAM 堆，不需要文件系统。

RAM 现状（实测，2026-12-10 Task 5 构建输出）：静态 DRAM 已用 **293,276 / 321,296 字节，仅剩 28,020 字节**；运行时堆约 **99,760 字节**可用。全屏帧缓冲 `s_fb` 已占 64.8KB。

**因此背景/动画的索引缓冲不能放静态区**——32.4KB 的静态数组会让 `dram0_0_seg` 溢出 4,560 字节（实测）。改为**首次使用时从堆分配、无背景时不分配**：

| 项 | 位置 | 大小 |
|---|---|---|
| 背景解码缓冲（240×135 @ 8bpp 索引） | 堆，按需分配 | 32.4 KB |
| 动画当前帧 | 与背景缓冲**共用同一块** | 0 |
| 字体图集 | flash mmap 直接读 | 0 |
| 主题配置结构 | 静态 | < 1 KB |

即峰值多占约 **32.4 KB 堆**，静态区不增长。动画与背景共用缓冲的前提是同一场景不会同时需要两者——Task 9 必须遵守。

## 4. 资源容器格式

单个 `assets.bin`，小端，全部条目 4 字节对齐。

```c
#define V2_ASSET_MAGIC   0x41524C45  // "ELRA"
#define V2_ASSET_VERSION 1

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t entry_count;
    uint32_t total_len;      // 含头部
    uint32_t crc32;          // 覆盖除本字段外的整个文件（[0..12) + [16..total_len)）
    uint32_t reserved[3];
} v2_asset_header_t;         // 28 字节，crc32 位于偏移 12

typedef struct {
    uint8_t  type;       // 见下
    uint8_t  format;     // 像素格式 / 字体格式
    uint16_t flags;
    uint32_t offset;     // 相对文件起始
    uint32_t length;
    uint16_t width;
    uint16_t height;
    uint16_t frame_count; // 静态图为 1
    uint16_t fps_x10;     // 动画帧率 ×10
    char     name[16];
    uint32_t reserved;
} v2_asset_entry_t;      // 40 字节，字段偏移固定（name=20, reserved=36）

typedef enum {
    V2_ASSET_THEME = 0,   // 主题配置（菜单顺序、配色、页面→背景映射）
    V2_ASSET_FONT  = 1,   // 点阵字体图集
    V2_ASSET_IMAGE = 2,   // 静态背景
    V2_ASSET_ANIM  = 3,   // 帧序列动画
} v2_asset_type_t;

typedef enum {
    V2_FMT_RGB565 = 0,    // 未压缩，调试用
    V2_FMT_PAL8   = 1,    // 8bpp + 256 色调色板
    V2_FMT_PAL4   = 2,    // 4bpp + 16 色调色板
    V2_FMT_PAL8_RLE = 3,
    V2_FMT_PAL4_RLE = 4,
} v2_asset_format_t;
```

**为什么用调色板而不是 RGB565**：RGB565 单张 64.8KB，只能放 8 张。4bpp + RLE 平均 5–8KB，能放 70+ 张。二次元立绘做 16 色调色板会有色带，所以给 8bpp（256 色）作为默认，4bpp 作为"我要更多张"的选项。格式由编辑器在导出时按画质/体积自动选，玩家也可以手动指定。

**调色板条目数存在 `entry.flags` 里**（2026-12-10 Task 4 评审后确定）：`flags = 0` 表示名义值（PAL8/PAL8_RLE 为 256，PAL4/PAL4_RLE 为 16），非 0 表示实际条目数，最大不超过名义值。载荷必须至少容纳 `flags * 2` 字节的调色板。**不允许**按载荷长度推断条目数——RLE 和多帧情况下推断会失准，且会掩盖被截断的文件。

| `scene_bg[scene]` 的取值（uint8） | 含义 |
|---|---|
| `0xFF` | 无背景（默认） |
| `0x00..0x7F` | 第 N 张**静态图** |
| `0x80 \| n`（n = 0..0x7F） | 第 N 段**动画** |

高位区分命名空间是必要的：`v2_assets_find()` 按类型计数，若不加区分，同一个索引会同时选中第 N 张图和第 N 段动画。

**RLE 帧格式**：每一帧（**包括第 0 帧**）都以 4 字节小端长度前缀开始，随后是该帧的 `[count][value]` 流。不存在"第 0 帧无前缀"的特例。

### 主题配置内容（`V2_ASSET_THEME` 的 payload）

```c
typedef struct {
    uint8_t  version;
    uint8_t  page_count;
    uint8_t  quick_rows;
    uint8_t  reserved;
    // 主界面页序：SC_DASH / SC_LINK / SC_SCOPE / SC_HOPS / SC_DEVICE / ...
    uint8_t  page_order[16];
    // 每个场景用哪张背景（条目索引，0xFF = 无背景）
    uint8_t  scene_bg[SC_COUNT];
    // 每个场景的背景不透明度 0..255（暗化层，保证文字可读）
    uint8_t  scene_dim[SC_COUNT];
    // QUICK 页行序
    uint8_t  quick_row_order[8];
    // 配色
    uint16_t color_bg;
    uint16_t color_panel;
    uint16_t color_accent;
    uint16_t color_alert;
    uint16_t color_text;
    uint16_t color_text_dim;
} v2_theme_cfg_t;
```

### 字体格式（`V2_ASSET_FONT` 的 payload）

```c
typedef struct {
    uint8_t  version;
    uint8_t  glyph_h;        // 行高，如 12
    uint8_t  baseline;
    uint8_t  first_char;     // 32
    uint16_t glyph_count;    // 95 (32..126)
    uint8_t  bpp;            // 1 / 2 / 4
    uint8_t  reserved;
    uint32_t bitmap_offset;  // 相对 payload 起始
    // 紧跟 glyph_count 个 glyph 记录
} v2_font_hdr_t;

typedef struct {
    uint16_t bitmap_off;     // 相对 bitmap 区
    uint8_t  width;
    uint8_t  advance;        // 比例字体关键：每字形独立步进
    int8_t   bearing_x;
    int8_t   bearing_y;
    uint8_t  reserved;
    uint8_t  pad_;           // 结构体尾部填充，sizeof == 8
} v2_glyph_t;                // 8 字节（不是 7）

// 头部 sizeof == 12：version@0, glyph_h@1, baseline@2, first_char@3,
// glyph_count@4, bpp@6, reserved@7, bitmap_offset@8
// 字形 sizeof == 8：bitmap_off@0, width@2, advance@3, bearing_x@4,
// bearing_y@5, reserved@6, pad@7
```

**字形行序**：按列存，**MSB 优先**——第 `c` 列的第 `r` 行占从该列首字节最高位起第 `r*bpp` 位开始的 `bpp` 位字段。**这与内置 5×7 表相反**（内置是 LSB 优先，第 `r` 位）。这个差异必须在头文件里写明，否则 TTF 烘焙器会产出上下镜像的字。

**`glyph_h` 必须为 7**：界面所有文字都以 7px 字身整数倍缩放排版。允许 12px 字身会在 scale 1 下直接改变所有布局，并与同字符串内回退到内置字形（7px）的文字基线错位。想要更大字号请用 `scale` 参数（2–6），不要提高字身高度。`baseline` 保留，必须填 7。

**宽度公式**：`text_width = Σadvance − advance_last + width_last × pixel_w(scale)`。对内置 5×7 这与旧公式 `n*advance − pixel_w` 数值完全相同（因为 advance_last − width_last×pixel_w 恰好等于 pixel_w）；对比例字体才不会出现右侧空隙或溢出。

95 个字形 × 8B = 760B 索引，12px 4bpp 位图约 4KB。**一套字体 < 5KB**，可以内置 3–4 套，再加玩家自定义。

关键改动：`v2_display.c` 现在的 `text_advance(scale)` 返回写死的 `CHAR_ADVANCE * scale`。要改成查 `v2_glyph_t.advance`，这样才能做比例字体。同时保留旧 5×7 点阵作为"无素材时的回退字体"。

**必须复刻的渲染怪癖**（否则预览与真机不一致）：

1. `scale == 1` 时每个字形像素横向拉成 **2 px**（`text_pixel_w()`），因为这块屏会丢 1 px 宽竖线。编辑器画布必须照做。
2. `scale == 1` 时纵向仍是 1 px（`text_pixel_h()` 返回 1），所以小字是"横向加粗"而不是等比放大。
3. `v2_display_text_width()` 的宽度是 `n * advance - last_pixel_w`，即**减去最后一个字的像素宽**，不是减 advance。这个细节影响所有右对齐和居中计算。
4. 字形位图按**列存**（`g[col]` 的 bit `row` 为 1 表示该点亮的），不是行存。新字体图集沿用列存，避免改渲染循环。

## 5. 固件侧改动

| 文件 | 改动 |
|---|---|
| `partitions.csv` | 尾部加 `assets` 分区 |
| `main/v2/v2_assets.h/.c`（新） | 打开分区、`mmap`、校验 magic/CRC、按类型查找条目、暴露只读指针、预算统计 |
| `main/v2/v2_draw_bg.c/.h`（新） | 调色板解码、RLE 解压、`blit` 到帧缓冲、暗化叠层、动画帧推进 |
| `main/v2/v2_font.c/.h`（新） | 字体图集解析、比例 advance 查询、glyph 渲染到帧缓冲 |
| `main/v2/v2_theme.c/.h`（新） | 主题配置解析、页序/行序/配色查询，无素材时返回硬编码默认值 |
| `main/v2/v2_display.c` | `text_advance` / `text_width` 改走字体层；新增 `v2_display_blit_*` |
| `main/v2/v2_ui.c` | `draw_scene()` 前铺背景；`rebuild_menu` 后按主题重排；QUICK 行序读配置；配色改用主题变量 |
| `main/v2/v2_config.h` | 增加 `V2_ASSETS_PARTITION` 等常量 |

**回退策略**：`v2_assets_init()` 失败（分区不存在 / magic 错 / CRC 错）时置全局标志，所有查询函数返回内置默认值。**没有 assets 分区的旧固件镜像照样能启动并正常工作**，只是外观是现在这个样子。

**渲染流程**（每帧）：

1. 若当前场景有背景：解码一次到 16.2KB 后备缓冲（仅场景切换时），之后每帧 blit
2. 若有动画：按 `fps_x10` 和 `now_ms()` 算当前帧索引，只解码变化的那一帧
3. 叠暗化层（`scene_dim`）
4. 照旧绘制面板/文字/图表

动画只在角色占据的区域重绘，复用现有的脏条带刷新（`v2_display_flush_strip`）。全屏动画按 10–15fps 跑；局部动画可以更高。

## 6. 浏览器编辑器

单页应用，`tools/simulator/index.html` + `app.js` + `style.css`，无构建步骤，双击打开或挂 GitHub Pages。

**布局**

```
┌─────────────┬──────────────────────┬──────────────┐
│ 素材列表    │   240×135 画布       │  属性面板    │
│ + 拖拽导入  │   （4× 放大预览）    │  菜单顺序    │
│             │                      │  字体/字号   │
│             │  播放/暂停 帧率      │  背景分配    │
├─────────────┴──────────────────────┴──────────────┤
│ 预算条: ████████░░ 312/640 KB     [连接设备][烧写] │
└────────────────────────────────────────────────────┘
```

**画布渲染**：用 Canvas 2D，把 `v2_display.c` 的绘制原语（`fill` / `rect` / `hline` / `text` / `seg_bar` / `draw_graph` …）在 JS 里重新实现一份。这是必须的重复实现，但换来像素级预览。为避免两边漂移，加一个**黄金图对比测试**：固件侧渲染几个固定场景输出 PNG，编辑器渲染同样场景，逐像素比对。

**导入支持**

| 类型 | 格式 | 处理 |
|---|---|---|
| 静态背景 | PNG / JPG / WebP | 缩放到 240×135（可选 cover/contain/stretch），量化到调色板 |
| 动画 | GIF / PNG 序列 / WebM / MP4 | 抽帧，统一缩放到 240×135，逐帧量化 |
| 字体 | TTF / OTF / WOFF | opentype.js 解析，按字号烘焙成点阵图集 |

**导出产物**

1. `assets.bin` — 直接烧写的二进制
2. `assets_preview.json` — 调试用，列出条目和预算
3. `theme_config.h` — 可选，给想编译进固件的人

**烧写**：`esptool-js`（CDN 单文件版），`writeFlash` 只写 `0x360000` 起始的 `assets.bin`，`flashMode: dio`、`flashFreq: 80m`、`flashSize: 4MB`、`eraseAll: false`、`compress: true`。C3 的 USB-Serial-JTAG 支持自动进下载模式，不需要按键。

**量化算法**：中位切分（median cut）生成调色板，再做 Floyd–Steinberg 抖动可选。RLE 用简单的 `[count][value]` 对，count 最大 255。

## 7. 阶段划分

| 阶段 | 内容 | 可验收 |
|---|---|---|
| **1. 基础设施** | 分区表、`v2_assets`、容器格式、回退策略、固件能编译能跑 | 烧一个空 assets 分区，设备行为不变 |
| **2. 静态背景** | 调色板解码、blit、暗化、`draw_scene` 接入、编辑器画布+导入+烧写 | 换一张壁纸，真机显示 |
| **3. 字体** | 字体图集、比例 advance、`v2_display` 改造、编辑器 TTF 烘焙 | 换字体，真机字宽变化 |
| **4. 菜单顺序** | 主题配置、页序/行序重排、编辑器拖拽排序 | 重排后真机顺序变化 |
| **5. 帧序列动画** | 动画条目、帧解码、播放循环、编辑器 GIF/视频导入 | 动图在真机播放 |
| **6. 打磨** | 黄金图对比测试、预算条、错误提示、文档 | 预览与真机一致 |

每个阶段独立可验收，可以中途停。

## 8. 已确认的默认值（2026-12-10 由项目所有者批准）

| 项 | 决定 |
|---|---|
| 1. 量化色深 | 默认 **8bpp**（256 色），玩家可切 4bpp |
| 2. 缩放策略 | 默认 **cover**，可选 contain / stretch |
| 3. 动画上限 | **64 帧**（保险丝，真实约束是预算条） |
| 4. 内置字体 | **3 套**（等宽 / 比例无衬线 / 比例衬线） |
| 5. 编辑器语言 | **中英双语**（可切换，默认跟随浏览器语言） |
| 6. 黄金图测试 | **做**（host gcc 渲染 PNG，与编辑器输出逐像素比对） |
| 7. 阶段顺序 | 按 1→6 顺序推进，每阶段独立可验收 |

## 9. 风险

| 风险 | 应对 |
|---|---|
| 编辑器预览与真机不一致 | 黄金图逐像素比对，CI 跑 |
| 素材写坏导致黑屏 | CRC 校验 + 失败回退内置外观 |
| 调色板量化在二次元立绘上色带明显 | 默认 8bpp；提供抖动选项；文档说明取舍 |
| C3 解码性能不足 | 只解码脏区域；实测后再调；必要时降到 4bpp |
| `v2_ui.c` 5788 行改动面大 | 新增文件承担新逻辑，`v2_ui.c` 只做接入点修改 |
| 浏览器不支持 WebSerial（Firefox/Safari） | 明确要求 Chrome/Edge；提供"仅导出"降级路径 |

## 10. 实施期修订（2026-12）

评审推翻或收窄了以下几处，以最终代码为准：

| 项目 | 修订 |
|---|---|
| 主题第 4 字节 | 由保留字节改为 **`font_index`**，`0xFF` = 内置字体。开机在第一次绘制前安装。 |
| 行顺序编辑 | **不做**。固件对 6 个快捷页共用一套 `quick_row_order`，按位置取前 N 个；而各页行数不同（3/3/3/4/5/8），任何按页重排都会让别的页丢行。可自定义的菜单顺序只有**页序**。`quick_rows` 固定导出 8，避免截断。 |
| 字体预览 | 240×135 预览使用**内置 5×7**字形；导入的字体只在设备上生效。字身固定 7 px，2/4 bpp 无意义（固件对非零字段画实心色），编辑器只烘焙 1 bpp。 |
| 场景预览精度 | **绘制原语**与固件逐字节一致（黄金图门禁）；各页面排版是**代表性还原**，不是逐像素复刻。 |
| `scene_bg` 命名空间 | 图片与动画**按类型分别计数**（`0x00..0x7F` 第 N 张图，`0x80|n` 第 N 段动画）。字体不占任何背景命名空间。 |
| 工程持久化 | 导出 `assets.bin`；工程自动保存在 `localStorage`（打包后的条目 + 全部分配），刷新后恢复。 |
| `v2_assets_data` 边界 | 同时受容器 `total_len` 与映射长度约束，短写入不会暴露旧尾部数据。 |
