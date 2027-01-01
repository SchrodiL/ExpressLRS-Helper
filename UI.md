# ELRS Helper 转发板 UI 使用说明

界面按 ExpressLRS PR #3884（`feature/cool-ui`，160×80 TFT）的参考图复刻：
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

### BRIDGE 监视界面（转发板固定模式）

转发板开机直接进入转发界面并默认监视；固件转发遥控器与模块之间的帧，
另在模块总线空闲间隙约每秒发一次设备 ping 获取模块名与固件版本（回复 0x29 不转发给遥控器）。

- 原有回传相关页面（BRIDGE / STATS / CHANNELS / DEVICE）已全部删除，等待逐页重写；
  转发模式和设置模式的主界面统一使用 `SC_DEVICE` 页面（模块名 / RF / ANT / FW / BAUD /
  MODEL 编号在转发模式下只显示，不响应 CENTER、也不显示 PRESS TO SELECT；
  设置模式下仍可通过 CENTER 进入模型设置页并保留 PRESS TO SELECT）。
  右侧白框两种模式共用同一排版：`MODEL` 标签用 2 倍字号（58x14，y=12..25），
  MODEL 编号用 6 倍字号（66x42，y=38..79），均为整体缩放、无额外字间距；
  标签居中（左右各比编号窄 4 px），编号上下各留 12 px 空隙。
  转发模式下编号下方从 y=92 起居中只显示当前 ELRS 状态（0x2E flags，全大写）：
  `ARMED` > `MISMATCH`（仅 model mismatch 时）> `CONNECTED`，正常状态用橙色；
  无状态/过期/未连接时显示灰色 `UNCONNECTED`；状态行用正常比例 2 倍字体（10x14），
  `UNCONNECTED`/`CONNECTED`/`MISMATCH` 按音节加连字符分两行居中（`UNCON-`/`NECTED`、
  `CON-`/`NECTED`、`MIS-`/`MATCH`），`ARMED` 单行居中；
  设置模式下 PRESS / TO / SELECT 块位于 y=92/104/116，与编号下方 12 px 空隙对齐。
  转发模式下左侧 RF / ANT 位置改为实时 `RSSI`（取当前 `active_antenna` 对应天线，
  显示为 `-xx`）和 `LQ`（`uplink_lq`），无有效链路统计时显示 `---`；
  原 FW / BAUD 两行改为横向两个参数并与上方两列对齐：左侧 `POWER`（0x14 `tx_power`
  档位映射为 0/10/25/50/100/250/500/1000/2000mW）和右侧 `BAT`（0x08 电池电压，显示如 12.3），
  LQ / BAT 一列位于 x=86（RSSI / POWER 一列位于 x=6）。
  转发模式下的页面导航：设备首页与六个回传页组成横向循环页面环，RIGHT 前进、
  LEFT 后退，首尾循环（设备首页 ↔ 第 1 页 ↔ … ↔ 第 6 页），转场为对应方向的
  横向溶解；长按 LEFT 或 RIGHT 直接回到设备首页；UP/DOWN 不翻页，其中 UP 进入
  About 页（左侧 GitHub 项目二维码、右侧 QQ 群二维码，DOWN 返回进入前的页面），
  CENTER 短按仅在 `CHANNELS` 页切换条形/数值视图（其余页面不动作），长按 CENTER
  仍弹出进入设置确认页。
  About 页两个二维码均为白底 99×99 卡片，均由配置文件中的 URL 实时编码：
  左侧为 GitHub 项目地址（`https://github.com/SchrodiL/ExpressLRS-Helper`），
  右侧为 QQ 群地址（`https://qm.qq.com/q/LIcQjd0Ec`）；两者都强制为
  Version 3（29×29 模块），模块大小 3 px，二维码外框同为 99×99。
  六个回传页（标题右上角为 `n/6` 页码）：
  - `LINK STATS`：左右两张卡片显示上行/下行大号 LQ（4 倍字体）与 10 段橙色分段条；
    下方两列网格（标签 2 倍灰色、数值右对齐）：`A1/A2` 上行双天线 RSSI（当前天线标签
    橙色）、`RSSI` 下行 RSSI，`SNR` 上下行合并显示 `+上行/+下行`（两位数放不下时省略
    正号），`MODE` CRSF 模式索引与 `PWR` 档位；缺失或过期统一显示灰色 `---`。
  - `BATTERY`：2 倍标签 + 大号电压（V）与剩余电量百分比（4 倍字体）、10 段分段条
    （≤20% 变红，>100 视为未知显示 `--` 且空条）；底部一行三列（均为 2 倍字体）：
    `CELLS`（0x0E 单体节数，如 `4S`）、`CURRENT`（A）与 `USED`（mAh）。
  - `CHANNELS`：默认视图为 16 条并排竖向条形图（从左到右 CH1–CH16，橙色填充、
    深灰底轨，高度按 172–1811 归一化），底部同一行以 5×7 单倍像素字体（每字素 1 px
    宽，两位数宽 11 px）标注通道号 1–16；短按 CENTER 切换到数值视图：4×4 网格显示
    `CHn` 标签与 2 倍字号原始 11-bit 值（无进度条、无卡片灰色背景），再按一次切回
    条形视图。仅当最近 2 s 内收到过 0x16 通道帧时显示数据：条形视图只保留空底轨
    （不叠加 `---`），数值视图各通道显示灰色 `---`。
  - `GPS`：LAT/LON（5 位小数，带符号，3 倍字体右对齐）、四列 `SAT/ALT/SPD/HDG`
    （2 倍），底部显示 0x03 GPS 时间 `YYYY-MM-DD HH:MM:SS`（日期灰色、时间白色 2 倍）。
  - `ATTITUDE`：PITCH/ROLL/YAW（度，0.1° 精度，3 倍字体右对齐）和大号 `FLIGHT MODE`
    （3 倍字体，超长截断）。
  - `MONITOR`：全部 2 倍字体。上半部分：`MODULE` 状态 `ONLINE/OFFLINE`（在线时右侧
    紧跟模块固件版本）、ELRS `RX LINK` 状态（与设备页同优先级 `ARMED` > `MISMATCH` >
    `CONNECTED` > `UNCONNECTED`，单行右对齐）、`MODEL` 编号与 `PKT 正常/坏包`（坏包
    非 0 时红色）；下半部分：`RADIO/MODULE` 帧数与每秒速率、`CRC` 与右侧 `OTH` 计数、
    底部 `LAST` 最近帧龄 `R x M x`。
  各遥测字段按各自 `valid + last_tick` 判断 2 s 新鲜度（ELRS 状态 3 s），
  缺失或过期时统一显示灰色 `---`。通道帧时间戳 `s.mon.channels_tick` 由
  `crsf_parse_rc_channels()` 更新，用于判断 0x16 数据是否过期。
