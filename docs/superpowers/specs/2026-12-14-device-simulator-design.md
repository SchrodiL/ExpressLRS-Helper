# 设备模拟器（真实固件 wasm）设计文档

日期：2026-12-14
状态：待实现
分支：`feature/theme-app`

## 1. 问题

主题编辑器当前用 JS 重写了一遍固件 UI（`tools/simulator/js/raster.js` + `scenes.js`），只能画 7 张**代表性静态页面**。它没有按键、没有过渡动画、也没有固件真实的页面跳转逻辑。用户的原话是"需要能模拟五维按键 让我直接模拟操作现实里的模块 包括动画什么的"——即要求能**操作**并看到**真实动画**。

JS 重写永远做不到这一点：它必须把 `v2_ui.c` 里 5648 行状态机、346 处颜色、20 步溶解过渡、按键去抖/长按/连发全部重新实现一遍，而且每一次固件改动都会让它漂移。

## 2. 关键发现（已实测，非推测）

本次调研用 Zig 把**真实固件源码**编译成 wasm 并在 Node 里运行，得到三个决定架构的事实：

### 2.1 真实固件 UI 可以脱离 ESP-IDF 运行

9 个源文件（`v2_ui.c`、`v2_display.c`、`v2_font.c`、`v2_theme.c`、`v2_image.c`、`v2_anim.c`、`v2_assets.c`、`v2_key.c`、`qrcodegen.c`）加上 `crsf_params.c`，用一组约 17 个桩头文件即可编译成 **108 KB** wasm，并正确渲染出设备首页与 RF MODE 快捷页。它画的不是模仿品：`ELRS 2.4GHz`、`MODEL 12`、`BAUD 3.75M`、`BAND` 选择框、`<PAGE>` 提示全部来自 `v2_ui.c` 本身。

### 2.2 动画只存在于"推送流"，不在帧缓冲里

第一版探针读 `s_fb`（黄金测试用的那个访问器），结果每一页都是**已经完成**的样子，溶解过渡完全看不到。原因：过渡是 `v2_display_flush_strip()` 把逐条带推给屏幕时产生的效果，`s_fb` 里永远是完整的新页面。

**这决定了架构**：模拟器必须记录 `esp_lcd_panel_draw_bitmap()` 的调用，重建"屏幕当前显示什么"，而不是读帧缓冲。实测记录面板后，溶解过程的差异像素数为 `16446 → 9351 → 4743 → 1769 → 0`，橙色撕裂边缘可见。

### 2.3 主题颜色固件从未使用（既有缺陷）

`v2_theme_color_bg()` 等 6 个访问器在 `v2_ui.c` 里**一次都没被调用**。UI 用的是写死的 `V2_BG`/`V2_ORANGE`/`V2_G3` 等宏，共 346 处。也就是说：编辑器打包了颜色、固件解析了颜色、但没人用它。用户已确认要一并修。

### 2.4 无法暂停/恢复 wasm 线程

`setjmp/longjmp` 在 wasm 里不可用（需要 Exception handling 提案）；`SharedArrayBuffer` 需要 COOP/COEP 响应头，GitHub Pages 无法设置。所以"后台线程跑循环、主线程交互"这条路走不通。

替代方案（已验证）：让 `vTaskDelay()` 在虚拟时钟耗尽时调用一个 JS 导入函数抛异常，把控制权交回 JS。循环状态全部在静态变量 `s` 里，所以**重新进入 `v2_ui_task()` 会从中断处继续**。实测：跑到 t=1500 后注入按键、再继续跑，面板依次变为 `37451e22 → 330a849b → b69df52d`，即真正的交互步进。

唯一的源码改动是给一次性启动初始化加个 `static bool booted` 保护，否则重入会把场景重置回 SPLASH。设备上的语义完全不变（`xTaskCreate` 只调用一次）。

### 2.4.1 抛异常会泄漏 wasm 栈指针（必须修，否则几秒后崩溃）

**这是审查发现的致命问题，我实测确认了。** JS 抛出的异常中止了 wasm 调用帧，但**不会恢复 `__stack_pointer` 全局变量**。实测每步泄漏 **1359 字节**，3000 步泄漏 4 MB：

```
step    1  sp=16775856      step 1000  sp=15417216
step    2  sp=16774496      step 2000  sp=14057216
step    3  sp=16773136      step 3000  sp=12697216
```

