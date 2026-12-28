# ELRS Helper — Android BLE 客户端（协议 v1）

原生 Android 应用：Kotlin + XML Views，`android.app.Activity` 单 Activity，**不使用 AndroidX / Compose / TTS**；主界面全部为原生 View，仅“主题编辑器”页使用 Android framework `WebView` 离线承载 `tools/simulator`。网络仅用于版本更新检查与内置 WiFi OTA，且明文 HTTP 仅对模块 OTA 地址 `10.0.0.1` 放开。
运行时依赖只有 Kotlin stdlib（`org.jetbrains.kotlin:kotlin-stdlib:2.0.21`，由 Kotlin 插件自动添加），其余全部是 Android framework API。

对应固件协议：[`../docs/ble-protocol.md`](../docs/ble-protocol.md)（BLE GATT v1，权威规范）。  
应用包名/应用名：`com.elrshelper.remote` / `ELRS Helper`；`minSdk 26`，`compileSdk/targetSdk 35`。

---

## 1. 已实现功能

1. **连接与状态**
   - 扫描名称以 `ELRS-Helper` 开头（默认是 `ELRS-Helper-XXXX`，模块首次启动生成随机 4 位后缀并保存，也支持自定义名称）或广播完整 128-bit 服务 UUID 的设备，列表中显示设备广播的实际名称；首次启动在有权限且蓝牙开启时自动扫描，扫描 12 秒后自动停止。
   - 发现设备后 1.1 秒自动连接信号最强者；也可在设备下拉列表中选择后手动“连接”。
   - 连接流程：`connectGatt(TRANSPORT_LE)` → 发现服务（完整 UUID）→ 依次启用 Response / Telemetry 通知（CCCD `0x2902` = `01 00`）→ 请求 MTU 247（失败则退回默认 23）→ READY。默认按 16 字节数据分片；若 PONG 能力位 bit6 表明固件支持大分片，连接后自动用 1 字节 `PING` 协商 `min(128, MTU-7)` 字节数据分片（按当前连接重置，失败保持 16 字节分片）。
   - 所有 GATT 操作经单一串行队列执行（一次一个未完成操作，每个操作 2.5 秒超时）。
   - 非用户主动断开时自动重连，最多 3 次、间隔 1.5 秒；未就绪时按钮显示 `扫描`/`连接`（连接中显示 `断开`），READY 时两个按钮改为 `断开` / `取消配对`。
   - 状态区显示：BLE 状态、设备地址、模块名称/固件、Helper 固件/协议版本/MTU、当前模式（监控/配置）、认证状态（`未配对`/`只读`/`已配对`）、BLE 是否占用配置、能力位、队列/状态消息。
   - 连接就绪后先发 `PING`，随后每 2 秒轮询 `GET_STATUS`（等待 `params_loaded` 或参数加载期间加速到 150 ms，进入配置后首次 100 ms）以刷新状态并在配置模式下保活；`PING` 结果更新能力位、Helper 固件版本并触发大分片协商。
   - **配对与只读模式**（PONG 能力位 bit9）：连接后若本机未保存该模块地址的 token，先发 `GET_THEME` 取得模块当前主题，再发 `PAIR_STATE`；未授权时弹出主题化静态提示框，按钮顺序为「配对」（实心填充）、「只读连接」（描边不填充）。连接卡片下方始终显示独立的「连接管理」常驻按钮（未连接或固件不支持能力位 bit10 时禁用），不放在弹窗内；弹窗内可查看/修改模块蓝牙名称、查看全部已获授权设备并删除，详见下一条。只读模式仅查看遥测，配置/参数操作会提示需要配对；已连接时第二个按钮在只读/未配对状态下显示「配对」，点击直接发起配对（不再禁用），已配对状态下显示「取消配对」。选择「配对」会发 `PAIR_REQUEST`，模块屏幕与 APP 弹出同一随机 6 位配对码：APP 弹窗是静态显示（无涟漪和预选框动画），仅采用模块 `GET_THEME` 返回的颜色和经典/ELRS 风格，并带「取消配对」按钮；手机端无需点击确认，只需在模块屏幕上确认（UP/DOWN 选择、CENTER 确认、LEFT 取消），模块确认后立即生成并返回随机 token。APP 按模块 BLE 地址持久化 token 到 SharedPreferences `elrs_helper_pair_tokens`（键 `token_<address>`），下次连接自动 `PAIR_TOKEN_AUTH`，无需再次输入配对码。一个模块可保存最多 8 台手机 token，一台手机也可保存多个模块的 token。
   - **取消配对与连接管理**：已配对连接点击 `取消配对` 先弹静态主题化二次确认（按钮顺序「保留配对」（填充）/「确认取消配对」（描边警示色），默认选中「保留配对」），确认后发 `PAIR_UNPAIR`，模块删除当前 token 并退出配置（如占用），APP 删除本地 token 并转为只读，此时第二个按钮变为「配对」。连接卡片上的常驻「连接管理」按钮打开弹窗：顶部 `GET_PAIRS` 读取并显示模块当前蓝牙名称（可修改为 1..24 字节可显示字符并保存，保存后断开连接重新广播时生效；只读连接不可改名），下方列出模块保存的全部已授权设备及 `ID`，其中与当前连接 token 匹配的一项标记 `（本机）`；配对手机发起 `PAIR_REQUEST` 时始终附带本机名称标签；标签为空的设备显示为「已配对设备 N」。已配对连接可点每行「删除」单独删除（静态二次确认后发 `DELETE_PAIR`；删除本机时 APP 同时清除本地 token 并转只读），也可点「全部删除」走 APP 二次确认（默认选中「取消」，按钮顺序「确认清除」/「取消」）→ 发 `PAIR_CLEAR` 并在模块屏幕弹物理确认框，模块确认后删除全部 token 并将当前连接转为只读/未配对；全部删除在只读/未配对连接下也可用，无已配对手机时提示「模块暂无已配对手机」，模块取消或 30 秒超时提示失败；等待模块确认期间连接管理与清除相关按钮禁用。只读模式下不会再发送 `PAIR_UNPAIR`，也不能单删或改名。

