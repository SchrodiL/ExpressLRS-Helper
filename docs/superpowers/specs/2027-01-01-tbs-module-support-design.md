# TBS Crossfire 高频头调参支持 — 设计文档

日期：2027-01-01
状态：待审批

## 1. 意图与原因

现在这块转发板只按 ExpressLRS 的模块侧参数工作：`main/user_config.h` 写死 3.75 Mbaud、反相、8N1 单线半双工，`main/halfduplex_uart.c` 没有运行时改波特率/极性的接口。插上黑羊（TBS Crossfire / Tracer）高频头时，物理层就对不上，后续的参数读取自然无法开始。

用户要求：

- 让转发板支持黑羊高频头调参，和 ELRS 一样在板子屏幕与 Android App 里读写参数。
- 运行时自动识别模块类型，不要求用户手动选。
- 编译固件时提供开关：只适配 ELRS、只适配 TBS、或两者都适配。

黑羊固件闭源，但 TBS Agent Lite 1.02 的 EdgeTX Lua 包（`tbs-agent-102-etx/`）可以作为协议参考。

## 2. 目标 / 非目标 / 反目标

### 目标

1. 保持 ELRS 现有行为不变（默认构建两者都开，ELRS 仍走 3.75 Mbaud 反相）。
2. 插入 TBS 高频头后，自动识别并锁定模块侧链路，参数树可在板子 UI 和 BLE App 中读取、修改、执行命令。
3. 构建开关支持三种组合：ELRS only、TBS only、Both；默认 Both。
4. RC 转发不因识别/调参中断；模块遥测继续回传给 PL18。
5. 识别失败或模块拔掉后能重新探测，不把错误配置永久锁死。

### 非目标

- 不在本次改动里枚举 TBS 总线上的 RX / FC / VTX 等多个设备；只处理高频头（0xEE）。
- 不实现 TBS Agent 的固件升级、设备图标、TBS 私有 MSP 功能。
- 不修改 BLE 协议格式；Android App 继续用现有的参数树/读写接口。
- 不支持 CRSF 波特率协商（0x32/0x10/0x70）；只探测固定候选。
- 不把 TBS 的“设备类型”字段用于 UI 图标。

### 反目标

- 为了支持 TBS 把 ELRS 的 3.75 Mbaud 行为改坏。
- 识别过程让 RC 转发出现明显停顿或丢帧。
- 把 ELRS 专属帧（状态请求、绑定短语、Model ID）发给 TBS 导致模块状态被改。
- 构建开关只是摆设，TBS-only 固件仍然去探测 ELRS。

## 3. 证据：TBS Agent 用的就是标准 CRSF 参数协议

反汇编 `tbs-agent-102-etx/SCRIPTS/TOOLS/TBSAGENT/52/APP/P/*.luac` 与 `52/LIB/CRSFSIM.luac` 后确认：

| 帧 | TBS Agent 用途 |
|---|---|
| `0x28` | ping 设备（dest 0x00 广播，origin 0xEA） |
| `0x29` | 设备信息（名字、固件、参数总数） |
| `0x2B` | 参数条目（支持分块） |
| `0x2C` | 读参数 |
| `0x2D` | 写参数 / 执行命令 |

