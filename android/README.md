# ELRS Helper — Android BLE 客户端（协议 v1）

原生 Android 应用：Kotlin + XML Views，`android.app.Activity` 单 Activity，**不使用 AndroidX / Compose / WebView / TTS / 网络权限**。
运行时依赖只有 Kotlin stdlib（`org.jetbrains.kotlin:kotlin-stdlib:2.0.21`，由 Kotlin 插件自动添加），其余全部是 Android framework API。

对应固件协议：[`../docs/ble-protocol.md`](../docs/ble-protocol.md)（BLE GATT v1，权威规范）。  
应用包名/应用名：`com.elrshelper.remote` / `ELRS Helper`；`minSdk 26`，`compileSdk/targetSdk 35`。

---

## 1. 已实现功能

1. **连接与状态**
   - 扫描名称 `ELRS-Helper` 或广播完整 128-bit 服务 UUID 的设备；首次启动在有权限且蓝牙开启时自动扫描，扫描 12 秒后自动停止。
   - 发现设备后 1.1 秒自动连接信号最强者；也可在设备下拉列表中选择后手动“连接”。
   - 连接流程：`connectGatt(TRANSPORT_LE)` → 发现服务（完整 UUID）→ 依次启用 Response / Telemetry 通知（CCCD `0x2902` = `01 00`）→ 请求 MTU 247（失败则退回默认 23，仍按 16 字节分片）→ READY。
   - 所有 GATT 操作经单一串行队列执行（一次一个未完成操作，每个操作 2.5 秒超时）。
   - 非用户主动断开时自动重连，最多 3 次、间隔 1.5 秒；`认证 / 重连` 按钮在未连接时会重连上次设备并在就绪后自动用当前 PIN 认证。
   - 状态区显示：BLE 状态、设备地址、模块名称/固件、Helper 固件/协议版本/MTU、当前模式（监控/配置）、认证状态、BLE 是否占用配置、能力位、队列/状态消息。
   - 连接就绪后先发 `PING`，随后每 2 秒轮询 `GET_STATUS`（等待 `params_loaded` 或参数加载期间加速到 350 ms）以刷新状态并在配置模式下保活；`PING` 结果更新能力位与 Helper 固件版本。
   - PIN 输入框默认 `123456`，`AUTH` 以 u32 LE 发送；错误映射 `BAD_PIN` / `LOCKED`（5 次失败锁定到断开）。

2. **实时遥测**（Telemetry 通知 `0xE0`，128 字节）
   - 链路：RSSI1、RSSI2、LQ、SNR、有源天线（0/1 → 1/2）、RF 模式索引、TX 功率索引、好/坏包计数、下行 RSSI/LQ/SNR。RSSI 使用正 dBm 幅值：ELRS 线值是有符号负 int8（如 -48 编码为 0xD0=208），固件与 `TelemetryCodec.rssiMagnitude` 都归一化为幅值（raw=0 → 0，raw≥128 → 256−raw，否则 raw），界面显示为 `-N` / `--`（下行 `-N dBm` / `--`）。
   - ELRS：已连接/未连接、已解锁/未解锁、型号匹配/不匹配、状态消息。型号不匹配时在 ELRS 行显示 `型号不匹配（RX Model ID: N/Off/未知）`，其中 RX Model ID 来自遥测字节 126（`0xFF` 表示尚未读到；`0xFE` 显示 Off）；固件在配置/设置模式下通过 CRSF 直连 RX 地址 `0xEC` 读取接收机参数 `Model Id` 并保留最近一次读到的值。
   - 顶部标题横向铺满（标题区不再放按钮）；告警开关与阈值按钮位于“实时遥测”卡片右上角。
   - 电池：电压 V、电流 A、剩余 %、电芯数、单芯电压、已用容量 mAh。
   - GPS：纬度/经度（度，6 位小数）、卫星数、高度 m（原始值 − 1000）、速度 km/h、航向 °。
   - 姿态与飞行模式：俯仰/横滚/偏航（rad×10000 → 度）、飞行模式文本。
   - 16 通道：轻量自定义 `ChannelBarsView`（2 列 × 8 行）显示原始值 172..1811 与条形。
   - 有效性处理：每组按对应 valid 位显示“有效 / 过期 / --”，无效或过期时数值显示 `--`；超过 2 秒无遥测时顶部 chip 显示“遥测过期 x.xs”，所有数据变为 `--` 且曾有效的分组标为“过期”。
   - 遥测面板顶部实时显示当前语音告警条件摘要。