2. **实时遥测**（Telemetry 通知 `0xE0`，128 字节）
   - 链路：RSSI1、RSSI2、LQ、SNR、有源天线（0/1 → 1/2）、RF 模式、TX 功率索引、好/坏包计数、下行 RSSI/LQ/SNR。RF 模式由 `RfModeCodec` 按 STATUS 上报的模块固件主版本解析 CRSF RF mode 编号（ELRS 3.x / 4.x 编号表不同）：识别为 ELRS 速率文本（如 `500Hz`、`100 Full`、`D250Hz`、`F1000Hz`、`X150Hz`）；版本未知时只解析两版一致的编号，其他编号或未收录编号回退显示原始数字。RSSI 使用正 dBm 幅值：ELRS 线值是有符号负 int8（如 -48 编码为 0xD0=208），固件与 `TelemetryCodec.rssiMagnitude` 都归一化为幅值（raw=0 → 0，raw≥128 → 256−raw，否则 raw），界面显示为 `-N` / `--`（下行 `-N dBm` / `--`）。
   - ELRS：已连接/未连接、已解锁/未解锁、型号匹配/不匹配、状态消息。型号不匹配时在 ELRS 行显示 `型号不匹配（RX Model ID: N/Off/未知）`，其中 RX Model ID 来自遥测字节 126（`0xFF` 表示尚未读到；`0xFE` 显示 Off）；固件在配置/设置模式下通过 CRSF 直连 RX 地址 `0xEC` 读取接收机参数 `Model Id` 并保留最近一次读到的值。
   - 顶部标题横向铺满（`FullWidthTitleView` 按可用行宽缩放 “ELRS HELPER” 字体，使文字左右边缘贴近内容区两端，标题区不再放按钮）；告警开关与阈值按钮位于“实时遥测”卡片右上角。
   - 电池：电压 V、电流 A、剩余 %、电芯数、单芯电压、已用容量 mAh。
   - GPS：纬度/经度（度，6 位小数）、卫星数、高度 m（原始值 − 1000）、速度 km/h、航向 °。
   - 姿态与飞行模式：俯仰/横滚/偏航（rad×10000 → 度）、飞行模式文本。
   - 16 通道：轻量自定义 `ChannelBarsView`（2 列 × 8 行）显示原始值 172..1811 与条形。
   - 有效性处理：每组按对应 valid 位显示“有效 / 过期 / --”，无效或过期时数值显示 `--`；超过 2 秒无遥测时顶部 chip 显示“遥测过期 x.xs”，所有数据变为 `--` 且曾有效的分组标为“过期”。
   - 布局：LQ（上/下行）与电池电压/剩余区域去掉内层灰框和 10dp 内边距，主数值 `HeroValue` 放大到 36sp、单位 14sp，`SegmentedBarView` 分段条加高到 10dp，内容铺满卡片宽度。
   - 遥测面板顶部实时显示当前语音告警条件摘要。

3. **配置模式 / 参数设置（合并为同一张卡片）**
   - “配置模式”与“参数设置”合并为单张卡片（标题“配置模式 / 参数设置”，`section_config.xml`；原 `section_params.xml` 已删除，所有控件 ID 保持不变），卡片内以分隔线区分配置模式操作与参数设置区域。
   - `进入配置模式` / `退出配置模式` 按钮；进入配置模式直接发送请求（无二次确认），退出配置模式仍弹出确认对话框说明参数列表会被清空（RC 转发始终正常）。
   - 进入/退出成功（响应状态 0）分别播放 `config_enter.wav` / `config_exit.wav`（`CONFIG_ENTER_RESP=0` / `CONFIG_EXIT_RESP=0` 时触发，静音时不播放）。
   - 进入成功后快速轮询 `GET_STATUS` 直到 `params_loaded`（bit2）置位，然后自动读取参数；超时/出错有状态提示并在稍后自动重试。配置模式下固件保持 RC 转发正常，只在 BLE 侧暂停周期性遥测通知以让出 BLE 带宽给参数读取，退出配置后立即恢复；`AlertEngine.setConfigMode` 在配置模式期间暂停遥测派生告警（保留 STATUS 驱动的 `module_lost`），退出时重新开始遥测丢失计时，避免把固件主动静默误报为“遥测丢失”。
   - 断开连接时提示固件会自动退出配置模式（RC 转发不受影响，固件行为），应用清空配置/参数/认证状态。
   - 失败状态完整映射：`AUTH_REQUIRED` / `BUSY`（物理界面占用）/ `NO_MODULE` / `FAILED` / `NOT_OWNER`。

4. **参数读写**
   - 在 AUTH + CONFIG + `params_loaded` 后，按设备 ID（STATUS `device_id`，通常 `0xEE`）流水线读取字段 `1 .. param_count-1`（上限 64）：`ProtocolController` 允许最多 4 个 `GET_PARAM` 同时在途（`PARAM_FETCH_WINDOW = 4`，按响应 `seq` 匹配；`pipelinedOpcodes` 仅包含 `GET_PARAM`，其他控制/状态请求仍严格串行，避免旧 STATUS 覆盖配置模式切换结果，序号 1..255 回绕时跳过仍在途的 seq），大分片协商成功后每个响应帧的分片数从最多 32 降到最多 4；字段 0 是模块未使用的根目录，固件返回 `NOT_FOUND`，应用不再请求或显示。单个字段遇到 `TIMEOUT` / `SEND_FAILED` / 可重试状态或格式错误时最多重试 3 次（180 ms 延迟重试，期间继续填充其他字段的流水线窗口）；`NOT_FOUND` 跳过该字段继续读取其余字段；全部字段读完才替换参数树。
   - 参数行只显示 label（不再显示类型、选项数量或范围副标题），右侧显示当前值/编辑控件；`INFO` 行仍在 label 下方显示说明文本。
   - 按 `parent_id` 构建树（DFS 前序）并按层级缩进显示；文件夹/设备行带背景与标题色；`BACK` 为只读标签；`UINT64`/`INT64`/未知类型只读显示。
   - `hidden` 字段（类型字节 bit7）及其子树（父级 hidden 的子孙）直接隐藏，不占列表项；模块在写入后重读参数树并改变 hidden 标志时，应用通过 `params_revision` 刷新整棵树，隐藏项重新出现时会重建对应行。
   - **Model ID / Model Match**：从 Model Match 参数的 unit `(ID: NN)` 解析出合成 `Model ID` 行（值显示 `ID: NN`，未读到显示 `—`）放在列表最上方，原 Model Match 参数紧随其下并用原生 `Switch` 呈现（对应 Off/On 选项索引写入）；原位置的 Model Match 不再重复显示。`Model ID` 行右侧“修改”按钮可输入 `0–63` 并通过 `0x25 SET_MODEL_ID` 发送；固件校验后保存到 NVS、向高频头发送 CRSF model-select 命令并在约 250 ms 后刷新参数树，应用快速轮询 `params_revision` 回读更新后的 `Model Match` unit。固件会在空闲空隙向高频头发送该 Model ID（启动、模块上线/复位、ID 改变或退出配置会话时），配置会话期间也不暂停 RC 转发，不再只依赖遥控器自身的 model-select 帧。
   - **Binding Phrase**：在 `Bind` 行下方插入合成 `Binding Phrase` 行（右侧“设置”按钮；不显示“未设置”或上次输入的短语）。标题下一行用小号文字显示模块 UID（`UID: A1B2C3D4E5F6`，或 `UID: 读取中…` / `UID: 读取失败` / `UID: 需 ELRS 4.1+ 模块`）：参数树读取完成后应用自动轮询 `0x23 GET_UID` 直到模块返回有效 UID（固件通过 MSP-over-CRSF 读取并缓存，模块重启后重新读取）。对话框限制 1–16 字节 UTF-8（留空表示清除），通过 `0x24 SET_BIND_PHRASE` 发送，本地 `elrs_helper_prefs` 仅保存 `bind_phrase_last` 用于下次预填（模块不提供短语回读）。需要 ELRS 4.1+ 模块固件，写入后模块约 200 ms 重启并重新绑定，CRSF 链路/CONFIG 会短暂断开；应用随即清空旧 UID，模块恢复并重新加载参数树后自动读取新 UID。
   - **选项过滤**：SELECT 选项中的空占位项不显示；`HT Start Channel` 的 `EdgeTX` 选项不显示（保留其余选项的原始线索引，写回仍使用原索引）；如果当前值正好是被过滤掉的选项，则在下拉列表首位显示不可写的占位项（`EdgeTX（不可选）` 或 `(当前值 #N)`），用户选择其他选项即可正常写入。
   - 编辑控件：
     | 类型 | 控件 | WRITE_PARAM 值字节 |
     |---|---|---|
     | `SELECT` | Spinner（`text` 按 `;` 拆分选项） | 选中索引 1 字节（0..255），`QUEUED` 后回读 |
     | `UINT8` / `INT8` | 数值对话框（整数） | 1 字节，范围校验 |
     | `UINT16` / `INT16` | 数值对话框（整数） | 2 字节 **大端**，范围校验 |
     | `UINT32` / `INT32` | 数值对话框（整数，支持 0..4294967295） | 4 字节 **大端**，范围校验 |
     | `FLOAT` | 小数对话框（`.` 或 `,`） | 4 字节 **大端** 有符号 int32 定点数（`round(value × 10^decimals)`，与 CRSF FLOAT 一致） |
     | `STRING` | 文本对话框 | UTF-8 字节 + 结尾 `0x00`（总长 ≤ `min(string_max_len, 57)` 字节，中文每字 3 字节） |
     | `COMMAND` | “执行”按钮 + 二次确认 | 单字节 `0x04` |
   - 范围校验：整数 = CRSF 类型范围 ∩ 描述符 `min..max`（`min == max == 0` 或无效区间视为未提供范围，回退到类型范围；`UINT32` 的 min/max 按 32 位位模式解释，如 `max = -1` → `4294967295`）。FLOAT 仅在 `float_min..float_max` 有效（非 NaN/Inf、`min <= max` 且不同时为 0）时校验，始终拒绝 NaN/Inf。
   - `GET_PARAM` 失败时错误映射：`AUTH_REQUIRED` / `NOT_CONFIG` / `NOT_LOADED` / `NOT_FOUND`（单个字段缺失会跳过继续）/ `BAD_ARGS`。
   - `WRITE_PARAM` 状态映射：`QUEUED` 后 350 ms 与 1500 ms 各回读一次该字段；`AUTH_REQUIRED` / `NOT_CONFIG` / `NOT_LOADED` / `NOT_FOUND` / `BAD_VALUE` / `TX_QUEUE_FULL` / `BAD_ARGS` 在参数状态行显示红色错误并 Toast；写失败时 Spinner 恢复原值。
   - `重载参数` 按钮发送 `RELOAD_PARAMS`，成功后等待 `params_loaded` 再重新读取。
   - `GET_STATUS` 发现 `params_revision` 变化时，防抖 450 ms 后自动重新读取整棵参数树；`params_loaded` 清除时清空参数列表并等待重新加载。固件在每次成功写入后 800 ms 防抖触发一次完整 CRSF 参数树重载（重载期间旧缓存保持可读），完成时递增 `params_revision`，因此写入后隐藏项、动态选项列表和值会自动刷新。
   - 参数状态行 / 空占位文本覆盖：未连接、未认证、监控模式、等待 `params_loaded`、读取进度 `x/N`、读取失败自动重试（约 5 秒）、重载中、已加载字段数与修订号等。