修法：`__stack_pointer` 是导出全局，JS 在每次步进前后保存/恢复它。被展开的帧的栈空间本来就是死的——真正要保留的状态在 `s` 里。

```js
function run(ms) {
    const saved = ex.__stack_pointer.value;
    try { ex.sim_run(ms); }
    catch (e) { if (!(e instanceof Yield)) throw e; }
    finally { ex.__stack_pointer.value = saved; }
}
```

**已实测**：3000 步后漂移 **0 字节**，且面板哈希与一次跑完仍然逐字节相同（`8ba1cb05`）。这个修复必须写进 `simulator.js` 的步进函数，不能省。

### 2.5 步进与连续运行完全等价

这是架构成立的**决定性证据**，因为浏览器的 `requestAnimationFrame` 不可能给出规则的时间片。同一份按键时间线（CENTER@1500、LEFT@2600、RIGHT@3400、RIGHT@4200，共 8000 ms）用三种方式运行：

| 运行方式 | 面板哈希 | 推送次数 |
|---|---|---|
| 一次跑到 8000 ms | `b69df52d` | 13746 |
| 16 ms 逐帧（144 次调用） | `b69df52d` | 13746 |
| 不规则块（7/31/3/120/16/16/44/9 ms 循环） | `b69df52d` | 13746 |

三者**逐字节相同**。原因是固件所有绘制与动画进度都是虚拟时钟的纯函数（`(now - s.slide_start_ms) * STEPS / SLIDE_MS` 这类），不依赖被调用的次数。因此模拟器可以用任意粒度步进而不产生漂移。

### 2.6 参数树必须注入，否则快捷页只有 `--`

固件按**参数名**匹配（`quick_find_params`、`dashboard_scan`、`refresh_rf_info`），不是按 id。探针初期参数树为空，所以 RF MODE 页的 `BAND` 显示 `--`。手写一份 27 字段的 ELRS 3.x 参数树、通过**真实的 `crsf_params_handle_response()` 解析路径**注入后，`BAND` 显示 `2.4G`。

字段名不能编，必须与 `v2_ui.c` 的 `s_qk_page0..5` 表逐字匹配：`TELEM RATIO`、`SWITCH MODE`、`LINK MODE`、`MAX POWER`、`DYNAMIC`、`FAN THRESH`、`RF BAND`、`PACKET RATE`、`ANTENNA MODE`、`BAND/ENABLE`、`CHANNEL`、`PWR LVL`、`PITMODE`、`ENABLE WIFI`、`ENABLE RX WIFI`、`ENABLE BACKPACK WIFI`、`ENABLE VRX WIFI`、`BLE JOYSTICK`、`BACKPACK`、`DVR REC`、`DVR SRT DLY`、`DVR STP DLY`、`HT ENABLE`、`HT START CHANNEL`、`TELEMETRY`、`VERSION`。

### 2.7 改颜色后，忘记 `v2_theme_init()` 会变成纯黑屏

这是改颜色引入的**新失效模式**，必须知道。改之前 `V2_BG` 是编译期常量 `0x0000`；改之后它读 `v2_theme_color_bg()`，而 `s_cfg` 在 `v2_theme_init()` 之前是全零，于是背景、文字、强调色**全部变成同一个值**，画面纯黑。

我在探针里踩到了：`sim_boot` 漏了 `v2_theme_init()`，splash 之后整屏 `0x0000`。设备上不会发生（`v2_main.c:111` 总会调用它），但这说明**任何绕过 `v2_main.c` 的启动路径都必须照它的顺序来**：assets → theme → font → UI。

这个失效模式也给了我们一个强断言：主题未初始化时画面必须是纯黑，初始化后必须有内容。两者不能同时成立，测试不可能空过。

这是架构成立的**决定性证据**，因为浏览器的 `requestAnimationFrame` 不可能给出规则的时间片。同一份按键时间线（CENTER@1500、LEFT@2600、RIGHT@3400、RIGHT@4200，共 8000 ms）用三种方式运行：

| 运行方式 | 面板哈希 | 推送次数 |
|---|---|---|
| 一次跑到 8000 ms | `b69df52d` | 13746 |
| 16 ms 逐帧（144 次调用） | `b69df52d` | 13746 |
| 不规则块（7/31/3/120/16/16/44/9 ms 循环） | `b69df52d` | 13746 |

三者**逐字节相同**。原因是固件所有绘制与动画进度都是虚拟时钟的纯函数（`(now - s.slide_start_ms) * STEPS / SLIDE_MS` 这类），不依赖被调用的次数。因此模拟器可以用任意粒度步进而不产生漂移。