3. **配置模式**
   - `进入配置模式` / `退出配置模式` 按钮；均弹出二次确认对话框，进入对话框明确警告 **“进入配置模式将暂停 RC 转发”**，退出对话框说明将恢复 RC 转发并清空参数列表。
   - 进入/退出成功（响应状态 0）分别播放 `config_enter.wav` / `config_exit.wav`（`CONFIG_ENTER_RESP=0` / `CONFIG_EXIT_RESP=0` 时触发，静音时不播放）。
   - 进入成功后快速轮询 `GET_STATUS` 直到 `params_loaded`（bit2）置位，然后自动读取参数；超时/出错有状态提示并在稍后自动重试。
   - 断开连接时提示固件会自动退出配置模式并恢复 RC 转发（固件行为），应用清空配置/参数/认证状态。
   - 失败状态完整映射：`AUTH_REQUIRED` / `BUSY`（物理界面占用）/ `NO_MODULE` / `FAILED` / `NOT_OWNER`。

4. **参数读写**
   - 在 AUTH + CONFIG + `params_loaded` 后，按设备 ID（STATUS `device_id`，通常 `0xEE`）顺序 `GET_PARAM` 读取字段 `1 .. param_count-1`（上限 64）；字段 0 是模块未使用的根目录，固件返回 `NOT_FOUND`，应用不再请求或显示。单个字段遇到 `TIMEOUT` / `SEND_FAILED` / 可重试状态或格式错误时最多重试 3 次（间隔 180 ms）；`NOT_FOUND` 跳过该字段继续读取其余字段；全部字段读完才替换参数树。
   - 参数行只显示 label（不再显示类型、选项数量或范围副标题），右侧显示当前值/编辑控件；`INFO` 行仍在 label 下方显示说明文本。
   - 按 `parent_id` 构建树（DFS 前序）并按层级缩进显示；文件夹/设备行带背景与标题色；`BACK` 为只读标签；`UINT64`/`INT64`/未知类型只读显示。
   - `hidden` 字段（类型字节 bit7）及其子树（父级 hidden 的子孙）直接隐藏，不占列表项；模块在写入后重读参数树并改变 hidden 标志时，应用通过 `params_revision` 刷新整棵树，隐藏项重新出现时会重建对应行。
   - **Model ID / Model Match**：从 Model Match 参数的 unit ` (ID: NN)` 解析出合成 `Model ID` 行（值显示 `ID: NN`）放在列表最上方，原 Model Match 参数紧随其下并用原生 `Switch` 呈现（对应 Off/On 选项索引写入）；原位置的 Model Match 不再重复显示。
   - **Binding Phrase**：在 `Bind` 行下方插入合成 `Binding Phrase` 行（显示上次设置/清除的短语或“未设置”，右侧“设置”按钮）。对话框限制 1–16 字节 UTF-8（留空表示清除），通过 `0x24 SET_BIND_PHRASE` 发送；成功后在本地 `elrs_helper_prefs` 保存 `bind_phrase_last`（模块不提供短语回读，`0x23 GET_UID` 可读取模块绑定 UID）。需要 ELRS 4.1+ 模块固件，写入后模块约 200 ms 重启并重新绑定，CRSF 链路/CONFIG 会短暂断开。
   - **选项过滤**：SELECT 选项中的空占位项不显示；`HT Start Channel` 的 `EdgeTX` 选项不显示（保留其余选项的原始线索引，写回仍使用原索引）；如果当前值正好是被过滤掉的选项，则在下拉列表首位显示不可写的占位项（`EdgeTX（不可选）` 或 `(当前值 #N)`），用户选择其他选项即可正常写入。
   - 编辑控件：
     | 类型 | 控件 | WRITE_PARAM 值字节 |
     |---|---|---|
     | `SELECT` | Spinner（`text` 按 `;` 拆分选项） | 选中索引 1 字节（0..255），`QUEUED` 后回读 |
     | `UINT8` / `INT8` | 数值对话框（整数） | 1 字节，范围校验 |
     | `UINT16` / `INT16` | 数值对话框（整数） | 2 字节 **大端**，范围校验 |
     | `UINT32` / `INT32` | 数值对话框（整数，支持 0..4294967295） | 4 字节 **大端**，范围校验 |
     | `FLOAT` | 小数对话框（`.` 或 `,`） | 4 字节 **大端** IEEE-754 原始位（`Float.floatToIntBits` 手动字节序） |
     | `STRING` | 文本对话框 | UTF-8 字节 + 结尾 `0x00`（总长 ≤ `min(string_max_len, 57)` 字节，中文每字 3 字节） |
     | `COMMAND` | “执行”按钮 + 二次确认 | 单字节 `0x04` |
   - 范围校验：整数 = CRSF 类型范围 ∩ 描述符 `min..max`（`min == max == 0` 或无效区间视为未提供范围，回退到类型范围；`UINT32` 的 min/max 按 32 位位模式解释，如 `max = -1` → `4294967295`）。FLOAT 仅在 `float_min..float_max` 有效（非 NaN/Inf、`min <= max` 且不同时为 0）时校验，始终拒绝 NaN/Inf。
   - `GET_PARAM` 失败时错误映射：`AUTH_REQUIRED` / `NOT_CONFIG` / `NOT_LOADED` / `NOT_FOUND`（单个字段缺失会跳过继续）/ `BAD_ARGS`。
   - `WRITE_PARAM` 状态映射：`QUEUED` 后 350 ms 与 1500 ms 各回读一次该字段；`AUTH_REQUIRED` / `NOT_CONFIG` / `NOT_LOADED` / `NOT_FOUND` / `BAD_VALUE` / `TX_QUEUE_FULL` / `BAD_ARGS` 在参数状态行显示红色错误并 Toast；写失败时 Spinner 恢复原值。
   - `重载参数` 按钮发送 `RELOAD_PARAMS`，成功后等待 `params_loaded` 再重新读取。
   - `GET_STATUS` 发现 `params_revision` 变化时，防抖 450 ms 后自动重新读取整棵参数树；`params_loaded` 清除时清空参数列表并等待重新加载。固件在每次成功写入后 800 ms 防抖触发一次完整 CRSF 参数树重载（重载期间旧缓存保持可读），完成时递增 `params_revision`，因此写入后隐藏项、动态选项列表和值会自动刷新。
   - 参数状态行 / 空占位文本覆盖：未连接、未认证、监控模式、等待 `params_loaded`、读取进度 `x/N`、读取失败自动重试（约 5 秒）、重载中、已加载字段数与修订号等。