参数条目布局与仓库里的 [crsf.md](../../../crsf.md#L686-L798) 一致：

```
[dest][origin][field_id][chunks_remaining][parent][type][name...][tail...]
```

与 ELRS 的差异只有：

- TBS 把 `0x29` 的硬件版本字段（名字后 +5/+6 字节）当作 16 位“设备类型”，只用于 TBS Agent 的图标选择；参数总数仍在名字后 +12 字节，和 [crsf_params.c](../../../main/crsf_params.c#L320-L355) 现在读的位置一致。
- TBS 有 “legacy” 设备：文件夹不提供子项列表。参数本身仍带 parent 字节，当前 UI 按 parent 建树（[v2_ui.c](../../../main/v2/v2_ui.c#L931-L974)），不受影响。
- TBS Agent 的字段超时约 200 ms（`fldDelay`），设备超时 750 ms。当前固件字段超时 150 ms（[user_config.h](../../../main/user_config.h#L20-L25)），对 TBS 偏紧。

结论：参数解析/写入/分块/类型处理可以复用，不需要另写一套 TBS 参数协议。

## 4. 真正的缺口：模块侧物理层

TBS 规范（[crsf.md](../../../crsf.md#L128-L134)）规定遥控器 ↔ 高频头的单线半双工默认为 **400 kbaud 8N1**，极性“反相或不反相都可能”，也支持 115.2 kbaud。现在固件模块侧是：

- [user_config.h](../../../main/user_config.h#L6-L15)：`CRSF_BAUDRATE 3750000`、`CRSF_TXRX_INVERTED 1`。
- [halfduplex_uart.c](../../../main/halfduplex_uart.c#L69-L118)：初始化时只读一次宏，没有 `set_line()`。

因此需要在模块侧增加运行时 `(baud, inverted)` 切换，并让桥接任务在启动/掉线时按候选表探测。

## 5. 方案

### A. 自动识别 + 构建开关（采用）

启动或掉线时按候选表轮流探测，收到合法模块帧就锁定；用 `0x29` 名字判断 ELRS/TBS。TBS 时关掉 ELRS 专属帧、放宽参数超时。构建时用 Kconfig 选择只编入 ELRS / 只编入 TBS / 两者。

优点：一个固件即插即用；ELRS 行为不变；板子 UI 与 BLE 参数树自动复用。
缺点：要改桥接调度与 UART 运行时配置，探测窗口需要拿捏；无硬件时物理层只能靠主机测试。

### B. 手动选择模块类型

设置页或编译开关选 ELRS/TBS，TBS 固定 400k（极性可选）。
优点：改动小。缺点：选错就完全没链路，不符合“自动识别”的要求。

### C. 单独 TBS 固件

不推荐：两份维护，ELRS/TBS 共用代码会漂移。

用户已选择 **A**，并要求编译期可二选一或全选。

## 6. 详细设计

### 6.1 构建开关

新增 `main/Kconfig.projbuild`：

```kconfig
menu "ELRS Helper"
    choice ELRS_HELPER_MODULE_SUPPORT
        prompt "Supported TX module families"
        default ELRS_HELPER_MODULE_SUPPORT_BOTH
        config ELRS_HELPER_MODULE_SUPPORT_ELRS
            bool "ExpressLRS only"
        config ELRS_HELPER_MODULE_SUPPORT_TBS
            bool "TBS Crossfire only"
        config ELRS_HELPER_MODULE_SUPPORT_BOTH
            bool "ExpressLRS + TBS Crossfire"
    endchoice
endmenu
```

`sdkconfig.defaults` 增加：

```
CONFIG_ELRS_HELPER_MODULE_SUPPORT_BOTH=y
```

新增 `main/module_config.h`，把 Kconfig 选择归一成两个宏，并给主机/模拟器构建提供默认值：

```c
#pragma once
#if defined(__has_include)
#  if __has_include("sdkconfig.h")
#    include "sdkconfig.h"
#  endif
#endif

#if defined(CONFIG_ELRS_HELPER_MODULE_SUPPORT_TBS)
#  define ELRS_HELPER_ENABLE_ELRS 0
#  define ELRS_HELPER_ENABLE_TBS 1
#elif defined(CONFIG_ELRS_HELPER_MODULE_SUPPORT_ELRS)
#  define ELRS_HELPER_ENABLE_ELRS 1
#  define ELRS_HELPER_ENABLE_TBS 0
#else
#  define ELRS_HELPER_ENABLE_ELRS 1
#  define ELRS_HELPER_ENABLE_TBS 1
#endif

#if !ELRS_HELPER_ENABLE_ELRS && !ELRS_HELPER_ENABLE_TBS
#  error "at least one TX module family must be enabled"
#endif
```

行为：

- 候选表按宏裁剪：ELRS-only 不探测 400k/115200；TBS-only 不探测 3.75M。
- ELRS 专属请求函数在 TBS-only 构建中直接返回 `false`（编译期 `#if`），避免误发。
- 参数栈、0x29 解析、0x2B/0x2C/0x2D 代码是共享的，不按 family 裁剪。
- 默认 Both；现有 `sdkconfig` 没有这个 choice 时，`module_config.h` 的 `#else` 回退也是 Both，不会因旧配置编译失败。

### 6.2 模块侧 UART 运行时切换

在 `main/halfduplex_uart.h/.c` 增加：

```c
esp_err_t halfduplex_uart_set_line_config(uint32_t baud, bool inverted);
```

实现要点：

1. 与当前值相同则直接返回。
2. `uart_wait_tx_done(CRSF_UART_NUM, 20 ms)`，确保没有半帧正在发送。
3. `uart_flush_input()`，丢弃旧波特率下的残字节。
4. 更新 `g_current_baudrate` / `g_inverted`，用 `uart_param_config()` 重配 `baud_rate`（其余 8N1 不变）。
5. 调用 `halfduplex_bus_set_rx()`，让 GPIO 矩阵按新极性重新接 RX。
6. `halfduplex_uart_get_baudrate()` 继续供 UI 显示。

注意：`halfduplex_bus_set_tx()` / `set_rx()` 已经使用 `g_inverted`，只要在 `set_rx()` 前更新它即可；不需要改 GPIO 电平逻辑。

### 6.3 模块链路探测状态机

把**纯逻辑**抽到新文件 `main/module_link.h/.c`（不依赖 ESP-IDF，可在主机测试里编译），`v2_bridge.c` 只负责调用 `halfduplex_uart_set_line_config()` 和发 ping。

`module_link.h` 的状态与接口：

```c
typedef struct {
    uint32_t baud;
    bool inverted;
    crsf_module_family_t family;
} module_link_candidate_t;

typedef struct {
    uint8_t candidate_index;
    uint8_t valid_frames;
    bool locked;
    uint64_t deadline_us;
    uint64_t last_valid_us;
    uint64_t next_ping_us;
} module_link_state_t;

typedef enum {
    MODULE_LINK_ACTION_NONE = 0,
    MODULE_LINK_ACTION_LOCK,    // 收到足够合法帧：锁定当前候选
    MODULE_LINK_ACTION_NEXT,    // 窗口到期：切到下一候选
    MODULE_LINK_ACTION_RELOCK,  // 锁定后长时间静默：重新探测
} module_link_action_t;

void module_link_init(module_link_state_t *st, uint64_t now_us);
void module_link_note_valid_frame(module_link_state_t *st, uint64_t now_us);
bool module_link_should_ping(const module_link_state_t *st, uint64_t now_us);
void module_link_note_ping(module_link_state_t *st, uint64_t now_us);
const module_link_candidate_t *module_link_current(const module_link_state_t *st);
module_link_action_t module_link_tick(module_link_state_t *st, uint64_t now_us);
```

（是否锁定 / 是否切下一个候选 / 是否掉线重探都由纯模块内的 `module_link_tick()` 判断，桥接任务只执行副作用；候选表的查询与编译期裁剪也在该模块内。）

候选表（`module_link.c`，编译期裁剪）：

```c
static const module_link_candidate_t s_candidates[] = {
#if ELRS_HELPER_ENABLE_ELRS
    {3750000, true,  CRSF_MODULE_FAMILY_ELRS},
#endif
#if ELRS_HELPER_ENABLE_TBS
    { 400000, false, CRSF_MODULE_FAMILY_TBS},
    { 400000, true,  CRSF_MODULE_FAMILY_TBS},
    { 115200, false, CRSF_MODULE_FAMILY_TBS},
    { 115200, true,  CRSF_MODULE_FAMILY_TBS},
#endif
};
```

常量：

| 常量 | 值 | 说明 |
|---|---|---|
| `MODULE_LINK_FIRST_WINDOW_MS` | 1200 | 第一个候选给模块启动/ELRS autobaud 的时间 |
| `MODULE_LINK_WINDOW_MS` | 600 | 其余候选每个窗口 |
| `MODULE_LINK_PROBE_PING_MS` | 25 | 探测期间 ping 间隔 |
| `MODULE_LINK_PROBE_PING_BURST` | 4 | ELRS 候选每槽连发 4 个 ping，给 autobaud 足够边沿；TBS 候选每槽 1 个（`module_link_probe_ping_burst()`），避免 400 kbaud 下 ~1 ms 的回复被后续 ping 撞掉 |
| `MODULE_LINK_LOCK_FRAMES` | 2 | 同一候选下收到 2 个 CRC 合法模块帧才锁定 |
| `MODULE_LINK_LOSS_MS` | 3000 | 锁定后 3 s 没有任何合法模块帧则重新探测 |

流程（判断在 `module_link.c`，桥接任务只执行副作用）：

1. 启动：`module_link_init()` 选中候选 0，`deadline = now + FIRST_WINDOW`；桥接任务调用 `halfduplex_uart_set_line_config()` 应用候选 0（3.75M 反相时与开机配置相同，是空操作）。
2. `module_handle_frame()` 每收到一个 CRC 合法模块帧（0x29、0x14、0x08、0x2B 都算）就调用 `module_link_note_valid_frame()`。
3. `bridge_link_tick()` 在主循环 `drain_uart()` 之后运行：
   - `module_link_should_ping()` 为真时在模块总线空隙发 `module_link_probe_ping_burst()` 个 ping（ELRS 候选 4 个、TBS 候选 1 个），然后 `module_link_note_ping()`。
   - `ACTION_LOCK`：`crsf_driver_set_transport_family(candidate.family)`，打印锁定的候选与 family。
   - `ACTION_NEXT`：清空 `s_acc_len`，`halfduplex_uart_set_line_config(next)`；到表尾回绕到候选 0。
   - `ACTION_RELOCK`：清空 `s_acc_len`，从当前候选重新开始（不重复设置线路）。
4. 探测期间 `bridge_try_module_queries()` 跳过常规 1 s ping / ELRS 状态请求，避免和探测 ping 叠加；锁定时恢复常规调度（ELRS 状态请求本身仍受 family 门控，TBS 下不发送）。
5. 锁定前驱动收不到合法模块帧，`status.connected` 为假，UI/BLE 的配置入口自然不可用。切换候选时如果参数加载正在进行，不强行终止：加载器会在新线路配置下超时重试，UI/BLE 显示正常的失败/重试状态。

探测不会暂停 RC 转发：`radio_handle_frame()` 继续把 0x16 帧按当前候选波特率发给模块。错误波特率下模块收到的是无意义字节，不会损坏模块；切到正确候选后下一帧就能同步。

### 6.4 模块家族识别与 ELRS 专属帧隔离

新增 `main/module_family.h/.c`（纯 C，无 ESP 依赖，便于主机测试）：

```c
typedef enum {
    CRSF_MODULE_FAMILY_UNKNOWN = 0,
    CRSF_MODULE_FAMILY_ELRS,
    CRSF_MODULE_FAMILY_TBS,
} crsf_module_family_t;

crsf_module_family_t crsf_module_family_from_name(const char *name);
```

匹配规则（ASCII 大小写不敏感）：

- 含 `ELRS` 或 `EXPRESSLRS` → ELRS；
- 含 `TBS`、`CROSSFIRE`、`TANGO`、`TRACER` → TBS；
- 否则返回 UNKNOWN。

`crsf_driver` 增加：

```c
void crsf_driver_set_transport_family(crsf_module_family_t family);
crsf_module_family_t crsf_driver_get_module_family(void);
```

- 锁定候选时，桥接任务先把 provisional family 设为候选表的 family。
- `crsf_parse_device_info_to_status()` 解析到 0x29 名字后，用 `crsf_module_family_from_name()` 覆盖 provisional；名字不认识就保留候选 family。
- 这样即使 ELRS 模块在 400k 下被 TBS 候选发现，名字仍会把它判回 ELRS；反过来 TBS 名字也优先于 3.75M 候选。

需要 gate 的 ELRS 专属行为：

| 行为 | 位置 | TBS 时 |
|---|---|---|
| 写参数 0 请求 0x2E 状态（设置模式 `crsf_driver_request_elrs_status()` 与监视模式 `crsf_driver_bridge_send_elrs_status_request()`） | [crsf_driver.c](../../../main/crsf_driver.c#L1360-L1365) | 不发送 |
| UID / 绑定短语 MSP | [crsf_driver.c](../../../main/crsf_driver.c#L1367-L1405) | 不发送 |
| RX Model ID 查询（0x2C 到 0xEC） | `crsf_rx_model_try_send()` | 不发送 |
| Model select 0x32/0x10/0x05 | [crsf_driver.c](../../../main/crsf_driver.c#L1341-L1358)、`crsf_driver_bridge_send_model_id()` | 不发送；TBS 的 model 由模块自身/遥控器决定 |
| 0x2E ELRS 状态解析 | `crsf_parse_elrs_status()` | 保留（TBS 不发，自然无数据） |

以上请求函数在 TBS-only 构建（`ELRS_HELPER_ENABLE_ELRS == 0`）中还会在入口用 `#if` 直接返回 `false`。

参数读写（0x2C/0x2D）、0x29 设备信息、0x2B 参数条目继续对 TBS 开放。

`0x29` 的名字长度由 `crsf_device_info_name_size()`（`main/crsf_device_info.h`，主机测试覆盖）按 NUL 终止符取出，只有在名字区找不到终止符时才回退到 `payload_len - 18`（ELRS 布局）。TBS 的尾部比 ELRS 长时，名字与名字后的 fw/fldcnt 偏移仍然正确。

### 6.5 参数读取超时

[user_config.h](../../../main/user_config.h#L20-L25) 的 `CRSF_PARAM_FIELD_TIMEOUT_MS` 是编译期常量；改为运行时函数：

```c
static uint32_t crsf_param_field_timeout_ms(void)
{
    switch (crsf_driver_get_module_family()) {
        case CRSF_MODULE_FAMILY_TBS:  return 300;
        case CRSF_MODULE_FAMILY_ELRS: return 150;
        default:                      return 250;
    }
}
```

- 150 ms 保持 ELRS 现状。
- 300 ms 覆盖 TBS Agent 的 200 ms 字段节奏。
- 自动重载延迟 `CRSF_PARAM_AUTO_RETRY_MS` 在 TBS 下也放宽到 300 ms；ELRS 保持 150 ms。
- 重试次数保持 3 次。
- 首版不在字段之间加额外延迟；如果真机出现连续读取丢帧，再加 20 ms 的 TBS 字段间隔（builder call）。

实现位置：字段超时与自动重载延迟都在 `crsf_driver.c` 内部（超时检查、`CRSF_PARAM_AUTO_RETRY_MS` 的使用本来就在那里），family 由驱动自己的状态提供；`crsf_params.c` 不引用驱动，主机/模拟器构建仍可单独编译它。

另外修一个 TBS 可见的小问题：`crsf_params_parse_field_payload()` 目前用 `0x3F` 掩码，`OUT_OF_RANGE (0x7F)` 会被掩成 63。改成先判断 `(raw & 0x7F) == 0x7F` → `PARAM_FIELD_OUT_OF_RANGE`，否则再用 `0x3F` 掩码；解析时把越界字段标成 `hidden`，`v2_ui.c` 的 `field_type()` 也不再掩掉 127，这样板子菜单与 BLE App 都会忽略越界字段，而不是显示未知类型。

### 6.6 板子 UI

当前设置首页的按键路径是：LEFT/RIGHT 快捷页、CENTER MODEL、DOWN BINDING、UP PROFILE（[v2_ui.c](../../../main/v2/v2_ui.c#L9707-L9740)）。通用参数树 `SC_MENU` 已经存在并有 `ALL PARAMS` 的逻辑，但没有直接的入口（UI.md 也记录了这一点）。TBS 的快捷页大多匹配不到 ELRS 参数名，所以必须给通用树一个入口。

改动：

1. **设置首页长按 UP → `SC_MENU` 根目录（ALL PARAMS）**。按键层对非 CENTER 键在按下时就发 PRESS（[v2_key.c](../../../main/v2/v2_key.c#L214-L247)），所以 UP 在设置首页改为“释放时打开 PROFILE、按住超过长按阈值时打开 ALL PARAMS”：PRESS 只记录待定，REPEAT 忽略，LONG 打开 ALL PARAMS，RELEASE 且未打开过则进入 PROFILE。监视模式的 UP（ABOUT）不变。文档与设备页提示同步更新。
2. **TBS 时隐藏 ELRS 专属页**：`crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS` 时，CENTER 改为打开参数树，DOWN 不动作，UP 释放不进入 PROFILE（只有长按进 ALL PARAMS）；快捷页仍按参数名匹配，匹配不到就跳过。参数树里执行 COMMAND 时也不再跳到 ELRS 的 `SC_BIND` / `SC_WIFI` 页，命令照常下发，留在菜单里。
3. **DEVICE 页**：右上角或状态行显示 `TBS` / `ELRS`（family），BAUD 继续显示当前模块侧波特率；TBS 不再显示 `UNCONNECTED` 的 ELRS 状态行（或显示 `TBS`）。
4. **命令**：ELRS 保持现在的单次写入 status 4。TBS family 下在 `crsf_driver_write_param()` 里拦截 COMMAND 类型（用参数缓存查类型），按 [crsf.md](../../../crsf.md#L814-L866) 的 START/POLL/CONFIRM 生命周期执行：
   - 缓存状态 `CONFIRMATION_NEEDED (3)` 且调用方请求执行（值 4）→ 下发 `CONFIRM (4)`；
   - 其他请求执行 → 下发 `START (1)`；
   - 调用方显式下发 `CANCEL (5)` → 原样透传；
   - START/CONFIRM 之后每 200 ms 下发一次 `POLL (6)`，直到缓存状态回到 `READY (0)` 或 10 s 超时；线路重探、family 变化或退出配置会话时停止轮询。
   0x2B 状态帧由现有的“非加载期更新”路径写回缓存（[crsf_driver.c](../../../main/crsf_driver.c#L1028-L1034)），`command_status`/`command_info` 直接可见；对 `CONFIRMATION_NEEDED` 再按一次同一命令即为确认。板子与 BLE 都经过这个拦截，不需要改 App。
   决策逻辑（缓存状态 + 请求值 → 实际下发值）放在纯函数 `main/module_command.h/.c`，主机可测；轮询节奏留在驱动内。

### 6.7 BLE / Android

- 不改 `main/ble_protocol.*`，不改 Android App 的参数描述符/读写格式。
- TBS 模块的 `0x29` 名字/固件进入现有 STATUS，App 会显示 `TBS CROSSFIRE TX` 之类的名字。
- App 的 `Model ID` 行依赖参数名含 `Model Match`；TBS 没有这个参数，行自然不出现。
- App 的 ELRS 状态/告警在 TBS 下没有 0x2E 数据，会保持未知/不触发；链路统计和电池告警仍来自 0x14/0x08，继续工作。
- 不在本次给 STATUS 增加 family 字节；如果以后 App 需要区分，再单独做协议版本升级。

### 6.8 文档与构建

- `README.md` / `README` 中文：功能列表加 TBS Crossfire；构建段加 `idf.py menuconfig` 的 `ELRS Helper → Supported TX module families` 说明，默认 Both。
- `HARDWARE.md`：模块侧不再写死 ELRS；说明 TBS 400k 单线半双工与自动探测。
- `UI.md`：TBS 页面可达性、长按 UP 进 ALL PARAMS、MODEL/BINDING 在 TBS 下隐藏。
- `CRSF2.md`：模块侧候选表与 family 隔离。
- 新增 `sdkconfig.elrs.defaults` / `sdkconfig.tbs.defaults`（只有 choice 一行），供本地构建矩阵使用；默认 `sdkconfig.defaults` 保持 Both。

## 7. 测试计划

### 7.1 主机测试

- `module_family` 纯函数：`ExpressLRS TX`、`ELRS 2.4GHz`、`TBS CROSSFIRE TX`、`Tango 2`、`Unknown`、大小写混合。
- `module_link` 纯状态机：初始候选 0；两个合法帧 → `ACTION_LOCK`；窗口到期 → `ACTION_NEXT`，到表尾回绕；锁定后 3 s 静默 → `ACTION_RELOCK`；`should_ping` 按 25 ms 节奏返回真，`note_ping` 推进节奏。
- `module_command` 纯函数：`(READY, 4) → START`、`(CONFIRMATION_NEEDED, 4) → CONFIRM`、`(任意, 5) → CANCEL`。
- TBS 黄金帧：
  - `0x29` 的尾部偏移不在主机测试范围内（`crsf_driver.c` 无法主机编译）：名字 `TBS CROSSFIRE TX` 的识别由 `module_family` 测试覆盖，`params_total` 偏移是否正确由 T0 真机日志核对。
  - `0x2B`：FLOAT、TEXT_SELECTION、FOLDER（含 legacy 空子项列表）、COMMAND；验证 parent/type/值/选项/分块重组。
  - `0x2D` 写/回显：数值、SELECT、STRING、COMMAND 状态。
  - `OUT_OF_RANGE (0x7F)` 被忽略而不是当成未知类型。
  - 注：仓库里没有 TBS 实机抓包，这些向量是按反汇编出的字段布局合成的；真机 T0 抓包必须回填或校正（见 7.4）。
- Family gate：TBS family 下 `crsf_driver_request_elrs_status()`、`request_uid()`、`set_bind_phrase()` 返回 false；不产生 0x2D/0x7A/0x7C 帧。`crsf_driver` 不可主机编译，这一项由 T4 真机日志（无这些帧）与代码审查验证，计划里不写成主机测试。
- 构建宏：`ELRS_HELPER_ENABLE_ELRS=0` / `ELRS_HELPER_ENABLE_TBS=0` 时 `module_link` 的候选表相应裁剪；两者都 0 时 `#error`。三种组合由 7.2 的构建矩阵覆盖。

现有 `tools/tests/build_tests.ps1` 只编纯逻辑模块；新增 `module_family.c`、`module_link.c`、`module_command.c` 及其测试文件。0x2B 解析测试要主机编译 `crsf_params.c`：在 `tools/tests/` 下补 `freertos/FreeRTOS.h`（portMUX 空实现）和 `esp_log.h`（引用 tag/fmt 的空日志宏），把 `main/crsf_params.c` 加入候选表。`OUT_OF_RANGE` 的类型判定放进 `crsf_params.h` 的内联函数，随同一测试文件覆盖。

### 7.2 构建矩阵

本地至少验证三种 Kconfig 组合：

```bash
idf.py -B build-elrs -DSDKCONFIG=build-elrs/sdkconfig \
  -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.elrs.defaults" build
idf.py -B build-tbs -DSDKCONFIG=build-tbs/sdkconfig \
  -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.tbs.defaults" build
idf.py -B build-both build   # 默认
```

三种都要编译通过；Both 的固件继续供网页烧写器使用。CI 可只保留默认构建，矩阵作为本地/推送前检查（builder call：如需推送前门禁，再加一个 GitHub Actions 矩阵 job）。

### 7.3 模拟器

模拟器目前注入 ELRS 参数 fixture，不改也能验证 UI 不回归。若时间允许，给 `tools/sim` 增加一份 TBS fixture（名字 `TBS CROSSFIRE TX`、含 legacy folder），让板子 UI 在浏览器里走一遍 TBS 参数树；不是本次的硬性门禁。

### 7.4 真机（需要硬件）

| 阶段 | 硬件 | 验证 |
|---|---|---|
| E1 | ELRS 高频头 | 现有 3.75M 链路、参数树、Model ID、绑定短语、遥测全部不回归 |
| T0 | TBS 高频头 | 打开 `read` 日志抓真实 `0x29`/`0x2B`/`0x2D` 十六进制，与 7.1 的合成向量逐字节对照；尾部布局不一致时先修解析偏移，再进入 T1 |
| T1 | TBS 高频头（400k 不反相） | 上电锁定、0x29 名字/固件、参数树读取、SELECT/FLOAT/STRING 写入、命令 START/POLL/CONFIRM |
| T2 | 同上 | RC 转发不中断；回传 0x14/0x08 到 PL18；拔插后重新锁定 |
| T3 | TBS 高频头（如实际为反相） | 400k 反相候选能锁定 |
| T4 | TBS-only 固件 | 不探测 3.75M、ELRS 专属帧不出现、参数树正常 |
| T5 | ELRS-only 固件 | 不探测 TBS 候选，ELRS 行为不变 |

T0–T5 在真机执行，原始日志与结论写进提交信息/计划文件，并汇总到 PR 描述。T0 是“0x29 尾部布局按现有解析”这一前提的信任门禁：T0 不通过，T1 的参数树结果不作数。

## 8. 风险与回退

| 风险 | 缓解 |
|---|---|
| TBS 实际极性/波特率不在候选表 | 候选表集中在 `module_link.c`，真机失败时加一项即可；日志打印每个候选的结果 |
| 探测误锁（错误波特率下偶然 CRC 合法） | 同一候选要求 2 个合法帧；优先 0x29/0x14/0x08；日志记录帧类型 |
| 探测影响 RC 转发 | 探测只在模块总线空隙发 ping；转发始终优先；候选切换只在两帧之间做 |
| TBS 模块没有 RC 帧时不响应 ping | 真机测试时保持遥控器开机；必要时后续加“合成中性 0x16 帧”作为 bench 模式（非目标） |
| TBS 命令时序与预期不符 | 状态机按 crsf.md 实现并有纯函数测试；真机异常时可临时关闭 TBS 轮询（保留 START 单发），参数读写不受影响；用 T0 的原始帧日志定位 |
| 旧 `sdkconfig` 没有新 choice | `module_config.h` 回退 Both；`sdkconfig.defaults` 显式写 Both |
| ELRS 回归 | 默认 Both 且 ELRS 候选第一；E1 真机回归；ELRS-only 构建矩阵 |

回退：把 `ELRS_HELPER_MODULE_SUPPORT` 设为 ELRS only，或 revert 桥接状态机提交；TBS 支持与 ELRS 共用参数栈，回退不影响数据格式。

## 9. 已定决策与 builder 自决项

### 已定（来自用户/证据）

- 运行时自动识别，不要求手动选模块类型。
- 编译期开关三选一：ELRS only / TBS only / Both，默认 Both。
- 只做高频头（0xEE）调参，不枚举 TBS 总线其他设备。
- BLE 协议不变。
- ELRS 现有行为不变。
- 交付方式：`feature/tbs-support` 从最新 `origin/main` 分出，推送到 `SchrodiL/ExpressLRS-Helper` 并开 PR 到 `main`；管理员权限只简化推送，不跳过评审记录。
- 手头有 TBS 高频头，T0–T5 真机验证在本次交付范围内；型号与固件版本在 T0 记录。

### builder 自决（实现方式与交互细节）

- 候选窗口 1200/600 ms、ping 25 ms、锁定 2 帧、掉线 3 s 的具体数值。
- TBS 字段超时 300 ms；是否以后加字段间隔。
- 长按 UP 进 ALL PARAMS 的具体按键提示文案。
- 是否加 CI 矩阵 job；本地构建矩阵必须做。
- 是否在 DEVICE 页显示 family 标签。
- TBS 命令纳入 v1：按 START → POLL → CONFIRM/READY 生命周期实现，第二次按同一命令即确认。
- 探测与命令决策抽成纯模块（`module_link`、`module_command`），主机可测；轮询节奏留在驱动内。
- 设置首页 UP 改为释放进 PROFILE、长按进 ALL PARAMS（监视模式不变）。
- TBS 黄金向量先按反汇编合成，真机 T0 抓包作为信任门禁。
- 发布默认 Both：ELRS 是候选 0、线路配置与现状相同，启动行为不变。

## 10. 待确认

- TBS 模块实际极性（不反相/反相）与波特率（400k/115200），以 T0 真机日志为准；候选表已覆盖两种。
- TBS 型号与固件版本在 T0 记录，用于对齐参数树与命令行为。

手头已有 TBS 高频头，T0–T5 都在本次交付范围内；交付走 `feature/tbs-support` 分支 + PR。