## 3. 目标 / 非目标

### 目标

1. 浏览器里用**真实固件代码**运行 UI：按键、过渡、页面跳转、动画全部零漂移
2. 五维按键可操作：点击、拖拽方向、键盘方向键 + 回车，长按与连发都走固件自己的时序
3. 编辑器导入的背景图/GIF/字体/页面顺序**立即反映**在模拟器里
4. 保留现有"页面缩略图 + 拖拽排序"的 Mission Control 交互
5. **新增一套参考 ELRS 官方 RC 版设计语言的 UI**，作为**可选主题**，现有黑底橙字保留

### 非目标

- 不模拟 CRSF 串口协议本身。参数树由模拟器注入一份固定快照，因为固件的参数页只读 `crsf_params` 的缓存
- 不模拟 WiFi/BLE/OTA 的真实网络行为，只保留固件在这些页面的显示
- 不做像素级录制回放。模拟器是实时的，不是录像
- 不把 wasm 构建塞进 `run_all.ps1` 的常规路径（见 §7 构建产物入库）
- **不照搬官方 Lua 脚本的代码**。它运行在 EdgeTX 的 LVGL 上，分辨率、字体、控件模型全都不同；参考的是它的视觉语言，不是它的实现

### 反目标（即使技术上能跑也算失败）

- 模拟器与固件出现任何可见差异（那就失去了全部意义）
- 打开编辑器需要联网、需要装 Emscripten、需要开发者环境
- 为模拟器在 `v2_ui.c` 里塞 `#ifdef SIMULATOR` 分支，把固件代码污染成两份
- **新 UI 破坏现有主题**：v1 主题必须继续按原样渲染

## 4. 方案

### 4.0 新增"官方风格"可选 UI

#### 4.0.1 参考的是什么

下载了官方截图（`ExpressLRS/Lua` 仓库 `screenshots/`）作为设计依据：

- **`tool_main.png`**：深蓝标题栏（`EdgeTX / ExpressLRS` + 连接状态），浅色页面，左侧黑色标签，右侧蓝色圆角控件（`250(-108dBm)`、`Std (1:64)`、`Wide`、`Gemini`），一个开关控件，底部三个磁贴（`TX Power (250 Dyn)`、`VTX Admin (R:1)`、`WiFi Connectivity`）
- **`widget_telemetry_fullscren.png`**：深蓝标题栏，`Link Status` 小节，标签/数值双列，警告用橙色（`+17 dB`）
- **`widgets.png`**：`99 LQ %` 大号主数值、进度条、`RSSI -89/-111 dBm`、底部 `PWR 50 mW / TQly 99% / BATT 4S 3.80V`

提取出的设计语言：**深蓝标题栏 + 浅底 + 蓝色控件/数值 + 橙色警告 + 圆角描边控件 + 底部磁贴**。

#### 4.0.2 一个必须承认的硬约束（实测）

我做了原型（`proto_ui.c`，用真实 `v2_display.c` 渲染，三个页面全部出图）并发现三条硬约束：

**约束一：内置字体在 scale 1 时每个字符前进 12 px**（`builtin_advance` 返回 `2 * V2_FONT_BUILTIN_ADV`，即 `2 × 6`），不是 6 px。`v2_font_text_width` 的公式是 `n × 12 - 12 + 10`，所以：

| 字符数 | 宽度 |
|---|---|
| 5 | 58 px |
| 6 | 70 px |
| 7 | 82 px |
| 19 | 226 px |

**约束二：`v2_display_text_clip` 会向下取整并截断。** 它算 `max_chars = (max_x - x) / 12`，超出就写 `...`。所以传一个 4 px 边距会让 6 字符的标签被截成 `TX...`——我的原型真的踩到了。

**约束三：官方布局照搬会溢出。** 官方是 480 px 宽 + 比例字体；这里 240 px + 等宽 12 px/字符。第一版原型直接重叠：`Packet` 标签被 `250` 盖住、`TX Power` 溢出磁贴边界。

因此新 UI 的布局预算（已按原型校准）：

| 元素 | 预算 |
|---|---|
| 标签列 | ≤120 px（10 字符） |
| 数值列 | ≤84 px（7 字符） |
| 磁贴标题 | ≤6 字符（70 px，磁贴内宽 74 px） |
| 行高 | 15 px，5 行 = 75 px |
| 标题栏 | 19 px |
| 底部磁贴 | 74 × 24 px，三个，x = 4 / 83 / 162 |