5. **固定语音告警（无 TTS、无网络）**
   - 10 个 WAV 原样复制自 `../shared/voice/raw/` 到 `app/src/main/res/raw/`（16 kHz 单声道 16-bit PCM，`aapt` 不压缩存储），并已逐字节校验一致。
   - `VoicePlayer`：`SoundPool`（`maxStreams = 1`）启动时预加载 10 个音频并解析 WAV `data/byteRate` 计算时长；`AudioAttributes(USAGE_MEDIA, CONTENT_TYPE_SPEECH)`；播放前请求 `AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK`（API 26+ `AudioFocusRequest`），播放结束或丢失焦点时放弃焦点/停止。
   - 同一时间只播一个音频；更高优先级的新告警会打断正在播放的低优先级告警；否则按优先级排队（同级先进先出、同音频去重）；排队的告警在播放前若条件已恢复则丢弃。
   - 静音开关（实时遥测卡片右上角按钮，持久化到 SharedPreferences）立即停止当前音频并丢弃队列，同时屏蔽新的语音（包括配置进入/退出提示音）。
   - 阈值设置对话框（`阈值` 按钮）：低 LQ 阈值（默认 70%）、低 RSSI 阈值（默认 90，幅值越大越弱）、低电量百分比（默认 25%）、低电量单芯电压（默认 3.50 V）、严重低电量百分比（默认 10%）、严重低电量单芯电压（默认 3.30 V）、告警冷却（默认 10 s）、严重低电量冷却（默认 15 s）；带输入校验与“恢复默认”，保存到 `elrs_helper_prefs` 并立即应用到正在运行的 `AlertEngine`。