- 设置模式：任意页面（OTA 页除外）长按 CENTER 弹出确认页，进入时标题显示 `ENTERING SETUP`，
  退出时显示 `EXITING SETUP`（标题字母两端与按钮左右边缘对齐）；下方为上下两个按钮 `CONFIRM` / `EXIT`，橙色预选框随 UP/DOWN
  在按钮间滑动切换，CENTER 执行当前选项、LEFT 直接取消（OTA 确认页除外）。确认页的进入与退出（确认、EXIT、LEFT）都播放全屏粒子转场：
  当前页按 4x4 像素块打散成全屏粒子并淡出（220 ms），随后目标页从全屏散点汇聚、放大回亮（260 ms），
  转场期间忽略按键。确认进入后关闭遥控转发，helper 作为
  CRSF 主机在模块侧做设备查询、参数读取/写入，界面切到旧的设置页面（`SC_DEVICE` 为首页，
  短按 CENTER 进模型页、UP 释放进配置档、长按 UP 进通用参数树、DOWN 绑定、
  LEFT/RIGHT 快速设置页；快速设置页非编辑状态下长按 LEFT 或 RIGHT 返回设备首页）。
  TBS 模块下没有 ELRS 专属页：CENTER 直接进参数树，DOWN 不动作，UP 只有长按有效。再次长按 CENTER
  弹出 `EXITING SETUP` 确认页，确认后恢复转发并回到 `SC_DEVICE`。
- CENTER 短按改为释放时触发，长按不会先触发页面动作。
- OTA 更新入口：监视模式设备首页（`SC_DEVICE`）长按 DOWN 5 s 弹出
  二次确认页 `ENTER OTA UPDATE`，与设置模式确认页共用 CONFIRM/EXIT 按钮与全屏粒子
  消散/重组特效（UP/DOWN 切换选项、CENTER 确认；选择 EXIT 后粒子返回首页，LEFT 无动作）。
  确认后以粒子转场进入 OTA WiFi 页并打开热点；页面空闲时按 CENTER 关闭热点并粒子
  返回首页，模块连接时也会自动退出热点。OTA WiFi 页面右下角显示橙色 `OTA` 标签
  （与左下角状态灰字同为 1 倍字号）。上传期间页面锁定，完成后自动重启。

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
| CENTER | MODEL 页（TBS：参数树） |
| DOWN | BINDING 页（TBS：无动作） |
| UP | 短按释放进 PROFILE（TBS：无动作）；长按进参数树 |

`SC_DASH`、`SC_LINK`、`SC_SCOPE`、`SC_HOPS` 四页虽然有绘制代码，但**没有任何按键能进入**；`SC_MENU` 现在可由设置首页长按 UP（或 TBS 下 CENTER）进入。其余历史偏差仍存：主题编辑器不为这些页面提供预览。