原型修正后的三个页面：深蓝标题栏 + 浅底 + 蓝色选中胶囊 + 底部磁贴，全部在 240×135 内不溢出。`TX Pwr`（6 字符）、`250Hz`（5 字符）、`Gemini`（6 字符）都完整显示。

#### 4.0.3 主题格式扩展：v2

现有 `v2_theme_cfg_t` 是 90 字节、**没有空余字节**。`version` 字节是扩展点，但把 `ui_style` 插在中间会让所有数组偏移，破坏 v1 兼容。

**方案：`ui_style` 追加在末尾，v2 = 91 字节。**

| 字段 | v1 偏移 | v2 偏移 | 大小 |
|---|---|---|---|
| `version` | 0 | 0 | 1 |
| `page_count` | 1 | 1 | 1 |
| `quick_rows` | 2 | 2 | 1 |
| `font_index` | 3 | 3 | 1 |
| `page_order[16]` | 4 | 4 | 16 |
| `scene_bg[25]` | 20 | 20 | 25 |
| `scene_dim[25]` | 45 | 45 | 25 |
| `quick_row_order[8]` | 70 | 70 | 8 |
| 6 个颜色 | 78 | 78 | 12 |
| **`ui_style`** | — | **90** | **1** |

v1 的 90 字节前缀**逐字节不变**。兼容规则：

- 固件读 `version == 1` 且 `len >= 90`：按 v1 处理，`ui_style` 取默认 0（经典）
- 固件读 `version == 2` 且 `len >= 91`：按 v2 处理
- 旧固件读 v2：`version != 1` → 拒绝 → 回退内置默认。**安全**，不会渲染错乱

`ui_style` 取值：`0` = 经典（黑底橙字，现状），`1` = 官方风格。

#### 4.0.4 实现方式：绘制分派，不复制状态机

新 UI **只换绘制，不换逻辑**。`handle_key`、页面跳转、动画时序、参数读写全部不动。做法：

```c
// v2_ui.c 的每个 draw_xxx 开头分派
static void draw_device(void)
{
    if (v2_theme_ui_style() == V2_UI_STYLE_ELRS) {
        draw_device_elrs();
        return;
    }
    /* 现有实现原样保留 */
}
```

这样：
- 现有外观逐字节不变（`ui_style == 0` 走原路径）
- 新外观可以独立迭代
- 不产生两份状态机

**代价**：`v2_ui.c` 会增加约 400 行绘制代码。可接受——它本来就是 5648 行的绘制文件。

#### 4.0.5 需要新 UI 的页面

优先级从高到低（按用户实际会看到的频率）：

1. `SC_DEVICE`（设备首页）— 主入口
2. `SC_QUICK`（6 个快捷页）— 日常调参
3. `SC_MODEL`（模型 ID / Match）
4. `SC_BINDING` / `SC_KEYPAD`（绑定）
5. `SC_MENU` / `SC_VALUE`（参数树）
6. `SC_PROFILE*`（配置槽）
7. `SC_MON_*`（监听模式）
8. `SC_SPLASH`、`SC_WIFI`、`SC_BLE`、`SC_OTA_WIFI`

**先做 1–3，其余保持经典样式**，因为它们是用户每天看的页面，而 4–8 是低频设置页。这也让第一批改动可控、可验证。

### 4.1 构建：真实源码 → wasm

用 **Zig** 交叉编译（`zig cc -target wasm32-wasi`），不引入 Emscripten。理由：

- 已有 `gcc` 和 `zig` 都能编这些文件，Zig 自带 wasm 目标与 musl 头文件，无需额外 SDK
- 产物 108 KB，直接入库，浏览器端零构建
- 构建脚本是 `tools/sim/ build.ps1`，只在固件 UI 改动后手动运行

桩层（`tools/sim/stubs/`）提供 ESP-IDF 符号的**行为**而非空实现：

| 桩 | 行为 |
|---|---|
| `vTaskDelay` | 推进虚拟时钟；超预算时调用 `js_yield()` 抛异常 |
| `xTaskGetTickCount` | 返回虚拟时钟 |
| `adc_oneshot_read` | 返回当前按下的键位对应电阻值（走固件自己的标定表与去抖） |
| `gpio_get_level` | 模式开关 IO7 恒为高（master 模式） |
| `esp_lcd_panel_draw_bitmap` | **记录到 240×135 面板缓冲**——这是动画的来源 |
| `crsf_*` | 返回注入的固定快照 |
| `nvs_*` / `ota_wifi_*` | 空实现 |