6. **FC 通道功能读取与播报（MSP-over-CRSF）**
   - 固件在监控/RC 转发模式下通过 ELRS 的 MSP-over-CRSF 隧道读取 BF/INAV 的 `FC_VARIANT`、`API_VERSION`、`FC_VERSION`、`RX_MAP`、`MODE_RANGES`；BF 额外读取 `BOXIDS`/`BOXNAMES`（含分页与校验），INAV 跳过 `BOXIDS`/`BOXNAMES` 并按内置 INAV 永久模式 ID 表解析名称（INAV 无分页且 MSP 遥测响应缓冲可能放不下完整 BOXNAMES）。结果异步逐条缓存（最多 40 个模式范围）；BLE 新增 `0x30 FC_FETCH_START`、`0x31 FC_FETCH_STATUS`、`0x32 FC_GET_MODE` 与能力位 bit5。
   - 读取可靠性：应用对每个 FC 请求单独重试最多 3 次（250–400 ms 间隔，覆盖 BLE 超时/发送失败和 FC `TIMEOUT`/`BAD_RESPONSE` 等瞬态错误），整个读取流程在瞬态失败（含 BLE 超时/发送失败、FC 超时/错误响应、解码失败、`NOT_READY`/`BUSY`/`IDLE`）时自动整体重试最多 2 次（间隔 700 ms）；重试期间状态行提示剩余重试次数。
   - 应用“通道功能播报”卡片：显示读取进度、FC 类型/固件/API/RX 映射与模式列表；读取结果参照 Betaflight/INAV Configurator 的 Modes/Auxiliary 页样式呈现：模式信息块按状态着色（实时通道落入区间为橙色 ON，未激活/无遥测为中性 OFF/—，播报关闭为暗红），下方显示 AUX 通道、Min/Max（μs）、900–2100 µs 区间滑条、200 µs 刻度与实时通道位置标记（`ModeRangeBarView` 自绘，不使用 WebView）。区间条按 BF Configurator 交互支持拖动：左右端点分别修改 Min/Max，拖动橙色区间整体平移，25 µs 步进吸附、最小宽度 25 µs 并限制在 900–2100 µs；拖动时 Min/Max 与激活状态实时更新，松手后写入本地规则（不写回 FC；读取 FC 只是单次导入，后续配置本地可改；同时保存 FC 原始范围用于恢复默认；再次读取 FC 时未拖动过的范围跟随 FC 新值，已拖动过的范围保留，并把 FC 原始范围更新为本次读取值供“恢复默认”使用）。每个模式（AUX 通道 + 25 µs 步进区间，换算与 BF/INAV `crsfReadRawRC` 一致）在信息块内提供三个下拉选择框：播报方式（语音 / 振动）、次数/时长预设（1x/2x/3x/4x/5x/1s/2s/3s/4s/5s；`Nx` 播报 N 次，语音窗口 N×4 秒、振动在 1 秒内脉冲 N 次；`Ns` 语音在 N 秒内最多重复 10 次、振动持续 N 秒），以及位于语音/次数后面的单独播报样式（仅模式 / 模式开/关）。新读取规则默认“语音 + 1x + 模式开/关”并启用，读取完成或修改下拉选项后不会立即播报：规则会以之后收到的第一帧新鲜遥测建立静默基线，首次实际发生模式变化时才触发。静音同时关闭语音与振动。
   - 语音片段从中英两套 EdgeTX v2.12.3 语音包（GPL-2.0）离线生成，覆盖 27 个常见模式和通用开/关，共 166 个 16 kHz 单声道 16-bit WAV（`res/raw/mode_<zh|en>_<key>.wav` 为不带开/关后缀的仅模式音频，`mode_<zh|en>_<key>_<on|off>.wav` 为开/关音频，生成脚本 `tools/audio/build_mode_clips.py`）；全局可选中文/English 播报语言。PREARM（预解锁）在 EdgeTX 语音包中没有单独的裸音频：仅模式/开使用 `preact.wav`，关使用 `off.wav`。未识别模式使用通用开/关音频并可手动改选。功能块在“快捷设置”行提供三个按钮：“仅模式”“模式开/关”和“恢复默认”。“仅模式”批量把所有模式的播报样式设为仅模式、开启音频设为模式名（无后缀）、关闭音频设为不播报（未识别模式不播音频）；“模式开/关”批量设为模式开/关样式、进入播开、退出播关；两者只修改样式与音频片段，不改启用状态、播报方式/次数时长预设，也不锁定逐项选择框编辑（每个条目仍可用自己的“仅模式/模式开/关”下拉框单独覆盖）。“恢复默认”是一次性按钮，把所有可拖动触发范围恢复为从 FC 读取的原始 start/end（不改音频、样式、启用状态或次数时长）。设置与读取结果持久化在 `elrs_helper_prefs`（规则编码当前为 v3，兼容读取 v1/v2 旧数据），重连或重启后继续生效；切换状态只在链路有效时触发，修改设置/重新读取会静默重建基线。
   - 播报通过原有 `VoicePlayer`（模式播报优先级低于固定告警，可被告警打断；重复次数受总时长窗口约束）和 `VibrationPlayer`（按次数均匀分配脉冲）执行；AndroidManifest 增加 `VIBRATE` 权限。