5. **固定语音告警（无 TTS、无网络）**
   - 10 个固定告警 WAV 由 `../shared/voice/raw/` 母版经过 `tools/audio/build_fixed_clips.py` 离线处理生成到 `app/src/main/res/raw/`（16 kHz 单声道 16-bit PCM，`aapt` 不压缩存储）：`tools/audio/voice_dsp.py` 施加 +6 dB 增益和 4 ms look-ahead 峰值限制器（0.985 满幅上限，峰值样本 32275），在不削波的前提下尽量把 SoundPool 1.0 最大播放音量拉高一倍。`shared/voice/raw/` 母版保持未增强。
   - `VoicePlayer`：`SoundPool`（`maxStreams = 1`）启动时预加载 10 个音频，语言模式音频在后台线程预加载；时长通过流式读取 WAV 头部（`fmt `/`data` chunk，不读完整文件）计算；`AudioAttributes(USAGE_MEDIA, CONTENT_TYPE_SPEECH)`；播放前请求 `AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK`（API 26+ `AudioFocusRequest`），播放结束或丢失焦点时放弃焦点/停止。
   - 同一时间只播一个音频；更高优先级的新告警会打断正在播放的低优先级告警；否则按优先级排队（同级先进先出、同音频去重）；排队的告警在播放前若条件已恢复则丢弃。
   - 静音开关（实时遥测卡片右上角按钮，持久化到 SharedPreferences）立即停止当前音频并丢弃队列，同时屏蔽新的语音（包括配置进入/退出提示音）。
   - 阈值设置对话框（`阈值` 按钮）：低 LQ 阈值（默认 70%）、低 RSSI 阈值（输入负数 dBm，默认 -90 dBm）、低电量单芯电压（默认 3.70 V）、严重低电量单芯电压（默认 3.50 V）；已移除低电量/严重低电量百分比阈值。所有告警共用一组重复设置，**默认 `单次`（1 次）**：`单次` 时可设置播报次数（1–10 次，默认 1），每次触发由 `VoicePlayer` 连续播放指定次数，之后保持静默直到条件恢复再次触发；`持续` 时可设置播报间隔（1–120 s，默认 10 s），条件持续期间按间隔重复播报。带输入校验与“恢复默认”（恢复为单次 1 次等默认值），保存到 `elrs_helper_prefs` 并立即应用到正在运行的 `AlertEngine`。