### 4.2 交互模型：步进

JS 侧每次调用 `sim_run(targetMs)`：

1. 设置 `deadline = targetMs`
2. 调用 `v2_ui_task(NULL)`，循环从上次中断处继续
3. 到达 deadline 时 `vTaskDelay` 抛异常，控制权回到 JS
4. JS 读 `panel_fb()` 画到 canvas，`requestAnimationFrame` 下一帧再步进

按键通过 `sim_add_press(atMs, holdMs, keyAdc)` 注入时间线，由 ADC 桩按虚拟时钟返回。**按键值必须走固件的标定表**（`s_cal`：CENTER 750、UP 1060、LEFT 1220、RIGHT 2000、DOWN 2500），这样去抖（3 次采样）、长按（800 ms）、连发（500 ms 后每 140 ms）全部是固件真实行为。

### 4.3 主题注入：走真实分区路径，不用测试接缝

初稿写的是"通过 `v2_assets_test_set_blob()` + `v2_theme_test_set_cfg()` 交给固件"。**审查发现这是设计矛盾**：一旦定义 `ESP_PLATFORM`，`v2_assets_init()` 在 `v2_assets.c:117-123` 就 `return false` 了，根本到不了 `assets_parse()`；不定义 `ESP_PLATFORM`，`v2_theme.c`/`v2_font.c` 又会走它们的测试接缝。两条路都到不了"真实解析路径"。

**解法（已实测）**：定义 `ESP_PLATFORM`，改为桩掉分区 API：

```c
// tools/sim/stubs/partition_stub.c
const esp_partition_t *esp_partition_find_first(...)  // 返回注入的 blob
esp_err_t esp_partition_mmap(...)                     // *out_ptr = blob + offset
```

于是 `v2_assets_init()` 走的是设备上**完全相同**的 mmap + `assets_parse()` 路径，`v2_theme_init()` 走完全相同的 `v2_assets_find(V2_ASSET_THEME, 0)` 路径。**固件一行都不用改**，也不违反 §3 "不许为模拟器塞 `#ifdef SIMULATOR`" 的反目标——桩层在固件之外。

实测（`ESP_PLATFORM` 定义、无测试接缝）：容器被接受，`page_count=3`、顺序 `2,0,5`、`color_bg=0x001f` 正确读回；颜色生效（背景 18186 像素、强调色 2690 像素）。

这同时是一个**契约测试**：如果编辑器的打包格式与固件的解析格式漂移，模拟器会拒绝加载，而不是显示一个错误的预览。

### 4.4 修主题颜色

把 `v2_ui.c` 里 346 处颜色宏改成走主题访问器。不能简单地 `#define V2_WHITE v2_theme_color_text()`，因为：

- 有 **36 处**在条件表达式里（不是初稿说的 2 处），例如 `fresh ? V2_WHITE : V2_ORANGE`、`selected || filled ? V2_ORANGE : V2_G1`。函数调用在这些位置语法合法，但每次三元都要多一次调用。
- 没有数组初始化器、case 标签、`sizeof`、取地址或 `static` 初始化用到这些宏（已用脚本全量扫描，零命中），所以运行时函数调用安全

实际做法：在 `v2_ui.c` 的 include 之后 `#undef` 掉 `v2_display.h` 里的常量定义，改为函数调用式访问器，让 346 处调用点**一个都不用改**：

```c
#undef V2_BG
#undef V2_PANEL
#undef V2_WHITE
#undef V2_ORANGE
#undef V2_RED
#undef V2_G3
#define V2_BG      v2_theme_color_bg()
#define V2_PANEL   v2_theme_color_panel()
#define V2_WHITE   v2_theme_color_text()
#define V2_ORANGE  v2_theme_color_accent()
#define V2_RED     v2_theme_color_alert()
#define V2_G3      v2_theme_color_text_dim()
```

`V2_G1`/`V2_G2`/`V2_G4` 主题里没有对应项（它们是分隔线与次要文字的灰阶）。审查指出这里有两个坑，必须处理：

**坑一：三组比例不同。** 原值是 G1=(26,26,32)、G2=(60,60,70)、G4=(76,76,88)，对 G3=(128,128,140) 的比例分别是 0.203、0.469、0.594——不是同一个系数。用同一个比例派生会改变默认外观。