### 告警规则（纯 Kotlin `AlertEngine`，`app/src/main/java/com/elrshelper/remote/alert/AlertEngine.kt`）

调用约定：BLE READY 时 `setBleConnected(t, true)`，断开时 `setBleConnected(t, false)`；每个遥测通知调用 `feed(nowMs, telemetry)`；每个 STATUS 响应调用 `feedStatus(nowMs, moduleConnected)`；UI 每 250 ms 调用 `tick(nowMs)`。`feed` / `feedStatus` / `tick` 返回本次应播报的告警 ID 列表（按优先级排序）。

| 优先级(引擎) | 告警 ID | 触发条件（均为最近一次遥测） | 冷却 |
|---|---|---|---|
| 1 | `module_lost` | 模块曾经连接过（遥测 flags bit7 或 STATUS flags bit0 为真），之后最新报告为未连接 | 10 s |
| 2 | `telemetry_lost` | BLE 已连接且：从未收到遥测时距连接 ≥ 3 s；或距最近遥测通知 > 2 s（严格大于） | 10 s |
| 3 | `critical_battery` | `batteryValid` 且（`remaining_pct ≤ 10` 或 电芯数 > 0 且 单芯电压 ≤ 3.3 V） | **15 s** |
| 4 | `link_lost` | `linkValid` 且（`uplink_lq == 0` 或（`elrsValid` 且 ELRS connected 位为假）） | 10 s |
| 5 | `gps_lost` | GPS 曾经有效，之后 `gpsValid` 为假且距最后一次有效 > 2 s（遥测超时期间不单独触发） | 10 s |
| 6 | `low_battery` | `batteryValid` 且（`remaining_pct ≤ 25` 或 电芯数 > 0 且 单芯电压 ≤ 3.5 V），且未触发 `critical_battery` | 10 s |
| 7 | `low_rssi` | `linkValid` 且未判定 `link_lost` 且当前有源天线 RSSI 幅值 `> 90`（越大越弱，即弱于 -90 dBm） | 10 s |
| 8 | `low_lq` | `linkValid` 且未判定 `link_lost` 且 `0 < uplink_lq < 70` | 10 s |

- 单芯电压用整数精确计算：`voltage_dv * 100 <= 阈值mV * cell_count`（`voltage_dv` 单位 0.1 V = 100 mV），避免浮点误差；`cell_count == 0` 时忽略电压条件。
- 有源天线：`active_antenna == 0 → uplink_rssi1`，否则 `uplink_rssi2`（字段为 dBm 幅值）。
- 去抖/迟滞：条件成立且距上次实际播报 ≥ 冷却时间时产生告警；冷却期内不重复；条件恢复后从活动集合清除；条件持续存在时每个冷却周期最多再次播报一次；同一次判定内 `critical_battery` 压制 `low_battery`，`link_lost` 压制 `low_rssi` / `low_lq`。
- `telemetry_lost` 活动期间，遥测派生条件（链路/电池/GPS 等）全部清除，不会用过期数据触发低电量或低链路告警；遥测恢复后按最新数据重新判定。
- `setBleConnected` 状态变化时重置活动条件、各超时基准与冷却记忆（新连接立即允许告警）；重复调用相同状态为空操作。
- `AlertEngine` 无任何 Android 依赖，可 JVM 确定性测试。

---

## 2. 目录结构

