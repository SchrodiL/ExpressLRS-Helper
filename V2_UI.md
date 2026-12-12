# V2 新板 UI 使用说明

新板界面按 ExpressLRS PR #3884（`feature/cool-ui`，160×80 TFT）的参考图复刻：
黑底、灰色细线、信号橙强调、红色告警；头部色块 + 标题，数值用大字号，右侧单位小字，
底部曲线/刻度。参考布局按 1.5× 映射到 240×135（参考 160×80 → 240×120，余下 15 px
分给底部区域）。

## 页面

### MASTER（主机设置）

| 页面 | 内容 |
|---|---|
| LINK（DASH） | 大号 LQ、分格进度条、`-65dBm`；右侧 RATE / PWR(DYN) / TLM；底部 RSSI 曲线 |
| 无信号 | 标题变橙色 `ACQUIRING`，LQ 显示 `---`，底部噪声 + `NO SIGNAL` |
| LINK | UPLINK / DOWNLINK 两列：大号 LQ、分格条、RSSI、SNR；右上 `ANT n` |
| RSSI SCOPE | 点阵网格 + 双天线 RSSI 曲线（白/红），右上两个 RSSI 值 |
| HOPS | 左侧 `TLM OK`（下行 LQ），中间极坐标图（16 个 RC 通道），右侧 CHANNELS / WEAK |
| DEVICE | 模块名、固件、协议、序列号、字段数、模型 ID、收发计数 |

UP/DOWN 翻页，LEFT 回 LINK，CENTER 进 SETTINGS。

### SETTINGS 菜单（复刻参考菜单）

- 上方灰色上一项、红色 `NN/NN` 计数、白色大字当前项（左侧红色 ◀ 指示）、
  `NOW <值>`、下方灰色下一项；四角灰色 L 形括号。
- UP/DOWN 选择，CENTER 编辑/执行，LEFT 回家，长按 CENTER 回家。
- 第一项 `RELOAD PARAMS` 重新枚举参数；进入子文件夹后第一项是 `BACK`。
- **文件夹树**：按 CRSF 的 parent 字段分层，FOLDER 项按 CENTER 进入，
  LEFT 或 `BACK` 返回上一级（根目录下 LEFT 直接回 LINK 页）。
- **所有可写类型**：UINT8/INT8/UINT16/INT16/UINT32/INT32、FLOAT、SELECT、
  COMMAND、STRING。SELECT 左右切换、数值按 step 调整、COMMAND 直接执行、
  STRING 进入字符编辑（LEFT/RIGHT 移光标、UP/DOWN 改字符、OK 保存、
  长按 LEFT 取消）。写完用 `0x2D` 下发，模块回显后更新本地缓存。
- 修改 SELECT / COMMAND 后约 0.6 s 固件会自动重新枚举参数，模块新放开的隐藏项
  （例如 Backpack 打开后的 DVR/HT、VTX Band 选好后出现的 Channel/Pwr Lvl）
  会自动出现在当前子菜单里；模块主动上报的 0x2B 更新也会即时刷新。

### 编辑页（复刻参考值选择器）

- 标题小字 + 右上 `06/10`（当前红色）；
- 中间大号当前值，左右边缘是相邻选项/边界值（暗灰）；
- 下方刻度线 + 红色三角标记；
- 底部 `HOLD < BACK` / `OK TO SAVE`。
- SELECT 左右切换选项；数值/FLOAT 按 step 调整；CENTER 保存（`0x2D`）。

### BIND / WIFI

- 名字含 `BIND` 的 COMMAND 参数：`BINDING` + 红色 `T+秒` + 同心圆靶心，15 秒后自动回 LINK。
- 名字含 `WIFI` 的 COMMAND 参数：左侧 WiFi 二维码（默认 AP
  `ExpressLRS TX` / `expresslrs` / `10.0.0.1`），右侧 SSID/PASSWORD/THEN OPEN。

### SILENT MONITOR（SW3 旁路档）

- SNIFFER 主页：大号 LQ、分格条、RADIO/MOD/RSSI/SNR 帧率与信号、LQ 曲线；
  无遥控器帧时显示 `NO HANDSET`。
- STATS：两侧帧计数、CRC 错误、帧率、RX 字节、监听波特率、最后一帧时间；
  CENTER 轮换监听波特率（115200/400k/921.6k/1.87M/3.75M/5.25M）。
- CHANNELS：16 通道柱状图。
- SNIFFER（原始帧）：地址/类型/长度/方向和十六进制。
- DEVICE：模块设备信息。

## 与参考的差异（受数据源限制）

- 字体：参考用 u8g2 的 5x7 / 6x10 / helvB08-B18 / logisoso20-32；这里只有一套 5×7
  点阵，靠 1~6 倍整数放大模拟层级，所以字宽是等宽的，和参考的 proportional 字体
  不完全一致。
- 参考的 HOPS 图是模块内部 FHSS 跳频统计，CRSF 不暴露；这里的极坐标/`WEAK` 用
  16 个 RC 通道的活动度代替，`CHANNELS` 固定显示 16。
- WiFi 二维码按模块默认 AP 凭据生成；如果模块改过 SSID/密码，二维码会不匹配。
- 参考里的 ARMED / MODEL MISMATCH 状态 CRSF 拿不到，没有复刻对应页面。

## 调屏参数

`main/v2/v2_config.h`：

- `LCD_SWAP_XY 1`、`LCD_MIRROR_X 0` / `LCD_MIRROR_Y 1`（本板横屏 rotation 3）；
- `LCD_X_GAP 40` / `LCD_Y_GAP 52`；
- `LCD_INVERT_COLOR 1`（白底黑字就改 0）；
- `LCD_USE_LITTLE_ENDIAN 1`。

方向不对就在 `(MIRROR_X, MIRROR_Y)` 的 4 种组合里换，两个横屏方向都用 40/52。

## 主题定制（2026-12）

界面外观现在可以由玩家在电脑上定制，写进 `assets` 分区，不需要重新编译：

| 可改 | 不可改 |
|---|---|
| 每个场景的背景图（`0xFF` 无 / 静态图 / 动画） | CRSF 参数的定义与取值范围 |
| 字体（7 px 点阵，比例宽度） | 各页面的内容与排版 |
| 快捷页轮播顺序、每页行顺序 | 设置项的名字 |

编辑器在 [tools/simulator](tools/simulator/README.md)：导入素材、实时预览、点一下烧进设备。

### 页面实际可达性（2026-12 核对）

文档早期写的"UP/DOWN 翻页"与当前代码不符，实际按键如下：

| 从 DEVICE（主页） | 结果 |
|---|---|
| LEFT / RIGHT | 切换快捷页轮播（共 6 页） |
| CENTER | MODEL 页 |
| DOWN | BINDING 页 |
| UP | PROFILE 页 |

`SC_DASH`、`SC_LINK`、`SC_SCOPE`、`SC_HOPS` 四页虽然有绘制代码，但**没有任何按键能进入**，`SC_MENU` 也一样（只有在编辑页里"返回"才会回到它）。这是本文档与代码之间的历史偏差，主题编辑器因此不为这些页面提供预览。