**坑二：RGB565 的 5/6/5 位宽不等。** 按通道分别缩放会在低位截断处产生误差，逐通道独立计算才可控。

**结论：默认主题下必须与今天逐字节相同**，所以派生函数要按"给定默认值反推的整数比例"实现，而不是拍一个好看的系数：

```c
/* 5/6/5 通道分别缩放。默认主题下必须复现 (26,26,32)/(60,60,70)/(76,76,88)，
 * 所以分子取默认值与 G3 的整数比，不做浮点近似。 */
static v2_color_t theme_dim(int num, int den)
{
    const v2_color_t c = v2_theme_color_text_dim();
    const unsigned r = (unsigned)((c >> 11) & 0x1Fu) * (unsigned)num / (unsigned)den;
    const unsigned g = (unsigned)((c >> 5) & 0x3Fu) * (unsigned)num / (unsigned)den;
    const unsigned b = (unsigned)(c & 0x1Fu) * (unsigned)num / (unsigned)den;
    return (v2_color_t)((r << 11) | (g << 5) | b);
}
```

`num/den` 三个值需要**从默认 G3 反解并验证**：对默认主题跑一遍，断言输出的 RGB565 恰好等于 `V2_C565(26,26,32)`、`V2_C565(60,60,70)`、`V2_C565(76,76,88)`。如果整数比例无法精确复现（很可能，因为 5/6/5 量化），**就改为查表**：`theme_dim` 接受一个基准色常量和一个缩放比例，但默认路径直接返回原常量。

**这是设计里唯一我还没有实测的一处**，也是最容易悄悄改变设备外观的地方。实现时必须先写这个断言再写函数。

`V2_GREEN` 保持写死：它只用了 1 次，是"成功"语义色，不在主题调色板里。

**已实测**：346 处调用点零改动编译通过；主题设 `bg=0x001f`、`accent=0xf800` 后，面板上分别出现 18186 和 2690 个该颜色像素。未改颜色时这些像素为 0——这就是负向对照。

**帧率已实测**：10 秒虚拟 UI 时间，主题访问器 5.4 ms、常量宏基线 4.8 ms，只差 12%，仍有 1843 倍实时余量。不掉帧，不需要"每帧缓存"的退路。

### 4.5 构建可重现性（已实测）

同一份源码在不同目录独立构建两次，产物 110490 字节、SHA256 前 16 位均为 `351CA7D2084BF52D`。Zig 的 wasm 链接器不写入路径或时间戳，所以"产物入库 + CI 校验能重建"是可行的。仓库已有先例：`main/rog.otf`、`tools/tests/golden/expected/script.rgb565`、三个图标 PNG 都是入库的二进制。

注意 `.gitignore` 已忽略 `*.bin`，但 `*.wasm` 不在其中，无需改。产物应放 `tools/simulator/vendor/ui.wasm`（与已有的 `vendor/opentype.min.js`、`esptool-js` 同级）。

## 5. 验证方式

每个断言都要能"把 bug 放回去必须失败"。**初稿这一节有两个空断言，审查已指出，这里改掉。**

1. **固件不受影响**：`v2_ui_task` 加 `booted` 标志、颜色宏改成访问器后，设备构建必须仍然通过，二进制大小不变或可解释地变化。
   - **初稿说错了**：它写"用现有 172 个固件测试证明等价"。事实是 `tools/tests/build_tests.ps1` **不编译 `v2_ui.c`**（只编译 `v2_assets/image/font/theme/anim`），所以那 172 个测试根本覆盖不到这次的改动。
   - 真正的验证：`idf.py build` 成功 + 黄金帧缓冲（64800 字节）不变 + 新增一个"`v2_ui.c` 在主机上能编译"的检查（用同一套桩，编成目标文件即可，不需要链接）。
2. **按键真实生效**：五个键各自改变面板哈希；连按两次与一次结果不同。
   - 负向：把 ADC 桩改成恒返回 4095（无按键），全部断言必须失败。
   - 负向必须**同时**确认基线本身非空：无按键时的面板哈希不能等于按键后的哈希。
3. **动画真实存在**：溶解期间与最终帧的差异像素数必须**严格递减且最后为 0**，且至少有一个中间采样点既不为 0 也不等于起始值。
   - **初稿的断言是空的**：单调递减会把 `0,0,0,0` 也判为通过。必须额外断言首项 > 0 且存在中间值。
   - 负向：改读 `s_fb` 而不是面板，断言必须失败（这正是最初踩的坑）。