6. **FC 通道功能读取与播报（MSP-over-CRSF）**
   - 固件在监控/RC 转发模式下通过 ELRS 的 MSP-over-CRSF 隧道读取 BF/INAV 的 `FC_VARIANT`、`API_VERSION`、`FC_VERSION`、`RX_MAP`、`MODE_RANGES`；BF 额外读取 `BOXIDS`/`BOXNAMES`（含分页与校验），INAV 跳过 `BOXIDS`/`BOXNAMES` 并按内置 INAV 永久模式 ID 表解析名称（INAV 无分页且 MSP 遥测响应缓冲可能放不下完整 BOXNAMES）。结果异步逐条缓存（最多 40 个模式范围）；BLE 新增 `0x30 FC_FETCH_START`、`0x31 FC_FETCH_STATUS`、`0x32 FC_GET_MODE` 与能力位 bit5。
   - 读取可靠性：应用对每个 FC 请求单独重试最多 3 次（250–400 ms 间隔，覆盖 BLE 超时/发送失败和 FC `TIMEOUT`/`BAD_RESPONSE` 等瞬态错误），整个读取流程在瞬态失败（含 BLE 超时/发送失败、FC 超时/错误响应、解码失败、`NOT_READY`/`BUSY`/`IDLE`）时自动整体重试最多 2 次（间隔 700 ms）；重试期间状态行提示剩余重试次数。
   - 应用“通道功能播报”卡片：显示读取进度、FC 类型/固件/API/RX 映射与模式列表；读取结果参照 Betaflight/INAV Configurator 的 Modes/Auxiliary 页样式呈现：模式信息块按状态着色（实时通道落入区间为橙色 ON，未激活/无遥测为中性 OFF/—，播报关闭为暗红），下方显示 AUX 通道、Min/Max（μs）、900–2100 µs 区间滑条、200 µs 刻度与实时通道位置标记（`ModeRangeBarView` 自绘，不使用 WebView）。区间条按 BF Configurator 交互支持拖动：左右端点分别修改 Min/Max，拖动橙色区间整体平移，25 µs 步进吸附、最小宽度 25 µs 并限制在 900–2100 µs；拖动时 Min/Max 与激活状态实时更新，松手后写入本地规则（不写回 FC；读取 FC 只是单次导入，后续配置本地可改；同时保存 FC 原始范围用于恢复默认；再次读取 FC 时未拖动过的范围跟随 FC 新值，已拖动过的范围保留，并把 FC 原始范围更新为本次读取值供“恢复默认”使用）。每个模式（AUX 通道 + 25 µs 步进区间，换算与 BF/INAV `crsfReadRawRC` 一致）在信息块内提供三个下拉选择框：播报方式（语音 / 振动）、次数/时长预设（1x/2x/3x/4x/5x/1s/2s/3s/4s/5s；`Nx` 播报 N 次，语音窗口 N×4 秒、振动在 1 秒内脉冲 N 次；`Ns` 语音在 N 秒内最多重复 10 次、振动持续 N 秒），以及位于语音/次数后面的单独播报样式（仅模式 / 模式开/关）。新读取规则默认“语音 + 1x + 模式开/关”并启用，读取完成或修改下拉选项后不会立即播报：规则会以之后收到的第一帧新鲜遥测建立静默基线，首次实际发生模式变化时才触发。静音同时关闭语音与振动。
   - 语音片段从中英两套 EdgeTX v2.12.3 语音包（GPL-2.0）离线生成，覆盖 49 个模式和通用开/关，共 298 个 16 kHz 单声道 16-bit WAV（`res/raw/mode_<zh|en>_<key>.wav` 为不带开/关后缀的仅模式音频，`mode_<zh|en>_<key>_<on|off>.wav` 为开/关音频，生成脚本 `tools/audio/build_mode_clips.py`，所有模式音频同样经 +6 dB 增益与峰值限制处理，峰值样本 32275）；全局可选中文/English 播报语言。新增覆盖 22 个 Betaflight/INAV 模式（`osd_off`、`telemetry`、`beeper`、`blackbox`、`blackbox_erase`、`failsafe`、`headfree`、`headadj`、`home_reset`、`auto_tune`、`fpv_angle_mix`、`lights`、`leds_off`、`gps_rescue`、`brake`、`pit_mode`、`loiter`、`servo_autotrim`、`auto_level_trim`、`stick_commands_disable`、`soaring`、`mission`），其中中文语音包缺少对应短语的新模式复用整段英文音频；未收录模式（如 CAMSTAB、GCS NAV、USER1..4、相机/云台控制）仍使用通用开/关音频并可手动改选。PREARM（预解锁）在 EdgeTX 语音包中没有单独的裸音频：仅模式/开使用 `preact.wav`，关使用 `off.wav`。功能块在“快捷设置”行提供三个按钮：“仅模式”“模式开/关”和“恢复默认”。“仅模式”批量把所有模式的播报样式设为仅模式、开启音频设为模式名（无后缀）、关闭音频设为不播报（未识别模式不播音频）；“模式开/关”批量设为模式开/关样式、进入播开、退出播关；两者只修改样式与音频片段，不改启用状态、播报方式/次数时长预设，也不锁定逐项选择框编辑（每个条目仍可用自己的“仅模式/模式开/关”下拉框单独覆盖）。“恢复默认”是一次性按钮，把所有可拖动触发范围恢复为从 FC 读取的原始 start/end（不改音频、样式、启用状态或次数时长）。设置与读取结果持久化在 `elrs_helper_prefs`（规则编码当前为 v3，兼容读取 v1/v2 旧数据），重连或重启后继续生效；切换状态只在链路有效时触发，修改设置/重新读取会静默重建基线。
   - 播报通过原有 `VoicePlayer`（模式播报优先级低于固定告警，可被告警打断；重复次数受总时长窗口约束）和 `VibrationPlayer`（按次数均匀分配脉冲）执行；AndroidManifest 增加 `VIBRATE` 权限。

7. **主题编辑器（仅编辑 / 导出 `assets.bin`）**
   - 主界面标题区“主题编辑器”按钮进入独立全屏 `ThemeEditorActivity`（锁定竖屏、黑色状态栏/导航栏；系统栏与输入法 inset 施加在 `FrameLayout` 容器上，由容器避让状态栏，避免 WebView 自身忽略 padding 导致顶栏压到状态栏）。
   - 直接复用仓库 `tools/simulator` 网页编辑器，不维护第二份副本：Gradle `syncThemeEditorAssets` 在构建时把运行时文件同步到 `app/build/generated/themeEditorAssets/theme_editor` 并打包进 APK 的 `assets/theme_editor/`（排除 `test/`、`README.md`、`package.json`、`sw.js`、`vendor/ui.wasm`、`vendor/esptool-js-0.7.1.js`、`vendor/LICENSE-esptool-js.txt`）。
   - 页面从虚拟 HTTPS 源 `https://appassets.androidplatform.net/theme_editor/index.html` 加载，由 `WebViewClient.shouldInterceptRequest` 从 APK assets 读取（不使用 `file://`，编辑器自身不访问网络；APP 的更新检查与 WiFi OTA 使用独立网络权限）；ES 模块、`fetch('vendor/ui.rv32.elf')`、RV32 固件预览、图片/字体处理与容器导出逻辑沿用网页端。
   - 文件导入使用 `WebChromeClient.onShowFileChooser` → 系统 `ACTION_OPEN_DOCUMENT` 多选（不请求存储权限）；导出由 JS 桥 `AndroidThemeEditor.exportAssets(base64, "assets.bin")` 交给 `ACTION_CREATE_DOCUMENT`，由系统文件选择器选择位置并写入 `assets.bin`（上限 640 KB，与固件 `assets` 分区一致）。
   - App 内为**仅编辑 / 导出**模式：隐藏“烧写(Flash)”与 PWA 安装按钮，不加载 WebSerial / esptool-js；网页/PWA 端仍保留原有的直接 WebSerial 烧写。预览区五向控制改为五个可见按钮（上 / 左 / 确认 / 右 / 下），已移除摇杆与拖动映射；快捷页顺序除拖动外提供 ▲/▼ 按钮以适配触屏；工程自动保存在 WebView `localStorage`（清除应用数据会清空）。
   - 左侧 7 个页面缩略图（设备页 + 6 个快捷页）由同一真实固件实例逐页抓取（`body[data-thumbnails="firmware"]`），抓取会等每次翻页溶解完全结束，避免橙色转场残留；默认 ELRS 主题加载期间显示由真实固件渲染的 `previews/*.png`，其他主题重建期间显示中性占位，仅模拟器不可用时回退 `scenes.js` 静态绘制；五向按钮改为 10 px 圆角矩形，移除预览框向下投影，消除“上”按钮顶部黑色渐变。