```
android/
├── settings.gradle.kts / build.gradle.kts / gradle.properties
├── gradlew / gradlew.bat / gradle/wrapper/*        (Gradle 8.9 wrapper)
├── .gitignore
└── app/
    ├── build.gradle.kts                           (AGP 8.7.3, Kotlin 2.0.21, no AndroidX)
    ├── proguard-rules.pro
    └── src/
        ├── main/
        │   ├── AndroidManifest.xml
        │   ├── java/com/elrshelper/remote/
        │   │   ├── MainActivity.kt                (UI + BLE/协议/参数/告警编排)
        │   │   ├── protocol/                      (纯 Kotlin，可 JVM 测试)
        │   │   │   ├── ProtocolConstants.kt       (UUID/opcode/能力位/常量)
        │   │   │   ├── Bytes.kt                   (LE 读写、十六进制)
        │   │   │   ├── Crc16.kt                   (CRC-16/CCITT-FALSE)
        │   │   │   ├── FrameCodec.kt              (帧 7+N 编解码与校验)
        │   │   │   ├── ChunkCodec.kt              (0xA5 分片/重组)
        │   │   │   ├── Telemetry.kt               (遥测解析 + 单位换算)
        │   │   │   ├── ParamDescriptor.kt         (描述符解析、ParamCodec 写值编码)
        │   │   │   ├── Messages.kt                (PONG/STATUS/状态枚举/请求负载)
        │   │   │   └── ProtocolController.kt      (请求队列/seq/msg_id/匹配/3s 超时)
        │   │   ├── alert/AlertEngine.kt           (纯 Kotlin 告警规则引擎 + AlertThresholds)
        │   │   ├── alert/FcModeRule.kt            (FC 模式规则/播报样式/快捷预设/范围恢复)
        │   │   ├── ble/BleClient.kt               (扫描/连接/GATT 串行队列/分片写/通知重组/重连)
        │   │   ├── voice/VoiceClip.kt             (10 个固定音频及优先级)
        │   │   ├── voice/VoicePlayer.kt           (SoundPool 预加载/优先级打断/音频焦点)
        │   │   ├── voice/ModeVoiceCatalog.kt      (FC 模式音频目录/中英片段/PREARM/别名)
        │   │   ├── settings/AlertPrefs.kt         (阈值/静音 SharedPreferences)
        │   │   ├── settings/FcModePrefs.kt        (FC 规则/朗读语言/FC 原始范围持久化 v3)
        │   │   └── ui/                            (ChannelBarsView, SettingsDialog, Ui 工具)
        │   └── res/
        │       ├── layout/                        (activity_main + 4 个 section + spinner item)
        │       ├── drawable/ color/ mipmap-anydpi-v26/ values/
        │       └── raw/*.wav                      (10 个固定语音 + 166 个 FC 模式语音)
        └── test/java/com/elrshelper/remote/
            ├── protocol/ProtocolGoldenTest.kt     (CRC/帧/分片黄金向量与重组规则)
            ├── protocol/TelemetryTest.kt          (遥测黄金向量/RSSI 归一化/RX Model ID)
            ├── protocol/ParamTest.kt              (描述符黄金向量/写值编码/范围/字符串/错误码)
            ├── protocol/MessagesTest.kt           (PONG/STATUS 黄金向量/状态码/能力位/BindingCodec)
            ├── protocol/ProtocolControllerTest.kt (队列/匹配/超时/断连/序号回绕)
            ├── protocol/FcModesTest.kt            (FC 模式响应解码)
            ├── alert/AlertEngineTest.kt           (27 条规则/冷却/优先级/重连测试)
            ├── alert/FcModeRulePresetTest.kt      (快捷预设/逐项样式/FC 范围恢复)
            ├── alert/FcModeRangeTest.kt           (区间换算/匹配/拖动范围)
            ├── alert/FcModeAlertEngineTest.kt     (模式播报触发/静默基线)
            ├── alert/FcModeAlertTimingTest.kt     (次数/时长窗口)
            ├── settings/FcRuleCodecTest.kt        (规则 v1/v2/v3 编解码与迁移)
            ├── voice/VoiceClipTest.kt             (10 个 ID 映射与优先级一致性)
            └── voice/ModeVoiceCatalogTest.kt      (84 个模式音频选项/中英映射/PREARM)
```

---

## 3. 构建与测试

环境要求：JDK 17、Android SDK（`platforms;android-35`、`build-tools;35.0.0`）、Android 环境变量 `ANDROID_HOME`（或 `android/local.properties` 中的 `sdk.dir`）。不需要安装 Gradle，仓库自带 wrapper（8.9）。

```powershell
cd android
# Windows PowerShell / cmd:
.\gradlew.bat testDebugUnitTest --console=plain
.\gradlew.bat assembleDebug --console=plain
.\gradlew.bat lintDebug --console=plain
# Linux / macOS / Git Bash:
./gradlew testDebugUnitTest assembleDebug
```