4. **步进等价**：同一时间线用一次跑完、16 ms 逐帧、不规则块三种方式运行，面板哈希与推送次数必须完全相同。
   - 负向：把 `s_bg_t0` 这类动画基准改成按调用次数累加，三种方式必须分叉。
5. **主题契约**：编辑器打包 → 固件接受 → 读回值一致。
   - **初稿的负向是空的**：它写"改一个字段偏移，固件必须拒绝"，但 `apply_cfg` 会接受很多畸形输入并静默用默认值。必须断言"改字段偏移后，读回值 ≠ 写入值"或"`v2_theme_ready()` 为 false"，二选一明确。
6. **颜色修复**：主题设 `bg=0x001f` 后，面板上该颜色像素数 > 0；不改 `v2_ui.c` 时必须为 0。
7. **构建可重现**：同一份源码编两次，wasm 字节一致。
8. **栈不泄漏**：连续步进 3000 次后 `__stack_pointer` 漂移必须为 0。
   - 负向：去掉 `finally` 里的恢复，3000 步后必须出现约 4 MB 漂移（实测每步 1359 字节）。
9. **v1 主题向后兼容**：90 字节的 v1 主题加载后，面板必须与改动前**逐字节相同**。
   - 负向：把 v1 的 `ui_style` 默认值改成 1，断言必须失败（画面会变成新 UI）。
10. **新 UI 不溢出**：对每个新绘制的页面，断言所有绘制调用的坐标都在 `0..239 × 0..134` 内，且没有两个不同文本块的水平范围重叠。
    - 这条是**因为我第一版原型真的溢出了**才加的：`VTX Admin` 超出磁贴、`Packet` 标签被数值盖住。靠肉眼看不可靠，必须机器断言。
    - 负向：把磁贴标题改回 `VTX Admin`，断言必须失败。
11. **文字不被意外截断**：每个标签/数值的 `v2_display_text_width()` 必须 ≤ 它可用的宽度。
    - 这条是因为 `text_clip` 的向下取整会**静默**吃掉最后一个字符：6 字符标签配 4 px 边距会变成 `TX...`。肉眼在 3× 缩放下分辨不出 `250Hz` 和 `25Hz`。
    - 负向：给 6 字符标签加 4 px 边距，断言必须失败。

已在调研阶段实测通过的：2（五个键各自改变哈希）、3（16446→9351→4743→1769→0）、4（三者同为 `b69df52d`/13746）、5（`page_count=3`、`2,0,5`、`0x001f`）、6（18186/2690 像素）、7（SHA 相同）、8（0 字节漂移）。10 和 11 由原型发现（第一版溢出、`TX Pwr` 被截断），修复后三页均不溢出。

## 6. 风险

| 风险 | 应对 |
|---|---|
| wasm 产物约 110 KB 入库，随固件改动需要重新构建 | 构建脚本一条命令；CI 校验"源码哈希 → 产物"是否过期，过期即失败 |
| Zig 版本差异导致产物不同 | 已实测同版本可重现（SHA 相同）；构建脚本固定 Zig 版本，产物入库后 CI 只校验能否重建 |
| `v2_ui.c` 用 `static` 藏着 `s`，重入靠静态变量 | 已验证：循环体只有一个 `vTaskDelay` 出口，`continue`/`break` 都在内层循环里；`poll_mode` 的两个函数静态变量在真机上同样持久，语义一致。需在代码注释里写清这个隐式契约 |
| **JS 抛异常泄漏 wasm 栈指针** | **已实测并已修复**：每步泄漏 1359 字节，3000 步 4 MB。在 `finally` 里恢复 `__stack_pointer` 后漂移为 0，且输出不变 |
| 颜色改成函数调用可能掉帧 | 已实测：10 秒虚拟时间 5.4 ms vs 基线 4.8 ms，只差 12%，1843 倍余量 |
| **G1/G2/G4 派生可能改变默认外观** | 三组比例不同（0.203/0.469/0.594），RGB565 量化可能无法精确复现。**必须先用断言锁定默认值逐字节相同**，否则改为查表 |
| 现有 `raster.js`/`scenes.js` 与模拟器并存造成两套真相 | 模拟器接管主预览；`raster.js` 保留给黄金测试（证明绘制原语一致）；`scenes.js` 保留给缩略图。职责：缩略图=示意，主预览=真实 |
| **新 UI 的文字溢出/截断** | 已踩两次：`VTX Admin` 溢出磁贴、`TX Pwr` 被 `text_clip` 的向下取整截成 `TX...`。靠肉眼在 3× 缩放下分辨不出 `250Hz` 和 `25Hz`。必须机器断言（§5 第 10、11 条） |
| **v2 主题被旧固件读到** | `version != 1` → 拒绝 → 回退内置默认。不会渲染错乱。但需要测试覆盖 |
| **新 UI 只覆盖三页，风格不统一** | §9.6 待确认。若要求全部页面统一，工作量从约 400 行增到约 1200 行 |