8. **软件设置 / 深色浅色 / 语音音量 / 版本更新 / WiFi OTA**
   - 主界面标题区新增“软件设置”按钮（位于“主题编辑器”右侧），进入独立页面 `AppSettingsActivity`，包含四块：外观（深色/浅色）、声音（语音音量）、版本更新（APP/模块版本、检查更新、两个自动检查开关）、关于（项目地址 `https://github.com/SchrodiL/ExpressLRS-Helper` 与 QQ 群 `https://qm.qq.com/q/LIcQjd0Ec`，可点击打开）。设置保存在 SharedPreferences `elrs_helper_app_prefs`（`theme_mode` 默认 `dark`、`voice_volume_percent` 默认 `100`、`auto_check_app_update` 与 `auto_check_module_update` 默认 `true`）。
   - **主题**：`AppTheme.wrap` 在各 Activity `attachBaseContext` 中按保存的主题覆盖 `Configuration.uiMode`（`UI_MODE_NIGHT_NO/YES`）。深色调色板保留在默认 `values/colors.xml`，浅色覆盖在 `values-notnight/colors.xml` 与 `values-notnight/themes.xml`（`windowLightStatusBar=true`）；`Ui.applyChip`、`Ui.metricCell`、`ChannelBarsView`、`ModeRangeBarView`、`Bg*` drawable 及 FC 模式行等原有硬编码颜色全部改为 `@color` 资源，因此布局、对话框与自绘控件都会随主题切换；状态栏/导航栏图标亮暗由 `AppTheme.applySystemBarInsets` 按当前主题设置。返回主界面 `onResume` 检测到主题变化时 `recreate()` 立即切换。`ThemeEditorActivity` 固定用 `AppTheme.wrapDark` 保持黑色编辑器外观。
   - **语音音量**：0–100% 滑块实时显示百分比并持久化，返回主界面 `onResume` 应用到 `VoicePlayer.setVolume`；`VoicePlayer` 以该音量调用 `SoundPool.play`，并即时更新当前正在播放的流音量；与静音开关独立（音量为 0 等同无声）。
   - **版本号**：APP 版本来自 `PackageManager`（`versionName`，当前 `1.0.0`）；模块固件版本来自连接后 `PONG` 的 `fwMajor.fwMinor.fwPatch`（当前固件 `1.0.0`）。未连接时设置页显示“模块版本：未连接”，已连接但尚未收到 PONG 显示“尚未读取”。
   - **更新清单**：`UpdateRepository` 通过 HTTPS 拉取 GitHub Pages 上的 `update.json`（`https://schrodil.github.io/ExpressLRS-Helper/update.json`，5 分钟内存缓存，6 s 连接/8 s 读取超时，最大 64 KB），`MiniJson` + `UpdateManifest` 严格校验 `schema=1`、APP/module 版本为点分数字、HTTP(S) 地址、SHA-256 为 64 位十六进制、size > 0；`UpdateVersions` 按补零后的数字段比较版本。手动检查失败时按原因显示：HTTP 404 提示“更新清单尚未发布（HTTP 404）”，其他 HTTP 错误显示状态码，连接超时/DNS 失败/无法连接分别给出对应中文提示（自动检查仍静默忽略失败）。
   - **检查与弹窗**：设置页“检查更新”强制刷新清单并同时检查 APP 与已连接模块；自动检查两个开关分别控制：APP 开启时每次启动（`savedInstanceState == null`）检查 APP 更新，模块开启时每次连接（`resetProtocolSession` 后首次 PONG）检查模块更新；自动检查失败静默忽略。发现有更新时弹出 `UpdateDialogs` 合并弹窗：仅 APP 更新为「更新 / 取消」，仅模块更新为「关闭 / 去更新」，两者都有时合并为一个弹窗，按钮为「更新」（打开 APP 更新地址）、「去更新」（进入 OTA 页）、「关闭」。主界面用 `pendingAppUpdate`/`pendingModuleUpdate` 暂存待显示更新，在 `onResume` 且权限弹窗、配对/连接管理弹窗均未显示时弹出；若弹窗已显示期间另一类更新到达，会用合并后的新弹窗替换原弹窗。APP 更新地址当前指向项目 GitHub 页面。
   - **更新清单元数据**：`tools/flasher/write-update-manifest.mjs` 从 `android/app/build.gradle.kts` 读取 `versionName`/`versionCode`、从 `main/ble_app.c` 读取 `BLE_HELPER_FW_MAJOR/MINOR/PATCH`、从 `pack-firmware.mjs` 生成的 `tools/simulator/firmware/manifest.json` 读取 `elrshelper.bin` 的 `size`/`sha256`，写出 `tools/simulator/update.json`；`.github/workflows/pages.yml` 在打包固件后、部署 Pages 前执行该脚本，因此 APP 版本/固件变化时发布清单会自动更新；仓库中保留一份同格式的 `tools/simulator/update.json` 作为本地预览（`sw.js` 已加入预缓存并升级缓存名为 `elrs-theme-v8`）。
   - **内置 WiFi OTA**（`OtaUpdateActivity`）：点击模块更新弹窗的「去更新」进入。流程：
     1. 后台下载清单中的 `elrshelper.bin` 到 `cacheDir/ota/`，显示进度；校验下载大小、`sha256`（清单提供时）与 ESP 镜像魔数 `0xE9`，校验失败删除临时文件并显示「重新下载」。**下载进行中（及下载失败时）不显示/禁用「打开 WiFi 设置」按钮**，`openWifiSettings()` 在 `DOWNLOADING`/`UPLOADING` 阶段也有状态保护直接忽略，页面明确提示保持当前网络、下载完成前不要连接模块热点 `ELRS-HELPER`，避免切换 WiFi 导致下载中断。
     2. 仅在下载并校验完成后才显示步骤提示和「打开 WiFi 设置」按钮：模块监视首页长按 DOWN 5 秒并确认进入 OTA（开启热点 `ELRS-HELPER`），手机连接该 WiFi（密码 `elrshelper`），若提示无互联网选择保持连接。
     3. 点击「上传更新」后以固定 `Content-Length` 流式 `POST http://10.0.0.1/update`（`application/octet-stream`，原始 `.bin`），显示上传百分比；通过 `ConnectivityManager.allNetworks` 找到 WiFi `Network` 并用 `Network.openConnection` 绑定，避免手机有蜂窝数据时把请求路由到移动网络；仅当模块返回 HTTP 200 且响应体（去除首尾空白后）为 `OK` 判定成功，随后删除缓存文件并提示模块重启；上传中禁用返回按钮/返回键。上传失败时保留已下载文件：若为手机未检测到 WiFi，则提示先连接 `ELRS-HELPER` 热点；其余上传失败（连接超时、模块返回非 200/非 OK、写入错误等）状态显示「上传失败，请重启模块后重试」，并给出断电重启模块、重新进入 OTA 页面并重新连接热点后点击「重新上传」的步骤，同时保留「打开 WiFi 设置」入口。
     4. 明文 HTTP 由 `res/xml/network_security_config.xml` 仅对 `10.0.0.1` 放开，其余域名要求 HTTPS；Manifest 新增 `INTERNET` 与 `ACCESS_NETWORK_STATE` 权限。

### 告警规则（纯 Kotlin `AlertEngine`，`app/src/main/java/com/elrshelper/remote/alert/AlertEngine.kt`）

调用约定：BLE READY 时 `setBleConnected(t, true)`，断开时 `setBleConnected(t, false)`；每个遥测通知调用 `feed(nowMs, telemetry)`；每个 STATUS 响应调用 `feedStatus(nowMs, moduleConnected)`；UI 每 250 ms 调用 `tick(nowMs)`。`feed` / `feedStatus` / `tick` 返回本次应播报的告警 ID 列表（按优先级排序）。