- Debug APK：`android/app/build/outputs/apk/debug/app-debug.apk`
- 单元测试报告：`android/app/build/reports/tests/testDebugUnitTest/index.html`
- Lint 报告：`android/app/build/reports/lint-results-debug.html`

本次在临时目录安装的便携工具链（`%TEMP%\opencode\android-tools`、`%TEMP%\opencode\android-sdk`、`%TEMP%\opencode\gradle-home`）仅用于构建，没有进入仓库；项目本身不需要代理配置。

### 本次验证结果（2026-12-21）

| 检查 | 结果 |
|---|---|
| `gradlew.bat testDebugUnitTest --offline` | **BUILD SUCCESSFUL** — 136 个 JVM 测试全部通过（AlertEngine 27、ProtocolGolden 15、Param 14、ProtocolController 11、Messages 9、Telemetry 9、VoiceClip 3、ModeVoiceCatalog 7、FcRuleCodec 10、FcModeRulePreset 6、FcModeRange 6、FcModeAlertTiming 4、FcModeAlertEngine 12、FcModes 3） |
| `gradlew.bat assembleDebug --offline` | **BUILD SUCCESSFUL** — `app-debug.apk` **9,695,786 字节（9.25 MiB）**（含 176 个未压缩 WAV，debug 签名） |
| `gradlew.bat lintDebug --offline` | **0 errors**，164 warnings（HardcodedText / SetTextI18n / UnusedResources / Overdraw 等非阻断项；无 NewApi/InlinedApi 警告） |
| 运行时依赖 | `:app:dependencies --configuration debugRuntimeClasspath` 仅 `org.jetbrains.kotlin:kotlin-stdlib:2.0.21`；测试仅 `junit:junit:4.13.2` |
| 权限检查（`aapt2 dump badging`） | `BLUETOOTH_SCAN`（`neverForLocation`）、`BLUETOOTH_CONNECT`、`BLUETOOTH`/`BLUETOOTH_ADMIN`（maxSdk 30）、`ACCESS_FINE_LOCATION`/`ACCESS_COARSE_LOCATION`（maxSdk 30）、`VIBRATE`；**没有 INTERNET 权限** |
| APK 内容 | `classes*.dex` 共 9 个（主 dex 为 Kotlin stdlib，其余为应用类；debug 原生 multidex）；10 个固定告警 WAV + 166 个 FC 模式 WAV 全部 `method=0`（未压缩存储）并随包携带；无 AndroidX/Material 资源 |
| DEX 兼容性检查 | 未引用 `BluetoothStatusCodes` 类（`SUCCESS` 常量已内联），API 26..30 设备不会因该类（API 31 引入）出现验证问题 |