## 6.1 已知限制（必须写进 README，不能假装没有）

- **参数页是注入的快照**，不是真实 CRSF 会话。菜单树、快捷页读值都来自一份固定参数集，改值不会真的写回任何模块。
- **没有硬件验证过**。本仓库至今没有任何真机测试；模拟器证明的是"代码在 wasm 里这样运行"，不是"设备上这样显示"。
- **面板模型是理想化的**：记录 `draw_bitmap` 调用并按坐标覆盖，不做 SPI 时序、不做 ST7789 的 MADCTL 旋转与 RGB 反相。设备上 `LCD_MIRROR_Y=1`、`LCD_INVERT_COLOR=1`，模拟器不模拟这两项——它们是面板方向与色彩空间问题，不影响 UI 逻辑。
- **OTA/WiFi/BLE 页面只显示固件的绘制结果**，没有网络行为。

## 7. 交付物

- `tools/sim/stubs/` — 17 个桩头文件 + 行为桩实现（含 `partition_stub.c`，让 `ESP_PLATFORM` 下的真实解析路径可用）
- `tools/sim/host.c` — wasm 导出层（`sim_boot`/`sim_run`/`sim_add_press`/`sim_load_assets`/`panel_fb` 等）
- `tools/sim/params_fixture.c` — 27 字段的 ELRS 3.x 参数树，走真实 `crsf_params_handle_response()` 解析
- `tools/sim/build.ps1` — 构建脚本，产物写入 `tools/simulator/vendor/ui.wasm`
- `tools/sim/check-wasm-fresh.mjs` — CI 校验产物未过期
- `tools/simulator/js/simulator.js` — wasm 加载、步进循环（含 `__stack_pointer` 恢复）、canvas 绘制、按键输入
- `tools/simulator/index.html` / `style.css` — 五维按键控件、canvas 尺寸、布局
- `main/v2/v2_ui.c` — 颜色宏改为主题访问器；`v2_ui_task` 加重入保护；新增官方风格绘制（`draw_*_elrs`）
- `main/v2/v2_theme.h` / `v2_theme.c` — v2 主题格式（91 字节，`ui_style` 追加在末尾）
- `tools/sim/test/*.test.mjs` — 上述 11 类验证

## 8. 留给实现者决定

- 五维按键的视觉形式（十字盘 vs 五个独立按钮 vs 摇杆圆盘）
- 步进的时间粒度（建议 16 ms，与 60 fps 对齐）
- 是否需要"暂停/单步/慢放"调试控件

## 9. 审查提出的、必须由作者回答的问题

### 9.1 参数树快照 — 已定

用户选择：**手写一份 ELRS 3.x 参数树**。已实现并验证（27 字段，走真实 `crsf_params_handle_response()` 解析路径，`BAND` 显示 `2.4G`）。

### 9.2 60 秒 OTA 陷阱 — 已定

桩 `ota_wifi_start()` 返回 true，让 OTA 页正常进入（无真实上传）。

### 9.3 主题热重载 — 已定

每次主题变更时丢弃整个 wasm 实例并新建（约 1 ms，1843 倍余量足够）。比在固件里加复位钩子干净，也避免 `s_bg_bad` 锁死。

### 9.4 `scenes.js` — 已定

保留给**静态缩略图**，模拟器只接管主预览 canvas。`raster.js` 保留给黄金测试。

### 9.5 新 UI 的定位 — 已定

用户选择：**做成可选主题**，现有黑底橙字保留。方案见 §4.0。

### 9.6 仍需作者确认：新 UI 覆盖哪些页面

§4.0.5 提出先做 `SC_DEVICE` / `SC_QUICK` / `SC_MODEL` 三页，其余保持经典样式。这三页是用户每天看的；4–8 是低频设置页。

**如果要求全部页面统一风格**，工作量会从约 400 行增加到约 1200 行，且每个页面都要重新校准布局预算（见 §4.0.2 的三条硬约束）。