| 优先级(引擎) | 告警 ID | 触发条件（均为最近一次遥测） | 默认重复策略 |
|---|---|---|---|
| 1 | `module_lost` | 模块曾经连接过（遥测 flags bit7 或 STATUS flags bit0 为真），之后最新报告为未连接 | 单次，1 次（可改为持续，默认间隔 10 s） |
| 2 | `telemetry_lost` | BLE 已连接且：从未收到遥测时距连接 ≥ 3 s；或距最近遥测通知 > 2 s（严格大于） | 单次，1 次（可改为持续，默认间隔 10 s） |
| 3 | `critical_battery` | `batteryValid` 且电芯数 > 0 且单芯电压 ≤ 3.5 V | 单次，1 次（可改为持续，默认间隔 10 s） |
| 4 | `link_lost` | `linkValid` 且（`uplink_lq == 0` 或（`elrsValid` 且 ELRS connected 位为假）） | 单次，1 次（可改为持续，默认间隔 10 s） |
| 5 | `gps_lost` | GPS 曾经有效，之后 `gpsValid` 为假且距最后一次有效 > 2 s（遥测超时期间不单独触发） | 单次，1 次（可改为持续，默认间隔 10 s） |
| 6 | `low_battery` | `batteryValid` 且电芯数 > 0 且单芯电压 ≤ 3.7 V，且未触发 `critical_battery` | 单次，1 次（可改为持续，默认间隔 10 s） |
| 7 | `low_rssi` | `linkValid` 且未判定 `link_lost` 且当前有源天线 RSSI 幅值 `> 90`（越大越弱，即弱于 -90 dBm） | 单次，1 次（可改为持续，默认间隔 10 s） |
| 8 | `low_lq` | `linkValid` 且未判定 `link_lost` 且 `0 < uplink_lq < 70` | 单次，1 次（可改为持续，默认间隔 10 s） |