**黄金向量**：`ProtocolGoldenTest` / `TelemetryTest` / `ParamTest` / `MessagesTest` 中的十六进制向量由一份独立于 Kotlin 实现的参考脚本（按 `docs/ble-protocol.md` 的字段表编写，放在 `%TEMP%\opencode\golden\`，未提交）生成后硬编码到测试中，覆盖 CRC 检查值 `0x29B1`、PING/AUTH/GET_STATUS/ENTER_CONFIG/EXIT_CONFIG/GET_PARAM/WRITE_PARAM/RELOAD_PARAMS 各类帧、50 字节帧拆分为 4 个分片、502 字节最大负载帧（**7 + 502 = 509 字节**，32 个分片）、128 字节遥测、9 种参数描述符、PONG 与 STATUS。

> 说明：规范文档中 “Total frame length is 8 + N” 系笔误，已由文档维护者更正为 **7 + N**（5 字节帧头 + N 字节负载 + 2 字节 CRC）。`FrameCodec` 与所有测试向量按字段表使用 7 + N。

---

## 4. 权限与运行时授权

| 权限 | API 范围 | 用途 |
|---|---|---|
| `BLUETOOTH_SCAN`（`usesPermissionFlags="neverForLocation"`） | 31+ | BLE 扫描 |
| `BLUETOOTH_CONNECT` | 31+ | 连接、发现服务、通知、开启蓝牙请求 |
| `BLUETOOTH` / `BLUETOOTH_ADMIN` | ≤ 30 | 旧版 BLE |
| `ACCESS_FINE_LOCATION` + `ACCESS_COARSE_LOCATION` | ≤ 30 | Android 10/11 BLE 扫描结果所必需的位置权限 |
| `VIBRATE` | 全部 | FC 模式播报振动（普通权限，无需运行时授权） |

- API 31+ 首次点击“扫描”时请求 `BLUETOOTH_SCAN` + `BLUETOOTH_CONNECT`；API 26..30 请求精确+粗略位置权限（Android 10/11 需选择“精确位置”才能获得扫描结果）。
- 权限被拒绝时在连接信息区给出说明；再次点击“扫描”会重新请求。蓝牙关闭时通过 `ACTION_REQUEST_ENABLE` 请求开启，开启成功后继续原操作。
- 无 `POST_NOTIFICATIONS`、无 `INTERNET`、无后台定位。

---

## 5. 已知限制与未验证项

- **仅前台运行（MVP 范围）**：不包含前台 Service。Activity 处于后台/锁屏时 Android 可能挂起或回收进程，BLE 连接与语音告警不保证继续工作；`onDestroy` 会停止扫描、关闭 GATT、取消全部回调并释放 SoundPool/AudioFocus。
- **未做真机/模拟器 UI 与 BLE 联调**：当前构建环境没有 Android 设备或模拟器（`adb devices` 为空）。已验证编译、Lint、JVM 单元测试（含协议与告警黄金向量）与 APK 打包；真实 ELRS-Helper 固件上的端到端连接、通知、参数加载时序仍需在真机上确认。
- 锁定竖屏（manifest `screenOrientation="portrait"` + `configChanges`）；不支持横屏布局。
- 单设备单连接；仅内存保存状态，进程被杀后需重新连接与认证。
- 自动重连最多 3 次（1.5 秒间隔），失败后需手动“扫描”或“认证 / 重连”；重新连接后需要重新 PIN 认证（使用“认证 / 重连”按钮时会自动认证）。
- 参数类型 `UINT64` / `INT64` 与未知类型仅只读展示；`hidden` 字段及其子树隐藏不显示（模块刷新后可见时再出现）；`BACK` 仅作为只读标签显示；`SELECT` 无选项时显示占位项且不会写入。
- Binding Phrase 设置需要 ELRS 4.1+ 模块固件；短语保存在本机上次输入值，模块无法回读短语；写入后模块重启约 200 ms，BLE/CRSF 会短暂断开并需重新进入配置模式。
- RX Model ID 只有固件处于配置/设置模式时才会通过 CRSF 从接收机参数读取；从未进入配置模式的全新连接在型号不匹配时显示 `RX Model ID: 未知`，进入过一次配置模式后保留最近一次读取值并持续用于监视模式遥测。
- 参数范围依赖固件下发的 `min`/`max`/`float_min`/`float_max`：`min == max == 0` 的整数描述符或 `float_min == float_max == 0` 的浮点描述符按“未提供范围”处理（仅按 CRSF 类型范围校验/不限制浮点范围）；`string_max_len == 0` 时回退到 57 字节上限。
- `RF 模式`、`TX 功率` 直接显示协议原始索引值（未内置 CRSF 表映射为具体速率/功率文本）；高度、速度、航向、姿态仅做规范规定的单位换算。
- FC 功能读取依赖：FC 固件启用 `USE_MSP_OVER_TELEMETRY`（BF/INAV 常见目标默认启用）、接收机以 CRSF 协议输出到 FC、ELRS 链路已连接且遥测比例非 Off。读取在低遥测比例下可能需要数秒到数十秒；固件会按请求重试与超时。INAV 使用内置永久 ID 名称表（INAV 8/9 的稳定映射），未收录的新 ID 回退为 `MODE <id>`。`MSP_MODE_RANGES_EXTRA`（AND/联动模式逻辑）未读取，每个已分配区间独立作为一条规则；多区间同一模式会显示为多条规则（INAV 的 AND 逻辑多条件模式下需注意）。
- `low_rssi` 以有源天线 RSSI 幅值（dBm 绝对值）判定：幅值 `> 阈值` 时告警，默认阈值 90（约 -90 dBm）；数值越大表示信号越弱。旧版本保存的 `threshold_low_rssi` 使用相反语义，升级后不再读取，首次启动使用新默认值 90。
- 界面文案全部为中文并直接写在布局/Kotlin 中（单语言应用，Lint 有对应 HardcodedText/SetTextI18n 警告）。
- 仅构建 debug APK（使用 Android 默认 debug 签名）；release 未配置签名。
