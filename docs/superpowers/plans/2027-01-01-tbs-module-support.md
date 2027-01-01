# TBS Crossfire 高频头支持 实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 模块仓插入 ELRS 或 TBS Crossfire 高频头时自动识别链路参数，让板子 UI 与 BLE App 共用同一套参数树完成读取、修改和命令执行，并提供 ELRS/TBS 的编译期开关。

**Architecture:** 纯逻辑模块 `module_link` 按编译期候选表轮询 (波特率, 极性)，在模块总线空隙里 ping，收到两个 CRC 合法帧后锁定；`module_family` 用 0x29 设备名判定家族，驱动据此屏蔽 ELRS 专属帧。参数解析、UI、BLE 保持共享；TBS 命令由纯函数 `module_command` 决定 START/CONFIRM/CANCEL，驱动负责 POLL 节奏。

**Tech Stack:** ESP-IDF v6.0（C17）、ESP32-C3、FreeRTOS、NimBLE；主机测试用 MinGW gcc + `tools/tests/build_tests.ps1`；Windows PowerShell。

**Spec:** [2027-01-01-tbs-module-support-design.md](file:///C:/Users/ASUS/Desktop/elrs-helper/docs/superpowers/specs/2027-01-01-tbs-module-support-design.md)

## Global Constraints

- 交付方式：从最新 `origin/main` 建 `feature/tbs-support`，每个任务一次提交；分支推送到 `origin`（SchrodiL/ExpressLRS-Helper），开 PR 到 `main`，不由本地直接合并 main。
- ELRS 开机行为不变：候选 0 是 `3750000` baud、反相；`halfduplex_uart_init()` 的默认值不改。
- BLE 协议字节不变：不修改 `main/ble_protocol.*`，不修改 Android App。
- 新增板子文案沿用现有风格：全大写、短标签（`TBS`），只用现有 5×7 字体。
- 主机测试必须能通过 `gcc -std=c17 -Wall -Wextra -Werror`。
- `sdkconfig` 已 gitignore；验证 Kconfig 时用独立 `-B` 构建目录与独立 `SDKCONFIG`，不要提交生成的配置。
- 固件构建使用仓库现有 ESP-IDF（README 写 v6.0；CI 容器 v5.4.2），本计划不升级任何工具链。

## Review Focus

1. 错误波特率下的乱码字节不能锁定链路——同一候选必须收到 2 个 CRC 合法帧。
2. 锁定后拔掉/更换模块：3 s 静默必须回到探测，并在后续窗口找到新家族。
3. 只给模块供电、遥控器静默时，探测 ping 必须持续产生边沿（ELRS autobaud 依赖它）。
4. TBS 命令处于 `CONFIRMATION_NEEDED` 时再次按下应发 CONFIRM；显式 CANCEL 必须原样透传。
5. 0x2B 类型字节：`0x7F` 判为 OUT_OF_RANGE，`0x89` 判为 hidden SELECT，`0x49` 判为 SELECT（ELRS 隐藏位不改变类型）。

---

### Task 1: `module_family` 纯函数

**Files:**
- Create: `main/module_family.h`
- Create: `main/module_family.c`
- Create: `tools/tests/test_module_family.c`
- Modify: `tools/tests/build_tests.ps1`（候选表）
- Modify: `tools/tests/test_main.c`（声明与调用）

**Interfaces:**
- Produces:
  ```c
  typedef enum {
      CRSF_MODULE_FAMILY_UNKNOWN = 0,
      CRSF_MODULE_FAMILY_ELRS,
      CRSF_MODULE_FAMILY_TBS,
  } crsf_module_family_t;

  crsf_module_family_t crsf_module_family_from_name(const char *name);
  ```

- [ ] **Step 1: 建分支并确认工作区干净**

```powershell
git fetch origin
git switch main
git merge --ff-only origin/main
git switch -c feature/tbs-support
```

Expected: `main` 快进到 `origin/main`；分支创建成功（已有未跟踪文件保持原样）。

- [ ] **Step 2: 写失败测试**

`tools/tests/test_module_family.c`：

```c
#include "module_family.h"
#include "test_harness.h"

void test_module_family(void)
{
    TEST_ASSERT(crsf_module_family_from_name("ExpressLRS TX") == CRSF_MODULE_FAMILY_ELRS);
    TEST_ASSERT(crsf_module_family_from_name("ELRS 2.4GHz") == CRSF_MODULE_FAMILY_ELRS);
    TEST_ASSERT(crsf_module_family_from_name("elrs") == CRSF_MODULE_FAMILY_ELRS);
    TEST_ASSERT(crsf_module_family_from_name("TBS CROSSFIRE TX") == CRSF_MODULE_FAMILY_TBS);
    TEST_ASSERT(crsf_module_family_from_name("Tango 2") == CRSF_MODULE_FAMILY_TBS);
    TEST_ASSERT(crsf_module_family_from_name("TBS TRACER") == CRSF_MODULE_FAMILY_TBS);
    TEST_ASSERT(crsf_module_family_from_name("Unknown Module") == CRSF_MODULE_FAMILY_UNKNOWN);
    TEST_ASSERT(crsf_module_family_from_name("") == CRSF_MODULE_FAMILY_UNKNOWN);
    TEST_ASSERT(crsf_module_family_from_name(NULL) == CRSF_MODULE_FAMILY_UNKNOWN);
}
```

- [ ] **Step 3: 注册测试**

`tools/tests/build_tests.ps1` 的 `$candidates` 增加：

```powershell
    "$root\main\module_family.c",
    "$root\tools\tests\test_module_family.c",
```

`tools/tests/test_main.c` 增加 `void test_module_family(void);` 并在 `test_run_all()` 里调用 `test_module_family();`。

- [ ] **Step 4: 运行确认失败**

```powershell
powershell -File tools/tests/build_tests.ps1
```

Expected: 编译失败，`module_family.h: No such file or directory`。

- [ ] **Step 5: 实现**

`main/module_family.h`：`#pragma once` + 上面的枚举与函数声明。

`main/module_family.c`：ASCII 大小写不敏感子串匹配，无动态分配。匹配顺序：先 `elrs` 或 `expresslrs` → ELRS；再 `tbs`、`crossfire`、`tango`、`tracer` → TBS；都没命中 → UNKNOWN。`NULL` 或空串 → UNKNOWN。

- [ ] **Step 6: 运行确认通过**

```powershell
powershell -File tools/tests/build_tests.ps1
```

Expected: 输出 `0 failed`，退出码 0。

- [ ] **Step 7: 提交**

```powershell
git add main/module_family.h main/module_family.c tools/tests/test_module_family.c tools/tests/build_tests.ps1 tools/tests/test_main.c
git commit -m "feat(crsf): classify module family from device name"
```

---

### Task 2: 构建开关与 `module_link` 探测状态机

**Files:**
- Create: `main/module_config.h`
- Create: `main/Kconfig.projbuild`
- Create: `sdkconfig.elrs.defaults`
- Create: `sdkconfig.tbs.defaults`
- Modify: `sdkconfig.defaults`（末尾加一行）
- Create: `main/module_link.h`
- Create: `main/module_link.c`
- Create: `tools/tests/test_module_link.c`
- Modify: `tools/tests/build_tests.ps1`、`tools/tests/test_main.c`

**Interfaces:**
- Consumes: `crsf_module_family_t`（Task 1）。
- Produces:
  ```c
  #define MODULE_LINK_PROBE_PING_BURST 4

  typedef struct {
      uint32_t baud;
      bool inverted;
      crsf_module_family_t family;
  } module_link_candidate_t;

  typedef enum {
      MODULE_LINK_ACTION_NONE = 0,
      MODULE_LINK_ACTION_LOCK,
      MODULE_LINK_ACTION_NEXT,
      MODULE_LINK_ACTION_RELOCK,
  } module_link_action_t;

  typedef struct {
      uint8_t candidate_index;
      uint8_t valid_frames;
      bool locked;
      uint64_t deadline_us;
      uint64_t last_valid_us;
      uint64_t next_ping_us;
  } module_link_state_t;

  size_t module_link_candidate_count(void);
  const module_link_candidate_t *module_link_candidate_at(size_t index);
  void module_link_init(module_link_state_t *st, uint64_t now_us);
  void module_link_note_valid_frame(module_link_state_t *st, uint64_t now_us);
  bool module_link_should_ping(const module_link_state_t *st, uint64_t now_us);
  void module_link_note_ping(module_link_state_t *st, uint64_t now_us);
  const module_link_candidate_t *module_link_current(const module_link_state_t *st);
  module_link_action_t module_link_tick(module_link_state_t *st, uint64_t now_us);
  ```

- [ ] **Step 1: 写失败测试**

`tools/tests/test_module_link.c`：

```c
#include "module_link.h"
#include "test_harness.h"

#define MS 1000ULL

void test_module_link(void)
{
    module_link_state_t st;

    /* 默认 Both：3.75M 反相在前，TBS 四组在后。 */
    module_link_init(&st, 0);
    TEST_ASSERT(module_link_candidate_count() == 5);
    TEST_ASSERT(module_link_current(&st)->baud == 3750000UL);
    TEST_ASSERT(module_link_current(&st)->inverted);

    /* ping 节奏 25 ms。 */
    TEST_ASSERT(module_link_should_ping(&st, 0));
    module_link_note_ping(&st, 0);
    TEST_ASSERT(!module_link_should_ping(&st, 24 * MS));
    TEST_ASSERT(module_link_should_ping(&st, 25 * MS));

    /* 第一个窗口 1200 ms，之后每个 600 ms，到表尾回绕。 */
    TEST_ASSERT(module_link_tick(&st, 1199 * MS) == MODULE_LINK_ACTION_NONE);
    TEST_ASSERT(module_link_tick(&st, 1200 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_current(&st)->baud == 400000UL);
    TEST_ASSERT(!module_link_current(&st)->inverted);
    TEST_ASSERT(module_link_tick(&st, 1800 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_tick(&st, 2400 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_tick(&st, 3000 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_tick(&st, 3600 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_current(&st)->baud == 3750000UL);

    /* 两个合法帧才锁定；锁定后停止探测 ping。 */
    module_link_init(&st, 0);
    module_link_note_valid_frame(&st, 10 * MS);
    TEST_ASSERT(module_link_tick(&st, 11 * MS) == MODULE_LINK_ACTION_NONE);
    module_link_note_valid_frame(&st, 20 * MS);
    TEST_ASSERT(module_link_tick(&st, 21 * MS) == MODULE_LINK_ACTION_LOCK);
    TEST_ASSERT(!module_link_should_ping(&st, 22 * MS));

    /* 锁定后 3 s 静默才重探。 */
    TEST_ASSERT(module_link_tick(&st, 3020 * MS) == MODULE_LINK_ACTION_NONE);
    TEST_ASSERT(module_link_tick(&st, 3022 * MS) == MODULE_LINK_ACTION_RELOCK);
    TEST_ASSERT(module_link_should_ping(&st, 3022 * MS));
}
```

- [ ] **Step 2: 注册测试**

`build_tests.ps1` 候选表加 `main/module_link.c`、`tools/tests/test_module_link.c`；`test_main.c` 加声明与调用。

- [ ] **Step 3: 运行确认失败**

```powershell
powershell -File tools/tests/build_tests.ps1
```

Expected: 失败，找不到 `module_link.h`。

- [ ] **Step 4: 写构建开关**

`main/Kconfig.projbuild`：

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

`main/module_config.h`：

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

`sdkconfig.defaults` 末尾加：`CONFIG_ELRS_HELPER_MODULE_SUPPORT_BOTH=y`。

`sdkconfig.elrs.defaults`：`CONFIG_ELRS_HELPER_MODULE_SUPPORT_ELRS=y`。
`sdkconfig.tbs.defaults`：`CONFIG_ELRS_HELPER_MODULE_SUPPORT_TBS=y`。

- [ ] **Step 5: 实现 `module_link`**

`main/module_link.c` 内候选表：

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

时间常量（文件内）：`FIRST_WINDOW` 1200 ms、`WINDOW` 600 ms、`PROBE_PING` 25 ms、`LOCK_FRAMES` 2、`LOSS` 3000 ms。

行为：
- `init`：候选 0，`deadline = now + FIRST_WINDOW`，`last_valid = now`，`next_ping = now`，未锁定。
- `note_valid_frame`：更新 `last_valid`；未锁定时 `valid_frames++`。
- `should_ping`：仅未锁定时按 `next_ping` 判断；`note_ping` 推进 25 ms。
- `tick`：锁定状态且 `now - last_valid > LOSS` → 清 `valid_frames`、`deadline = now + WINDOW`、`next_ping = now`，返回 RELOCK；未锁定且 `valid_frames >= 2` → 锁定并返回 LOCK；未锁定且 `now >= deadline` → 候选 +1（回绕），清零帧数，`deadline = now + (index == 0 ? FIRST : WINDOW)`，`next_ping = now`，返回 NEXT；否则 NONE。

- [ ] **Step 6: 运行确认通过**

```powershell
powershell -File tools/tests/build_tests.ps1
```

Expected: `0 failed`。

- [ ] **Step 7: 提交**

```powershell
git add main/Kconfig.projbuild main/module_config.h main/module_link.h main/module_link.c sdkconfig.defaults sdkconfig.elrs.defaults sdkconfig.tbs.defaults tools/tests/test_module_link.c tools/tests/build_tests.ps1 tools/tests/test_main.c
git commit -m "feat(crsf): add module link probe state machine and family build switch"
```

---

### Task 3: `module_command` 命令决策

**Files:**
- Create: `main/module_command.h`
- Create: `main/module_command.c`
- Create: `tools/tests/test_module_command.c`
- Modify: `tools/tests/build_tests.ps1`、`tools/tests/test_main.c`

**Interfaces:**

```c
#define CRSF_CMD_STATUS_READY               0
#define CRSF_CMD_STATUS_START               1
#define CRSF_CMD_STATUS_PROGRESS            2
#define CRSF_CMD_STATUS_CONFIRMATION_NEEDED 3
#define CRSF_CMD_STATUS_CONFIRM             4
#define CRSF_CMD_STATUS_CANCEL              5
#define CRSF_CMD_STATUS_POLL                6

uint8_t module_command_map_write(uint8_t cached_status, uint8_t requested_status);
```

- [ ] **Step 1: 写失败测试**

```c
#include "module_command.h"
#include "test_harness.h"

void test_module_command(void)
{
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_READY, 4) == CRSF_CMD_STATUS_START);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_PROGRESS, 4) == CRSF_CMD_STATUS_START);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_CONFIRMATION_NEEDED, 4) == CRSF_CMD_STATUS_CONFIRM);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_CONFIRMATION_NEEDED, 5) == CRSF_CMD_STATUS_CANCEL);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_READY, 5) == CRSF_CMD_STATUS_CANCEL);
    TEST_ASSERT(module_command_map_write(CRSF_CMD_STATUS_PROGRESS, 6) == CRSF_CMD_STATUS_POLL);
}
```

- [ ] **Step 2: 注册并确认失败**

候选表与 `test_main.c` 同前；`powershell -File tools/tests/build_tests.ps1`，Expected: 找不到 `module_command.h`。

- [ ] **Step 3: 实现**

仅当 `requested_status == CRSF_CMD_STATUS_CONFIRM` 时改写：`cached_status == CONFIRMATION_NEEDED` 返回 CONFIRM，否则返回 START；其他请求原样返回。

- [ ] **Step 4: 运行确认通过**

```powershell
powershell -File tools/tests/build_tests.ps1
```

Expected: `0 failed`。

- [ ] **Step 5: 提交**

```powershell
git add main/module_command.h main/module_command.c tools/tests/test_module_command.c tools/tests/build_tests.ps1 tools/tests/test_main.c
git commit -m "feat(crsf): add TBS command write decision"
```

---

### Task 4: 模块侧 UART 运行时切换

**Files:**
- Modify: `main/halfduplex_uart.h`
- Modify: `main/halfduplex_uart.c`

**Interfaces:**

```c
esp_err_t halfduplex_uart_set_line_config(uint32_t baud, bool inverted);
```

- [ ] **Step 1: 声明并实现**

头文件在 `halfduplex_uart_get_baudrate()` 旁声明。实现顺序：
1. `baud == 0` → `ESP_ERR_INVALID_ARG`；与当前 `g_current_baudrate`、`g_inverted` 都相同 → `ESP_OK`。
2. `uart_wait_tx_done(CRSF_UART_NUM, pdMS_TO_TICKS(20))`（忽略超时）。
3. `uart_flush_input(CRSF_UART_NUM)`。
4. 用与 `halfduplex_uart_init()` 相同的 8N1 配置（仅 `baud_rate` 变化）调用 `uart_param_config()`；失败直接返回错误。
5. 更新 `g_current_baudrate`、`g_inverted`，调用 `halfduplex_bus_set_rx()` 让 GPIO 矩阵按新极性重新接 RX。

- [ ] **Step 2: 编译**

```powershell
idf.py build
```

Expected: `Project build complete`。

- [ ] **Step 3: 提交**

```powershell
git add main/halfduplex_uart.h main/halfduplex_uart.c
git commit -m "feat(crsf): allow runtime module-side baud and polarity changes"
```

---

### Task 5: 参数类型位与 0x2B 主机测试

**Files:**
- Modify: `main/crsf_params.h`（内联类型判定）
- Modify: `main/crsf_params.c`（使用内联函数）
- Create: `tools/tests/freertos/FreeRTOS.h`
- Create: `tools/tests/esp_log.h`
- Create: `tools/tests/test_crsf_params.c`
- Modify: `tools/tests/build_tests.ps1`、`tools/tests/test_main.c`

**Interfaces:**
- Produces: `static inline uint8_t crsf_param_type_from_raw(uint8_t raw)` in `crsf_params.h`.

- [ ] **Step 1: 写失败测试**

`tools/tests/test_crsf_params.c`：

```c
#include <string.h>

#include "crsf_params.h"
#include "test_harness.h"

#define MODULE 0xEE

static size_t frame_begin(uint8_t *f, uint8_t field)
{
    f[0] = 0xC8;
    f[2] = 0x2B;
    f[3] = 0xEA;
    f[4] = MODULE;
    f[5] = field;
    f[6] = 0;
    return 7;
}

static size_t frame_end(uint8_t *f, size_t n)
{
    f[1] = (uint8_t)(n - 2);
    f[n] = 0;
    return n + 1;
}

static size_t put_str(uint8_t *f, size_t n, const char *s)
{
    const size_t len = strlen(s) + 1;
    memcpy(&f[n], s, len);
    return n + len;
}

static size_t put_be32(uint8_t *f, size_t n, int32_t v)
{
    const uint32_t u = (uint32_t)v;
    f[n++] = (uint8_t)(u >> 24);
    f[n++] = (uint8_t)(u >> 16);
    f[n++] = (uint8_t)(u >> 8);
    f[n++] = (uint8_t)u;
    return n;
}

static void feed(uint8_t *f, size_t n)
{
    n = frame_end(f, n);
    crsf_params_handle_response(f, n);
}

void test_crsf_params(void)
{
    uint8_t f[128];
    size_t n = 0;
    crsf_param_field_t out;

    TEST_ASSERT(crsf_param_type_from_raw(0x09) == PARAM_FIELD_SELECT);
    TEST_ASSERT(crsf_param_type_from_raw(0x49) == PARAM_FIELD_SELECT);
    TEST_ASSERT(crsf_param_type_from_raw(0x89) == PARAM_FIELD_SELECT);
    TEST_ASSERT(crsf_param_type_from_raw(0x7F) == PARAM_FIELD_OUT_OF_RANGE);
    TEST_ASSERT(crsf_param_type_from_raw(0xFF) == PARAM_FIELD_OUT_OF_RANGE);

    crsf_params_init();
    crsf_params_start_load(MODULE, 5);

    /* 1: TEXT_SELECTION */
    n = frame_begin(f, 1);
    f[n++] = 0;
    f[n++] = PARAM_FIELD_SELECT;
    n = put_str(f, n, "Power");
    n = put_str(f, n, "10;25;100");
    f[n++] = 1;
    f[n++] = 0;
    f[n++] = 2;
    f[n++] = 0;
    n = put_str(f, n, "mW");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 1, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_SELECT);
    TEST_ASSERT(out.parent == 0);
    TEST_ASSERT(out.value == 1);
    TEST_ASSERT(strcmp(out.values, "10;25;100") == 0);
    TEST_ASSERT(strcmp(out.unit, "mW") == 0);

    /* 2: FLOAT */
    n = frame_begin(f, 2);
    f[n++] = 0;
    f[n++] = PARAM_FIELD_FLOAT;
    n = put_str(f, n, "Pwr");
    n = put_be32(f, n, 250);
    n = put_be32(f, n, 10);
    n = put_be32(f, n, 1000);
    n = put_be32(f, n, 500);
    f[n++] = 0;
    n = put_be32(f, n, 10);
    n = put_str(f, n, "mW");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 2, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_FLOAT);
    TEST_ASSERT(out.float_value == 250.0f);
    TEST_ASSERT(out.float_min == 10.0f);
    TEST_ASSERT(out.float_max == 1000.0f);
    TEST_ASSERT(out.float_default == 500.0f);
    TEST_ASSERT(out.step == 10);

    /* 3: legacy FOLDER，没有子项列表 */
    n = frame_begin(f, 3);
    f[n++] = 0;
    f[n++] = PARAM_FIELD_FOLDER;
    n = put_str(f, n, "RF");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 3, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_FOLDER);
    TEST_ASSERT(strcmp(out.name, "RF") == 0);

    /* 4: OUT_OF_RANGE */
    n = frame_begin(f, 4);
    f[n++] = 0;
    f[n++] = 0x7F;
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 4, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_OUT_OF_RANGE);

    /* 5: 带 hidden 位的 SELECT */
    n = frame_begin(f, 5);
    f[n++] = 0;
    f[n++] = (uint8_t)(0x80 | PARAM_FIELD_SELECT);
    n = put_str(f, n, "Hidden");
    n = put_str(f, n, "a;b");
    f[n++] = 0;
    f[n++] = 0;
    f[n++] = 1;
    f[n++] = 0;
    n = put_str(f, n, "");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 5, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_SELECT);
    TEST_ASSERT(out.hidden);

    TEST_ASSERT(crsf_params_is_loaded(MODULE));
}
```

- [ ] **Step 2: 加主机 stub 并注册**

`tools/tests/freertos/FreeRTOS.h`：

```c
#pragma once

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(mux) ((void)(mux))
#define portEXIT_CRITICAL(mux) ((void)(mux))
```

`tools/tests/esp_log.h`：

```c
#pragma once

#define ESP_LOGI(tag, fmt, ...) ((void)(tag), (void)(fmt))
#define ESP_LOGW(tag, fmt, ...) ((void)(tag), (void)(fmt))
#define ESP_LOGE(tag, fmt, ...) ((void)(tag), (void)(fmt))
```

`build_tests.ps1` 候选表加 `main/crsf_params.c`、`tools/tests/test_crsf_params.c`；`test_main.c` 加声明与调用。

- [ ] **Step 3: 运行确认失败**

```powershell
powershell -File tools/tests/build_tests.ps1
```

Expected: 失败，`crsf_param_type_from_raw` 未定义。

- [ ] **Step 4: 实现类型判定**

在 `crsf_params.h` 的掩码定义之后加：

```c
static inline uint8_t crsf_param_type_from_raw(uint8_t raw)
{
    if ((raw & 0x7Fu) == (uint8_t)PARAM_FIELD_OUT_OF_RANGE) {
        return (uint8_t)PARAM_FIELD_OUT_OF_RANGE;
    }
    return raw & CRSF_PARAM_FIELD_TYPE_MASK;
}
```

`crsf_params.c` 的 `crsf_params_parse_field_payload()` 改为：

```c
field->type = crsf_param_type_from_raw(payload[offset]);
field->hidden = (payload[offset] & CRSF_PARAM_FIELD_HIDDEN_FLAG) ? true : false;
offset++;
```

如果 `-Werror` 报某个只在日志参数里出现的变量未使用，在该变量定义处加 `(void)var;`，不要改日志宏。

- [ ] **Step 5: 运行确认通过**

```powershell
powershell -File tools/tests/build_tests.ps1
```

Expected: `0 failed`，且原有测试全部仍通过。

- [ ] **Step 6: 提交**

```powershell
git add main/crsf_params.h main/crsf_params.c tools/tests/freertos/FreeRTOS.h tools/tests/esp_log.h tools/tests/test_crsf_params.c tools/tests/build_tests.ps1 tools/tests/test_main.c
git commit -m "fix(crsf): classify out-of-range parameter types and host-test 0x2B parsing"
```

---

### Task 6: 驱动的家族状态、ELRS 专属帧屏蔽与超时

**Files:**
- Modify: `main/crsf_driver.h`
- Modify: `main/crsf_driver.c`
- Modify: `main/CMakeLists.txt`

**Interfaces:**
- Consumes: `crsf_module_family_from_name()`（Task 1）。
- Produces:
  ```c
  void crsf_driver_set_transport_family(crsf_module_family_t family);
  crsf_module_family_t crsf_driver_get_module_family(void);
  ```

- [ ] **Step 1: 加 CMake 源文件**

`main/CMakeLists.txt` 的 `SRCS` 加 `"module_family.c"`、`"module_link.c"`、`"module_command.c"`。

- [ ] **Step 2: 加 API 与状态**

`crsf_driver.h` 加 `#include "module_family.h"`，并在 `crsf_driver_send_model_id()` 附近声明两个新函数。

`crsf_driver.c` 加 `#include "module_family.h"`；文件级 `static crsf_module_family_t s_module_family = CRSF_MODULE_FAMILY_UNKNOWN;`，读写都用 `g_status_lock`。

- [ ] **Step 3: 0x29 名字判定家族**

`crsf_parse_device_info_to_status()` 在 `portEXIT_CRITICAL` 之后：

```c
const crsf_module_family_t fam = crsf_module_family_from_name(info.device_name);
if (fam != CRSF_MODULE_FAMILY_UNKNOWN) {
    crsf_driver_set_transport_family(fam);
}
ESP_LOGI(TAG, "device info: name=\"%s\" fldcnt=%u fw=%u.%u.%u",
         info.device_name, (unsigned)info.fldcnt,
         (unsigned)info.fw_major, (unsigned)info.fw_minor, (unsigned)info.fw_revision);
```

- [ ] **Step 4: 屏蔽 ELRS 专属帧**

在下列函数第一行加 `if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) return false;`：
- `crsf_driver_request_elrs_status()`
- `crsf_driver_request_uid()`
- `crsf_driver_set_bind_phrase()`
- `crsf_rx_model_try_send()`
- `crsf_driver_bridge_send_model_id()`，并在返回前于 `g_runtime_lock` 内把 `g_runtime.model_id_bridge_pending = false;`

- [ ] **Step 5: 按家族取超时**

在 `crsf_driver.c` 顶部加：

```c
static uint32_t crsf_param_field_timeout_ms(void)
{
    switch (crsf_driver_get_module_family()) {
    case CRSF_MODULE_FAMILY_TBS:  return 300;
    case CRSF_MODULE_FAMILY_ELRS: return 150;
    default:                      return 250;
    }
}

static uint32_t crsf_param_auto_retry_ms(void)
{
    return crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS
               ? 300u : CRSF_PARAM_AUTO_RETRY_MS;
}
```

`crsf_param_timeout_check()` 的 `pdMS_TO_TICKS(CRSF_PARAM_FIELD_TIMEOUT_MS)` 改为 `pdMS_TO_TICKS(crsf_param_field_timeout_ms())`；`CRSF_PARAM_AUTO_RETRY_MS` 的使用处改为 `crsf_param_auto_retry_ms()`。

- [ ] **Step 6: 编译**

```powershell
idf.py build
```

Expected: `Project build complete`；`tools/tests/build_tests.ps1` 仍 `0 failed`。

- [ ] **Step 7: 提交**

```powershell
git add main/crsf_driver.h main/crsf_driver.c main/CMakeLists.txt
git commit -m "feat(crsf): track module family and gate ELRS-only traffic"
```

---

### Task 7: TBS 命令拦截与 POLL 节奏

**Files:**
- Modify: `main/crsf_driver.c`

**Interfaces:**
- Consumes: `module_command_map_write()`（Task 3）、`crsf_params_get_field_snapshot()`。

- [ ] **Step 1: 加轮询状态**

```c
typedef struct {
    bool active;
    bool seen_busy;
    uint8_t field_id;
    TickType_t next_tick;
    TickType_t deadline;
} crsf_cmd_poll_t;
static crsf_cmd_poll_t s_cmd_poll;
```

所有字段读写都在 `g_runtime_lock` 内；发送前复制到局部变量。

- [ ] **Step 2: 在 `crsf_driver_write_param()` 里改写命令值**

当 `device_id == CRSF_ADDRESS_DEST_MODULE && len == 1 && family == CRSF_MODULE_FAMILY_TBS`，用 `crsf_params_get_field_snapshot()` 取字段；若类型为 `PARAM_FIELD_COMMAND`：
- `mapped = module_command_map_write(f.command_status, value[0]);`，把 `mapped` 放进写队列。
- `mapped` 为 START 或 CONFIRM 时置 `active = true`、`seen_busy = false`、`next_tick = now + 200 ms`、`deadline = now + 10 s`、`field_id = field_id`。

- [ ] **Step 3: 轮询发送**

新增 `static bool crsf_cmd_poll_try_send(TickType_t now)`，在 `crsf_driver_bridge_send_pending()` 的写队列分支之后、参数读分支之前调用；返回 true 时该函数直接 `return true`。

逻辑：未激活 → false；家族不是 TBS → 清除并 false；取不到字段快照 → 清除并 false；`command_status != READY` 记录 `seen_busy`；`seen_busy && command_status == READY` → 清除并 false；未到 `next_tick` → false；超过 `deadline` → 清除并 false；否则用 `crsf_params_build_write_frame(CRSF_ADDRESS_DEST_MODULE, field_id, &poll, 1, buf)`（`poll = CRSF_CMD_STATUS_POLL`）阻塞发送，`next_tick = now + 200 ms`，返回 true。

- [ ] **Step 4: 停止条件**

`crsf_driver_set_bridge_settings_mode(false)` 时清除 `s_cmd_poll`；`crsf_driver_set_transport_family()` 收到非 TBS 家族时清除。

- [ ] **Step 5: 编译**

```powershell
idf.py build
```

Expected: `Project build complete`。

- [ ] **Step 6: 提交**

```powershell
git add main/crsf_driver.c
git commit -m "feat(crsf): run TBS command lifecycle with START and POLL"
```

---

### Task 8: 桥接任务接入探测状态机

**Files:**
- Modify: `main/v2/v2_bridge.c`

**Interfaces:**
- Consumes: `module_link_*`（Task 2）、`halfduplex_uart_set_line_config()`（Task 4）、`crsf_driver_set_transport_family()`（Task 6）。

- [ ] **Step 1: 状态与头文件**

加 `#include "module_link.h"`；文件级 `static module_link_state_t s_link;`。

- [ ] **Step 2: 合法帧上报**

`module_handle_frame()` 开头（`s_stats.module_rx++` 之后）加：

```c
module_link_note_valid_frame(&s_link, (uint64_t)esp_timer_get_time());
```

- [ ] **Step 3: 探测 tick**

在 `bridge_driver_line_ready()` 之后新增 `static void bridge_link_tick(void)`：

```c
const int64_t now = esp_timer_get_time();
const bool radio_active =
    s_have_last && (now - s_last_done_us) < BRIDGE_RADIO_QUIET_US;
if (module_link_should_ping(&s_link, (uint64_t)now)) {
    if (bridge_query_line_ready(now, radio_active)) {
        for (int i = 0; i < MODULE_LINK_PROBE_PING_BURST; i++) {
            if (!crsf_driver_bridge_send_ping()) break;
        }
        s_last_mod_tx_us = esp_timer_get_time();
    }
    module_link_note_ping(&s_link, (uint64_t)now);
}
switch (module_link_tick(&s_link, (uint64_t)now)) {
case MODULE_LINK_ACTION_LOCK: {
    const module_link_candidate_t *c = module_link_current(&s_link);
    if (c) crsf_driver_set_transport_family(c->family);
    ESP_LOGI(TAG, "link locked: baud=%lu inverted=%d family=%d",
             (unsigned long)(c ? c->baud : 0), c ? (int)c->inverted : 0,
             c ? (int)c->family : 0);
    break;
}
case MODULE_LINK_ACTION_NEXT: {
    s_acc_len = 0;
    const module_link_candidate_t *c = module_link_current(&s_link);
    if (c) (void)halfduplex_uart_set_line_config(c->baud, c->inverted);
    ESP_LOGI(TAG, "link probe: next candidate baud=%lu inverted=%d",
             (unsigned long)(c ? c->baud : 0), c ? (int)c->inverted : 0);
    break;
}
case MODULE_LINK_ACTION_RELOCK:
    s_acc_len = 0;
    ESP_LOGW(TAG, "link lost: re-probing");
    break;
default:
    break;
}
```

- [ ] **Step 4: 初始化与调用**

`bridge_task()` 在进入主循环前：

```c
module_link_init(&s_link, (uint64_t)esp_timer_get_time());
const module_link_candidate_t *c0 = module_link_current(&s_link);
if (c0) (void)halfduplex_uart_set_line_config(c0->baud, c0->inverted);
```

主循环在 `drain_uart();` 之后调用 `bridge_link_tick();`。

- [ ] **Step 5: 探测期间暂停常规查询**

`bridge_try_module_queries()` 第一行加：

```c
if (!s_link.locked) {
    return;
}
```

- [ ] **Step 6: 编译并跑主机测试**

```powershell
idf.py build
powershell -File tools/tests/build_tests.ps1
```

Expected: 构建成功；`0 failed`。

- [ ] **Step 7: 提交**

```powershell
git add main/v2/v2_bridge.c
git commit -m "feat(bridge): auto-probe ELRS and TBS module links"
```

---

### Task 9: 板子 UI 入口与 TBS 页面

**Files:**
- Modify: `main/v2/v2_ui.c`

**Interfaces:**
- Consumes: `crsf_driver_get_module_family()`（Task 6）。

- [ ] **Step 1: 状态字段**

在 `s` 结构体的布尔字段区加 `bool up_hold_used;`（初值由静态零初始化保证）。

- [ ] **Step 2: 参数树入口**

在 `menu_enter()` 之后加：

```c
static void open_param_tree(void)
{
    if (!s.status.connected) {
        toast("NO MODULE");
        return;
    }
    s.menu_dir = 0;
    s.menu_stack_n = 0;
    rebuild_menu();
    scene_slide(SC_MENU, 0, -1);
}
```

- [ ] **Step 3: 设置首页按键**

`v2_ui.c` 设置首页分支（约 9707–9740 行）改为：
- CENTER：保持 `NO MODULE` 检查；TBS 时 `open_param_tree()` 并返回；ELRS 进入 MODEL。
- DOWN：保持检查；TBS 时直接返回；ELRS 进入 BINDING。
- UP：PRESS 时 `s.up_hold_used = false;`；LONG 时 `s.up_hold_used = true; open_param_tree();`；RELEASE 时若 `!s.up_hold_used` 且家族不是 TBS，才 `profiles_refresh_meta(); s.profile_sel = 0; scene_slide(SC_PROFILE, 0, -1);`，随后无论是否进入都清零 `s.up_hold_used`。

- [ ] **Step 4: DEVICE 页显示家族**

`draw_monitor_device_elrs()`：头部右侧 `ok` 且家族为 TBS 时用 `"TBS"` 代替 `s.rf_band`；`elrs_tiles()` 的状态文本在 TBS 时用 `"TBS"`、`active = ok`。

`draw_device_elrs()`：`ok` 且家族为 TBS 时头部右侧用 `"TBS"`。

- [ ] **Step 5: 编译**

```powershell
idf.py build
```

Expected: `Project build complete`。

- [ ] **Step 6: 提交**

```powershell
git add main/v2/v2_ui.c
git commit -m "feat(ui): expose parameter tree and hide ELRS-only pages for TBS"
```

---

### Task 10: 文档与三套构建矩阵

**Files:**
- Modify: `README.md`
- Modify: `HARDWARE.md`
- Modify: `UI.md`
- Modify: `CRSF2.md`
- Modify: `.gitignore`

- [ ] **Step 1: 文档**

- `README.md`（英文与中文两段）：功能列表加“自动识别 ExpressLRS / TBS Crossfire 高频头”；构建段加 `idf.py menuconfig` → `ELRS Helper → Supported TX module families`（默认 Both），以及 `sdkconfig.elrs.defaults` / `sdkconfig.tbs.defaults` 的用法。
- `HARDWARE.md`：CRSF 单线一节说明模块侧默认 3.75 Mbaud 反相是 ELRS，TBS 为 400 kbaud 8N1，极性自动探测；候选表位置 `main/module_link.c`。
- `UI.md`：设置首页长按 UP 进入参数树；UP 短按仍是 PROFILE（TBS 无效）；TBS 下 CENTER 进参数树、DOWN 与 PROFILE 不可用。
- `CRSF2.md`：第 7 节补模块侧候选表、锁定规则与家族屏蔽列表。
- `.gitignore`：追加 `tbs-agent-102-etx/`（只作参考的 TBS Agent Lite 包，不提交）。

- [ ] **Step 2: 三套构建**

```powershell
idf.py -B "$env:TEMP\opencode\elrs-build-elrs" -DSDKCONFIG="$env:TEMP\opencode\elrs-build-elrs\sdkconfig" -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.elrs.defaults" build
idf.py -B "$env:TEMP\opencode\elrs-build-tbs" -DSDKCONFIG="$env:TEMP\opencode\elrs-build-tbs\sdkconfig" -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.tbs.defaults" build
idf.py -B "$env:TEMP\opencode\elrs-build-both" -DSDKCONFIG="$env:TEMP\opencode\elrs-build-both\sdkconfig" build
```

Expected: 三次都 `Project build complete`。

- [ ] **Step 3: 提交**

```powershell
git add README.md HARDWARE.md UI.md CRSF2.md .gitignore
git commit -m "docs: document TBS module support and family build switch"
```

---

### Task 11: 真机验证 T0–T5

**Files:**
- Modify: 本计划文件（末尾追加 `## Validation record`）

**前置:** 板子用 USB-Serial-JTAG 连接，遥控器模块仓可供电；TBS 高频头已确认型号。

- [ ] **Step 1: 烧录默认 Both 固件**

```powershell
idf.py -p COMx flash
```

串口发送 `read` + 回车打开日志。

- [ ] **Step 2: T0 抓 0x29 布局**

插入 TBS 高频头、遥控器开机，记录：
- `link probe: next candidate ...` 序列与 `link locked: baud=... inverted=... family=2`；
- `device info: name="TBS CROSSFIRE TX" fldcnt=N fw=...`。

把 `fldcnt` 与 TBS 自身暴露的参数总数对比。不一致时先停：按实际字节修正 `crsf_parse_device_info()` 的偏移（`name_size = payload_len - 18` 的前提可能不成立），补一个任务后再继续。

- [ ] **Step 3: T1 参数树**

设置模式下长按 UP 进入参数树：确认文件夹、SELECT/FLOAT/STRING 可读；改一个 SELECT 与一个 FLOAT 并回读；执行一个 COMMAND，观察 `command_status` 经 PROGRESS 回到 READY。

- [ ] **Step 4: T2 转发与回传**

确认遥控器仍能控制接收机；PL18 上 RSSI/LQ/电池遥测正常；拔掉 TBS 再插回，日志出现 `link lost: re-probing` 后重新 `link locked`。

- [ ] **Step 5: T3 极性**

若 T0 锁定在 `inverted=1` 的候选，记录之；两种极性都锁定失败则回到候选表排查。

- [ ] **Step 6: T4/T5 变体**

分别烧 `elrs-build-tbs` 与 `elrs-build-elrs` 的产物（或只验证 T5）：TBS-only 不出现 3.75M 候选、日志里无 `0x2D` 参数 0 状态请求与 `0x7A/0x7C` MSP；ELRS-only 不出现 400 k 候选，ELRS 参数树/Model ID/绑定短语不回归。

- [ ] **Step 7: 记录结果**

在本计划末尾追加 `## Validation record`：日期、模块型号/固件、每条日志原文、未通过项。

```powershell
git add docs/superpowers/plans/2027-01-01-tbs-module-support.md
git commit -m "test: record TBS module hardware validation"
```

---

### Task 12: 推送分支并开 PR

- [ ] **Step 1: 最终检查**

```powershell
powershell -File tools/tests/build_tests.ps1
git status --short
```

Expected: `0 failed`；除被忽略的参考包外无未跟踪文件。

- [ ] **Step 2: 推送并开 PR**

```powershell
git push -u origin feature/tbs-support
gh pr create --repo SchrodiL/ExpressLRS-Helper --base main --head feature/tbs-support --title "feat: support TBS Crossfire modules alongside ExpressLRS" --body-file "$env:TEMP\opencode\tbs-pr-body.md"
```

PR 描述必须包含：改动概述、三选一构建开关、主机测试与三套构建结果、Task 11 的 T0–T5 记录、以及仍未验证的项。

若 `origin` 拒绝推送，改用 `fork`：`git push -u fork feature/tbs-support`，并 `gh pr create --head teamblackshade:feature/tbs-support`。

Expected: PR 创建成功，链接回给用户；不合并、不删除分支。