- 电池告警只使用单芯电压阈值，不再使用 `remaining_pct` 百分比；单芯电压用整数精确计算：`voltage_dv * 100 <= 阈值mV * cell_count`（`voltage_dv` 单位 0.1 V = 100 mV），避免浮点误差；`cell_count == 0` 时忽略电压条件。
- 有源天线：`active_antenna == 0 → uplink_rssi1`，否则 `uplink_rssi2`（字段为 dBm 幅值）。
- 去抖/迟滞与重复方式：`持续` 模式下条件成立且距上次实际播报 ≥ 播报间隔时产生告警，间隔内不重复，条件持续存在时每个周期最多再次播报一次；`单次` 模式下每次条件激活只触发一次（应用按配置次数连续播放该告警音频 1–10 次），条件恢复后重新允许下一次触发；同一次判定内 `critical_battery` 压制 `low_battery`，`link_lost` 压制 `low_rssi` / `low_lq`。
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
    ├── build.gradle.kts                           (AGP 8.7.3, Kotlin 2.0.21, no AndroidX; syncThemeEditorAssets 同步 tools/simulator)
    ├── proguard-rules.pro
    └── src/
        ├── main/
        │   ├── AndroidManifest.xml
        │   ├── java/com/elrshelper/remote/
        │   │   ├── MainActivity.kt                (UI + BLE/协议/参数/告警编排 + 自动更新检查)
        │   │   ├── AppSettingsActivity.kt         (软件设置：主题/音量/更新检查/关于)
        │   │   ├── OtaUpdateActivity.kt           (内置 WiFi OTA：下载→连接热点→上传)
        │   │   ├── ThemeEditorActivity.kt         (离线主题编辑器 WebView 宿主 + 文件选择/导出桥)
        │   │   ├── protocol/                      (纯 Kotlin，可 JVM 测试)
        │   │   │   ├── ProtocolConstants.kt       (UUID/opcode/能力位/常量)
        │   │   │   ├── Bytes.kt                   (LE 读写、十六进制)
        │   │   │   ├── Crc16.kt                   (CRC-16/CCITT-FALSE)
        │   │   │   ├── FrameCodec.kt              (帧 7+N 编解码与校验)
        │   │   │   ├── ChunkCodec.kt              (0xA5 分片/重组)
        │   │   │   ├── Telemetry.kt               (遥测解析 + 单位换算)
        │   │   │   ├── ParamDescriptor.kt         (描述符解析、ParamCodec 写值编码)
        │   │   │   ├── Messages.kt                (PONG/STATUS/状态枚举/请求负载)
        │   │   │   └── ProtocolController.kt      (请求队列/最多 4 个在途/seq·msg_id 匹配/每请求 3s 超时/大分片)
        │   │   ├── alert/AlertEngine.kt           (纯 Kotlin 告警规则引擎 + AlertThresholds)
        │   │   ├── alert/FcModeRule.kt            (FC 模式规则/播报样式/快捷预设/范围恢复)
        │   │   ├── ble/BleClient.kt               (扫描/连接/GATT 串行队列/分片写/通知重组/重连)
        │   │   ├── protocol/Pairing.kt            (配对/连接管理/主题载荷编解码)
        │   │   ├── ui/RippleChoiceDialog.kt       (主题化静态配对/确认弹窗)
        │   │   ├── ui/ConnectionManageDialog.kt   (连接管理弹窗：模块改名/已配对设备列表)
        │   │   ├── ui/AppTheme.kt                 (深浅主题配置覆盖/系统栏图标与 inset)
        │   │   ├── ui/UpdateDialogs.kt            (APP/模块合并更新弹窗)
        │   │   ├── update/                        (MiniJson/UpdateManifest/UpdateRepository/版本比较)
        │   │   ├── voice/VoiceClip.kt             (10 个固定音频及优先级)
        │   │   ├── voice/VoicePlayer.kt           (SoundPool 预加载/优先级打断/音频焦点)
        │   │   ├── voice/ModeVoiceCatalog.kt      (FC 模式音频目录/中英片段/PREARM/别名)
        │   │   ├── settings/AlertPrefs.kt         (阈值/静音 SharedPreferences)
        │   │   ├── settings/AppPrefs.kt           (主题/音量/自动更新开关 SharedPreferences)
        │   │   ├── settings/FcModePrefs.kt        (FC 规则/朗读语言/FC 原始范围持久化 v3)
        │   │   └── ui/                            (ChannelBarsView, FullWidthTitleView, SettingsDialog, Ui 工具)
        │   └── res/
        │       ├── layout/                        (activity_main + activity_theme_editor + activity_app_settings + activity_ota_update + 4 个 section + spinner item)
        │       ├── drawable/ color/ mipmap-anydpi-v26/ values/ values-notnight/ xml/
        │       └── raw/*.wav                      (10 个固定语音 + 298 个 FC 模式语音，共 308 个)
        └── test/java/com/elrshelper/remote/
            ├── protocol/ProtocolGoldenTest.kt     (CRC/帧/分片黄金向量与重组规则)
            ├── protocol/TelemetryTest.kt          (遥测黄金向量/RSSI 归一化/RX Model ID)
            ├── protocol/RfModeTest.kt             (ELRS 3.x/4.x RF 模式编号解析与回退)
            ├── protocol/PairingTest.kt            (配对/连接管理/主题载荷编解码与能力位)
            ├── protocol/ParamTest.kt              (描述符黄金向量/写值编码/范围/字符串/错误码)
            ├── protocol/MessagesTest.kt           (PONG/STATUS 黄金向量/状态码/能力位/BindingCodec)
            ├── protocol/ProtocolControllerTest.kt (队列/流水线/乱序匹配/超时/断连/序号回绕/大分片)
            ├── protocol/FcModesTest.kt            (FC 模式响应解码)
            ├── alert/AlertEngineTest.kt           (规则/持续与单次重复/优先级/重连/配置模式静默测试)
            ├── alert/FcModeRulePresetTest.kt      (快捷预设/逐项样式/FC 范围恢复)
            ├── alert/FcModeRangeTest.kt           (区间换算/匹配/拖动范围)
            ├── alert/FcModeAlertEngineTest.kt     (模式播报触发/静默基线)
            ├── alert/FcModeAlertTimingTest.kt     (次数/时长窗口)
            ├── settings/FcRuleCodecTest.kt        (规则 v1/v2/v3 编解码与迁移)
            ├── update/UpdateTest.kt               (更新清单解析/版本比较/主题名归一化)
            ├── voice/VoiceClipTest.kt             (10 个 ID 映射与优先级一致性)
            └── voice/ModeVoiceCatalogTest.kt      (150 个模式音频选项/中英映射/PREARM)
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

- `assembleDebug` 自动先运行 `:app:syncThemeEditorAssets`，把 `../tools/simulator` 的运行时文件同步到 `app/build/generated/themeEditorAssets/theme_editor` 并打包到 APK `assets/theme_editor/`；修改网页编辑器后重新构建即可，无需手动复制。
- Debug APK：`android/app/build/outputs/apk/debug/app-debug.apk`
- 单元测试报告：`android/app/build/reports/tests/testDebugUnitTest/index.html`
- Lint 报告：`android/app/build/reports/lint-results-debug.html`

本次在临时目录安装的便携工具链（`%TEMP%\opencode\android-tools`、`%TEMP%\opencode\android-sdk`、`%TEMP%\opencode\gradle-home`）仅用于构建，没有进入仓库；项目本身不需要代理配置。

### 最近一次验证结果（2026-12-28 更新）

| 检查 | 结果 |
|---|---|
| `gradlew.bat testDebugUnitTest` | **BUILD SUCCESSFUL** — 177 个 JVM 测试全部通过（含新增 `UpdateTest` 8 个：MiniJson / update.json 校验 / 版本比较 / 主题名归一化） |
| `gradlew.bat assembleDebug` | **BUILD SUCCESSFUL** — `app-debug.apk` **16,572,537 字节（15.80 MiB）**（debug 签名；含新增设置/OTA 页面、浅色资源 `values-notnight` 与网络配置） |
| `gradlew.bat lintDebug` | **0 errors**，188 warnings（全部为非阻断文案/Overdraw 等既有类型；无 Error 级告警） |
| 更新清单脚本/前端检查 | `node --test test/*.test.mjs` 109/109 通过（含新增 `update-manifest.test.mjs` 4 个）；`check-shell` PASS（42 个预缓存条目 / 40 个随包资源）；`check-shell.mutations` 42/42 被捕获 |
| 主题编辑器检查 | Node 单测 86 个通过、`check-shell` PASS（30 个预缓存条目 / 28 个随包资源）、浏览器 smoke/持久化通过、PWA 离线/更新/Worker/poison/隔离测试通过（cache `elrs-theme-v5`）；RV32 固件测试通过（`test.mjs` 9/9、`test-interactive.mjs` 6/6）；`ui-live.mjs` PASS：左侧 7 张缩略图由真实固件抓取且与主预览一致（设备页像素匹配 92%，预设切换后重新抓取）、五个 64×44 圆角矩形按钮（10 px）及中/英标签、“上”按钮无顶部渐变/无预览框投影、Right/Left/Up/Down 点击驱动固件、Select 点击与指针点击后 Enter 行为正确、拖动空白区域无动作、焦点框与实时动画正常；headless Chrome 注入 `AndroidThemeEditor` 桥在 360×800 与 412×915 移动视口下验证：Flash 隐藏、导出按钮为 primary 并调用桥、▲/▼ 重排生效、无横向溢出；APK `assets/theme_editor/` 含 28 个文件（626,923 字节），不含 `sw.js` / esptool-js / `ui.wasm` / test / joystick |
| 运行时依赖 | `:app:dependencies --configuration debugRuntimeClasspath` 仅 `org.jetbrains.kotlin:kotlin-stdlib:2.0.21`；测试仅 `junit:junit:4.13.2` |
| 权限检查（`aapt2 dump badging`） | `BLUETOOTH_SCAN`（`neverForLocation`）、`BLUETOOTH_CONNECT`、`BLUETOOTH`/`BLUETOOTH_ADMIN`（maxSdk 30）、`ACCESS_FINE_LOCATION`/`ACCESS_COARSE_LOCATION`（maxSdk 30）、`VIBRATE`、`INTERNET`、`ACCESS_NETWORK_STATE`；`networkSecurityConfig` 已写入 Manifest，APK 同时包含 `values`（深色）与 `values-notnight`（浅色）资源 |
| APK 内容 | `classes*.dex` 共 8 个（主 dex 为 Kotlin stdlib，其余为应用类；debug 原生 multidex）；10 个固定告警 WAV + 298 个 FC 模式 WAV 全部 `method=0`（未压缩存储）并随包携带；`assets/theme_editor/` 为构建时从 `tools/simulator` 同步；无 AndroidX/Material 资源 |
| DEX 兼容性检查 | 未引用 `BluetoothStatusCodes` 类（`SUCCESS` 常量已内联），API 26..30 设备不会因该类（API 31 引入）出现验证问题 |

**黄金向量**：`ProtocolGoldenTest` / `TelemetryTest` / `ParamTest` / `MessagesTest` 中的十六进制向量由一份独立于 Kotlin 实现的参考脚本（按 `docs/ble-protocol.md` 的字段表编写，放在 `%TEMP%\opencode\golden\`，未提交）生成后硬编码到测试中，覆盖 CRC 检查值 `0x29B1`、PING/GET_STATUS/ENTER_CONFIG/EXIT_CONFIG/GET_PARAM/WRITE_PARAM/RELOAD_PARAMS 各类帧、50 字节帧拆分为 4 个分片、502 字节最大负载帧（**7 + 502 = 509 字节**，默认 16 字节分片下 32 个分片）、大分片（128 字节数据 / 132 字节分片，最多 4 个分片）拆分与乱序重组、128 字节遥测、9 种参数描述符、PONG（含能力位 bit6）与 STATUS。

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
| `INTERNET` | 全部 | 拉取 `update.json` 检查更新（HTTPS）；内置 WiFi OTA 下载固件并上传到模块 `10.0.0.1` |
| `ACCESS_NETWORK_STATE` | 全部 | 查找当前 WiFi 网络并把 OTA 上传绑定到该网络 |

- 网络权限均为普通权限，无需运行时授权；`network_security_config.xml` 默认禁止明文流量、仅对 `10.0.0.1` 允许 HTTP，其余请求必须 HTTPS。
- APP 每次启动都会检查所需权限：API 31+ 为 `BLUETOOTH_SCAN` + `BLUETOOTH_CONNECT`，API 26..30 为精确+粗略位置权限（Android 10/11 需选择“精确位置”才能获得扫描结果）。未授权时弹出主题化静态「需要权限」弹窗（「授权」/「退出」），点击「授权」后发起系统权限请求；授权成功后自动进入首次扫描。若被拒绝则弹窗改为「授权」/「去系统设置」，从系统设置开启权限并返回后自动继续。
- 授权后若蓝牙关闭，连接信息区会提示“蓝牙未开启”；点击“扫描”时通过 `ACTION_REQUEST_ENABLE` 请求开启，开启成功后继续原操作。运行中再次需要权限时仍会触发系统权限请求。
- 无 `POST_NOTIFICATIONS`、无后台定位。

---

## 5. 已知限制与未验证项

- **仅前台运行（MVP 范围）**：不包含前台 Service。Activity 处于后台/锁屏时 Android 可能挂起或回收进程，BLE 连接与语音告警不保证继续工作；`onDestroy` 会停止扫描、关闭 GATT、取消全部回调并释放 SoundPool/AudioFocus。
- **未做真机/模拟器 UI 与 BLE 联调**：当前构建环境没有 Android 设备或模拟器（`adb devices` 为空）。已验证编译、Lint、JVM 单元测试（含协议与告警黄金向量）、固件 ESP-IDF 构建与主机协议测试；真实 ELRS-Helper 固件上的端到端连接、通知、大分片协商与参数加载时序仍需在真机上确认。
- 大分片需要手机与固件同时支持（PONG 能力位 bit6）且协商后的 ATT MTU 大于 23（分片数据长度取 `min(128, MTU-7)`）；MTU 为默认 23 或更小时自动回退 16 字节分片，参数读取仍可用但速度较慢。
- 新增 22 个模式的中文音频在 EdgeTX 中文语音包缺少对应短语时复用英文整段音频；CAMSTAB、GCS NAV、USER1..4、相机/云台控制等未收录模式仍播报通用开/关音频，可手动改选或关闭。
- 锁定竖屏（manifest `screenOrientation="portrait"` + `configChanges`）；不支持横屏布局。
- 单设备单连接；连接/遥测/配置状态仅内存保存，进程被杀后需重新连接；配对 token 与设备标签例外：APP 按模块 BLE 地址把 token 保存在 SharedPreferences，模块端保存在 NVS `ble_auth/peers`（共 328 字节，最多 8 台 token + 各 24 字节名称），模块默认蓝牙名称保存在 NVS `ble_cfg/name`；重连自动 token 认证；模块清除授权/删除本机、重刷固件或 APP 清除数据后需重新配对。
- 自动重连最多 3 次（1.5 秒间隔），失败后需手动“扫描”或“连接”。配对只需在模块屏幕确认（APP 显示配对码并等待，手机端无需确认点击）；全部删除（清除模块配对）需先在 APP 二次确认，再到模块屏幕物理确认；单独删除仅已配对连接可用且无需模块物理确认；设备断开、取消或 30 秒超时会终止当前配对会话。模块改名在连接断开、重新广播后才会对其他扫描设备可见。
- 配对与授权是应用层随机配对码 + 128-bit token 机制，不是 NimBLE SMP 绑定，BLE 链路本身未加密；配对码/清除授权弹窗需要模块物理按键确认。
- 参数类型 `UINT64` / `INT64` 与未知类型仅只读展示；`hidden` 字段及其子树隐藏不显示（模块刷新后可见时再出现）；`BACK` 仅作为只读标签显示；`SELECT` 无选项时显示占位项且不会写入。
- Binding Phrase 设置需要 ELRS 4.1+ 模块固件；短语保存在本机上次输入值，模块无法回读短语；写入后模块重启约 200 ms，BLE/CRSF 会短暂断开并需重新进入配置模式。
- RX Model ID 只有固件处于配置/设置模式时才会通过 CRSF 从接收机参数读取；从未进入配置模式的全新连接在型号不匹配时显示 `RX Model ID: 未知`，进入过一次配置模式后保留最近一次读取值并持续用于监视模式遥测。
- 参数范围依赖固件下发的 `min`/`max`/`float_min`/`float_max`：`min == max == 0` 的整数描述符或 `float_min == float_max == 0` 的浮点描述符按“未提供范围”处理（仅按 CRSF 类型范围校验/不限制浮点范围）；`string_max_len == 0` 时回退到 57 字节上限。
- `RF 模式` 已由 `RfModeCodec` 按 ELRS 3.x / 4.x 编号表解析为速率文本（见“实时遥测”）；`TX 功率` 仍直接显示协议原始索引值（未内置 CRSF 功率表映射）；高度、速度、航向、姿态仅做规范规定的单位换算。
- FC 功能读取依赖：FC 固件启用 `USE_MSP_OVER_TELEMETRY`（BF/INAV 常见目标默认启用）、接收机以 CRSF 协议输出到 FC、ELRS 链路已连接且遥测比例非 Off。读取在低遥测比例下可能需要数秒到数十秒；固件会按请求重试与超时。INAV 使用内置永久 ID 名称表（INAV 8/9 的稳定映射），未收录的新 ID 回退为 `MODE <id>`。`MSP_MODE_RANGES_EXTRA`（AND/联动模式逻辑）未读取，每个已分配区间独立作为一条规则；多区间同一模式会显示为多条规则（INAV 的 AND 逻辑多条件模式下需注意）。
- `low_rssi` 以有源天线 RSSI 幅值判定：设置界面输入带负号的 dBm（默认 -90 dBm），保存后转为幅值 90；幅值 `> 阈值` 时告警，即信号弱于设定值时触发（-90 表示弱于 -90 dBm；-80 会更早告警，-100 更晚）。旧版本保存的 `threshold_low_rssi` 使用相反语义，升级后不再读取，首次启动使用新默认值 90。
- 界面文案全部为中文并直接写在布局/Kotlin 中（单语言应用，Lint 有对应 HardcodedText/SetTextI18n 警告）。
- 主题编辑器在 App 内仅支持编辑和导出 `assets.bin`，不包含 USB / BLE 烧写；写入设备仍需使用网页/PWA 版 WebSerial 烧写或其他 ESP32 烧写工具。WebView 宿主已通过编译、Lint 与 headless Chrome 注入桥接/360–412 px 视口检查，但尚未在真机系统 WebView 上验证；需要系统 WebView 支持 ES 模块、`fetch` 与（GIF 导入所需）`ImageDecoder`，过旧 WebView 请先更新。GIF 导入依赖 `ImageDecoder`，不支持时界面会提示改用新版 WebView/Chrome/Edge，PNG/JPEG/字体仍可正常编辑。
- 切换深/浅主题通过重建 Activity 立即生效：设置页会重建自身，返回主界面时主界面重建会重新扫描并自动重连模块（当前连接/配置会话状态不跨重建保留）；配对 token 持久化，自动重连后通常可恢复授权。
- 更新检查依赖 GitHub Pages 上发布的 `update.json`（由 CI 根据 `build.gradle.kts` 与固件宏生成）；APP 更新弹窗的「更新」目前打开项目 GitHub 页面，项目尚未配置 APK 发布/下载流水线。自动检查失败静默忽略；版本比较仅支持最多 4 段点分数字，不支持 `-rc` 等预发布后缀。
- 内置 WiFi OTA 需要用户手动让模块进入 OTA 热点并连接 `ELRS-HELPER`；上传绑定当前 WiFi 网络，如果手机同时连接了其他 WiFi 可能选错网络而失败（页面会提示重启模块并检查连接后重试）。OTA 下载/校验/上传流程已通过编译与 JVM 逻辑测试，但与本项目 BLE/UI 一样尚未在真机或模拟器上端到端验证；模块 OTA 端点 `POST /update` 的原始二进制上传协议按 `main/ota_wifi.c` 实现对齐。
- 浅色主题通过资源限定符覆盖所有 `@color`/drawable/Kotlin 取色；`RippleChoiceDialog` 配对/确认弹窗按模块当前主题颜色绘制，不随 APP 深/浅色变化。
- 仅构建 debug APK（使用 Android 默认 debug 签名）；release 未配置签名。
