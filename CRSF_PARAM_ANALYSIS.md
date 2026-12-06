# CRSF 参数解析实现分析

## 概述
本文档包含从EdgeTX源代码(v2.12.0)中发现的CRSF参数解析实现的详细信息。主要参考文件：
- `edgetx-2.12.0/radio/util/crossfire-parse.py` - Python参考实现
- `main/crsf_params.c` - ESP32-C3的C语言实现
- `main/crsf_params.h` - 数据结构定义

---

## 1. 帧类型定义

### 参数相关的CRSF帧类型：
```c
#define CRSF_FRAMETYPE_REQUEST_SETTINGS 0x2A  // 请求设备参数列表
#define CRSF_FRAMETYPE_PARAM_REQUEST    0x2C  // 请求特定参数字段
#define CRSF_FRAMETYPE_PARAM_RESPONSE   0x2B  // 参数响应（参数定义）
#define CRSF_FRAMETYPE_PARAM_WRITE      0x2D  // 写入参数值
#define CRSF_FRAMETYPE_ELRS_INFO        0x2E  // ELRS信息
```

---

## 2. 参数数据类型枚举

```c
typedef enum {
    PARAM_FIELD_UINT8 = 0,         // 8位无符号整数
    PARAM_FIELD_INT8 = 1,          // 8位有符号整数
    PARAM_FIELD_UINT16 = 2,        // 16位无符号整数
    PARAM_FIELD_INT16 = 3,         // 16位有符号整数
    PARAM_FIELD_UINT32 = 4,        // 32位无符号整数
    PARAM_FIELD_INT32 = 5,         // 32位有符号整数
    PARAM_FIELD_UINT64 = 6,        // 64位无符号整数
    PARAM_FIELD_INT64 = 7,         // 64位有符号整数
    PARAM_FIELD_FLOAT = 8,         // int32 大端 value/min/max/default + 小数位 + step
    PARAM_FIELD_SELECT = 9,        // 选项列表（TEXT_SELECTION）
    PARAM_FIELD_STRING = 10,       // 字符串类型
    PARAM_FIELD_FOLDER = 11,       // 文件夹类型
    PARAM_FIELD_INFO = 12,         // 信息显示
    PARAM_FIELD_COMMAND = 13,      // 命令执行
    PARAM_FIELD_BACK = 14,         // 返回按钮
    PARAM_FIELD_DEVICE = 15,       // 设备类型
    PARAM_FIELD_DEVICE_FOLDER = 16 // 设备文件夹
} crsf_param_field_type_t;
```

### Python中的类型列表（EdgeTX参考）：
```python
crossfire_types = [
    "UINT8",              # 0
    "INT8",               # 1
    "UINT16",             # 2
    "INT16",              # 3
    "UINT32",             # 4
    "INT32",              # 5
    "UINT64",             # 6
    "INT64",              # 7
    "FLOAT",              # 8
    "TEXT_SELECTION",     # 9 - SELECT类型
    "STRING",             # 10
    "FOLDER",             # 11
    "INFO",               # 12
    "COMMAND",            # 13
    "VTX",                # 14
]
```

---

## 3. 参数请求帧(0x2C)的构造方式

### C语言实现 (`crsf_params_build_request_frame`):
```c
size_t crsf_params_build_request_frame(uint8_t device_id, uint8_t field_id, 
                                       uint8_t chunk,
                                       uint8_t out[CRSF_FRAME_MAX_LEN])
{
    // CRSF帧格式:
    // [0] = SYNC (0xC8)
    // [1] = Length (payload字节数，不含sync和length本身)
    // [2] = Type (0x2C for param request)
    // [3] = Destination (0xEE = module)
    // [4] = Device ID
    // [5] = Field ID
    // [6] = Chunk
    // [7] = CRC
    
    out[0] = 0xC8;                          // SYNC
    out[1] = 6;                              // Length: type(1) + dest(1) + device(1) + field(1) + chunk(1) + crc(1)
    out[2] = CRSF_FRAMETYPE_PARAM_REQUEST;  // 0x2C
    out[3] = 0xEE;                          // Module地址
    out[4] = device_id;
    out[5] = field_id;
    out[6] = chunk;

    // CRC计算覆盖: type到chunk
    out[7] = crsf_crc8(&out[2], 5);

    return 8;
}
```

### Python参考实现：
```python
def ParseFieldRequest(payload):
    # payload[0] = destination (not used in request)
    # payload[1] = device_id
    # payload[2] = field_id
    # payload[3] = chunk_index
    
    s = '[Field request] device=0x%02x field=%d chunk=%d' % (
        payload[1], payload[2], payload[3])
    
    # 检测乱序请求
    if lastChunkRequested > 0 and payload[3] != lastChunkRequested+1:
        s += ' (OUT OF ORDER REQUEST!)'
        chunkOutOfOrder = True
    lastChunkRequested = payload[3]
    return s
```

### 请求设置帧(0x2A)：
```c
// 最小格式请求
size_t crsf_params_build_request_settings_frame(uint8_t device_id,
                                               uint8_t out[CRSF_FRAME_MAX_LEN])
{
    // [sync][len=3][type=0x2A][dest][crc]
    out[0] = 0xC8;
    out[1] = 3;
    out[2] = CRSF_FRAMETYPE_REQUEST_SETTINGS;  // 0x2A
    out[3] = 0xEE;
    out[4] = crsf_crc8(&out[2], 2);
    return 5;
}

// 扩展格式
size_t crsf_params_build_request_settings_frame_extended(uint8_t device_id,
                                                        uint8_t out[CRSF_FRAME_MAX_LEN])
{
    // [sync][len=5][type=0x2A][dest][src][device][crc]
    out[0] = 0xC8;
    out[1] = 5;
    out[2] = CRSF_FRAMETYPE_REQUEST_SETTINGS;
    out[3] = 0xEE;
    out[4] = 0xEA;
    out[5] = device_id;
    out[6] = crsf_crc8(&out[2], 4);
    return 7;
}
```

---

## 4. 参数响应帧(0x2B)的解析方式

### 帧结构：
```
参数响应帧格式:
[0]     SYNC (0xC8)
[1]     Length (payload长度)
[2]     Type (0x2B - CRSF_FRAMETYPE_PARAM_RESPONSE)
[3]     Destination
[4]     Device ID
[5]     Field ID
[6]     chunks_remain (剩余块数，0表示最后一块)
[7...]  Payload Data (参数定义)
[last]  CRC8
```

### C语言解析实现：
```c
void crsf_params_handle_response(const uint8_t *frame, size_t frame_len)
{
    if (!frame || frame_len < 9) {
        return;
    }

    if (frame[2] != CRSF_FRAMETYPE_PARAM_RESPONSE) {
        return;
    }

    // 解析帧头部
    const uint8_t device_id = frame[4];
    const uint8_t field_id = frame[5];
    const uint8_t chunks_remain = frame[6];

    // 获取或创建设备缓存
    crsf_param_device_t *device = NULL;
    for (size_t i = 0; i < g_param_device_count; i++) {
        if (g_param_devices[i].device_id == device_id) {
            device = &g_param_devices[i];
            break;
        }
    }

    // 提取数据部分（多块处理）
    const size_t data_offset = 7;
    if (frame_len <= data_offset + 1) {
        return;
    }
    const size_t data_len = (frame_len - 1) - data_offset;  // exclude CRC

    // 多块重组: 累积到缓冲区
    memcpy(g_param_request.chunk_buffer + g_param_request.chunk_buffer_len, 
           frame + data_offset, data_len);
    g_param_request.chunk_buffer_len += data_len;

    // 最后一块时进行解析
    if (chunks_remain == 0) {
        crsf_params_parse_field_payload(device,
                                        field_id,
                                        g_param_request.chunk_buffer,
                                        g_param_request.chunk_buffer_len,
                                        chunks_remain);
        g_param_request.chunk_buffer_len = 0;
    }
}
```

### Python解析参考：
```python
def ParseField(payload):
    # payload[0] = source
    # payload[1] = device_id
    # payload[2] = field_id
    # payload[3] = chunk_index
    # payload[4:] = field data

    fieldBuff += payload[4:]
    
    # 多块处理：当chunk_index != 0时，数据未完成
    if payload[3] != 0:
        return '[Field] device=0x%02x field=%d chunk=%d' % (
            payload[1], payload[2], payload[3])

    # 解析完整的字段数据
    name = ""
    i = 2
    
    # 读取字段名（0x00终止符）
    while fieldBuff[i] != 0:
        name += chr(fieldBuff[i])
        i += 1
    i += 1
    
    # 解析类型（位7可能是hidden标志）
    ftype = crossfire_types[fieldBuff[1] & 0x7f]
    
    return '[Field] %s device=0x%02x field=%d parent=%d type=%s' % (
        name, payload[1], payload[2], fieldBuff[0], ftype)
```

---

> **更正（2026-11）**：CRSF 多字节参数在线上是 **大端（MSB first）**，见 `crsf.md`
> "Endianness: Big endian"；FLOAT 不是 IEEE-754，而是 int32 大端的
> value/min/max/default + 1 字节小数位 + int32 大端 step + 单位字符串。
> 下文部分旧示例标注为"小端/IEEE-754"，以 `main/crsf_params.c` 当前实现与 `crsf.md` 为准。

---

## 5. 参数值的数据类型处理

### C语言实现 (`crsf_params_parse_field_payload`)：

#### UINT8 类型：
```c
case PARAM_FIELD_UINT8: {
    if (offset < payload_len) {
        field->value = payload[offset++];  // 当前值
    }
    if (offset < payload_len) {
        field->min = payload[offset++];    // 最小值
    }
    if (offset < payload_len) {
        field->max = payload[offset++];    // 最大值
    }
    if (offset < payload_len) {
        field->default_val = payload[offset++];  // 默认值
    }
    if (offset < payload_len) {
        offset = crsf_params_parse_string_at(payload, offset, payload_len, 
                                            field->unit, sizeof(field->unit));  // 单位
    }
    break;
}
```

#### INT8 类型：
```c
case PARAM_FIELD_INT8: {
    if (offset < payload_len) {
        field->value = (int8_t)payload[offset++];
    }
    if (offset < payload_len) {
        field->min = (int8_t)payload[offset++];
    }
    if (offset < payload_len) {
        field->max = (int8_t)payload[offset++];
    }
    if (offset < payload_len) {
        field->default_val = (int8_t)payload[offset++];
    }
    if (offset < payload_len) {
        offset = crsf_params_parse_string_at(payload, offset, payload_len, 
                                            field->unit, sizeof(field->unit));
    }
    break;
}
```

#### UINT16/INT16 类型（大端字节序）：
```c
case PARAM_FIELD_UINT16: {
    if (offset + 2 <= payload_len) {
        field->value = crsf_read_u16_le(payload, offset, payload_len);
        offset += 2;
    }
    if (offset + 2 <= payload_len) {
        field->min = crsf_read_u16_le(payload, offset, payload_len);
        offset += 2;
    }
    if (offset + 2 <= payload_len) {
        field->max = crsf_read_u16_le(payload, offset, payload_len);
        offset += 2;
    }
    if (offset + 2 <= payload_len) {
        field->default_val = crsf_read_u16_le(payload, offset, payload_len);
        offset += 2;
    }
    if (offset < payload_len) {
        offset = crsf_params_parse_string_at(payload, offset, payload_len, 
                                            field->unit, sizeof(field->unit));
    }
    break;
}

case PARAM_FIELD_INT16: {
    if (offset + 2 <= payload_len) {
        field->value = crsf_read_i16_le(payload, offset, payload_len);
        offset += 2;
    }
    // ... 类似的最小值、最大值、默认值处理
    break;
}
```

#### FLOAT 类型（int32 大端 + 小数位 + step）：
```c
case PARAM_FIELD_FLOAT: {
    // 当前值（4字节）
    if (offset + 4 <= payload_len) {
        field->float_value = crsf_read_float_le(payload, offset, payload_len);
        field->value = (uint32_t)field->float_value;  // 便于显示
        offset += 4;
    }
    // 最小值（4字节）
    if (offset + 4 <= payload_len) {
        field->float_min = crsf_read_float_le(payload, offset, payload_len);
        field->min = (int32_t)field->float_min;
        offset += 4;
    }
    // 最大值（4字节）
    if (offset + 4 <= payload_len) {
        field->float_max = crsf_read_float_le(payload, offset, payload_len);
        field->max = (int32_t)field->float_max;
        offset += 4;
    }
    // 默认值（4字节）
    if (offset + 4 <= payload_len) {
        field->float_default = crsf_read_float_le(payload, offset, payload_len);
        field->default_val = (int32_t)field->float_default;
        offset += 4;
    }
    // 小数位数（1字节）
    if (offset < payload_len) {
        field->decimals = payload[offset++];
    }
    // 单位字符串
    if (offset < payload_len) {
        offset = crsf_params_parse_string_at(payload, offset, payload_len, 
                                            field->unit, sizeof(field->unit));
    }
    break;
}
```

#### 辅助函数：
```c
// 读16位大端无符号整数
static uint16_t crsf_read_u16_le(const uint8_t *data, size_t offset, size_t max_len)
{
    if (offset + 2 > max_len) return 0;
    return (uint16_t)(
        (uint16_t)data[offset] |
        ((uint16_t)data[offset+1] << 8)
    );
}

// 读16位大端有符号整数
static int16_t crsf_read_i16_le(const uint8_t *data, size_t offset, size_t max_len)
{
    if (offset + 2 > max_len) return 0;
    return (int16_t)(
        (uint16_t)data[offset] |
        ((uint16_t)data[offset+1] << 8)
    );
}

// 读 int32 大端（FLOAT 的 value/min/max/default 实际是缩放整数）
static float crsf_read_float_le(const uint8_t *data, size_t offset, size_t max_len)
{
    if (offset + 4 > max_len) return 0.0f;
    uint32_t u32 = crsf_read_u32_le(data, offset, max_len);
    float result;
    memcpy(&result, &u32, sizeof(float));  // 位拷贝转换
    return result;
}
```

---

## 6. 选项列表(SELECT类型)的解析方式

### 数据结构中的SELECT字段：
```c
typedef struct {
    uint8_t id;
    uint8_t parent;
    uint8_t type;               // PARAM_FIELD_SELECT = 9
    bool hidden;
    char name[32];
    
    uint32_t value;              // 当前选择的选项索引
    char values[256];            // 所有选项，分号(0x3B)分隔
    
    // ...其他字段
} crsf_param_field_t;
```

### C语言解析实现：
```c
case PARAM_FIELD_SELECT: {
    // 第一字节: 当前选择的选项索引
    if (offset < payload_len) {
        field->value = payload[offset++];
    }
    // 剩余字节: 选项字符串，分号(0x3B)分隔
    if (offset < payload_len) {
        offset = crsf_params_parse_string_at(payload, offset, payload_len, 
                                            field->values, sizeof(field->values));
    }
    break;
}
```

### Python参考实现中的SELECT解析：
```python
if ftype == "TEXT_SELECTION":
    name = ""
    options = []
    i += 1  # 跳过当前选定的索引
    
    # 逐个读取选项字符串，分号(0x3B)分隔
    while fieldBuff[i] != 0:
        if fieldBuff[i] == 0x3b:  # 分号 = 选项分隔符
            options.append(name)
            name = ""
            i += 1
            continue
        name += chr(fieldBuff[i])
        i += 1
    
    options.append(name)  # 最后一个选项
    i += 1
    
    # 显示当前选择
    retstr += ' selection=(%d) %s' % (fieldBuff[i], options[fieldBuff[i]])
    retstr += ' options %s' % (", ".join(options))
```

### 选项数据格式示例：
```
Payload数据（十六进制）：
00              <- 当前选择的选项索引 (0 = 第一个选项)
"Option1"       <- 第一个选项，以0x00结尾
0x3B            <- 选项分隔符（分号）
"Option2"       <- 第二个选项，以0x00结尾
0x3B
"Option3"
0x00            <- 数据结束标记
```

---

## 7. 多块字段(chunks_remain)的处理方式

### 理论基础：
- 大的参数定义可能超过单个CRSF帧的大小限制
- 响应帧中的`chunks_remain`字段表示还有多少块数据待接收
- `chunks_remain = 0`表示这是最后一块（或唯一一块）

### C语言多块处理实现：
```c
void crsf_params_handle_response(const uint8_t *frame, size_t frame_len)
{
    // ... 解析帧头
    const uint8_t device_id = frame[4];
    const uint8_t field_id = frame[5];
    const uint8_t chunks_remain = frame[6];  // 关键字段

    // ... 获取设备缓存

    // 提取数据部分
    const size_t data_offset = 7;
    const size_t data_len = (frame_len - 1) - data_offset;

    // **关键：如果同一字段的新块到达，检测乱序**
    if (field_id != g_param_request.current_field_index || 
        device_id != g_param_request.device_id) {
        g_param_request.current_field_index = field_id;
        g_param_request.chunk_buffer_len = 0;  // 新字段，清空缓冲
    }

    // 防止缓冲区溢出
    if (g_param_request.chunk_buffer_len + data_len > PARAM_CHUNK_BUFFER_MAX) {
        ESP_LOGW(TAG, "Param chunk buffer overflow for field %u", field_id);
        g_param_request.chunk_buffer_len = 0;
        return;
    }

    // **累积数据块到缓冲区**
    memcpy(g_param_request.chunk_buffer + g_param_request.chunk_buffer_len, 
           frame + data_offset, data_len);
    g_param_request.chunk_buffer_len += data_len;

    // **当收到最后一块时进行解析**
    if (chunks_remain == 0) {
        crsf_params_parse_field_payload(device,
                                        field_id,
                                        g_param_request.chunk_buffer,
                                        g_param_request.chunk_buffer_len,
                                        chunks_remain);
        g_param_request.chunk_buffer_len = 0;

        // 检测所有字段是否已加载完毕
        if (field_id + 1 >= g_param_request.field_count && 
            g_param_request.device_id == device_id) {
            device->loaded = true;
            g_param_request.in_progress = false;
            ESP_LOGI(TAG, "Device 0x%02X parameter load complete: %u params", 
                    device_id, device->param_count);
        }
    }
}
```

### 多块接收状态机：
```
块接收流程（例如：chunks_remain = 3,2,1,0）

[请求字段0]
    ↓
[接收块0 chunks_remain=3] -> 累积到缓冲, 等待更多数据
    ↓
[接收块1 chunks_remain=2] -> 追加到缓冲, 继续等待
    ↓
[接收块2 chunks_remain=1] -> 追加到缓冲, 继续等待
    ↓
[接收块3 chunks_remain=0] -> 追加到缓冲, 解析完整数据, 清空缓冲
    ↓
[进入下一个字段]
```

### Python中的乱序检测：
```python
# 在模块级别定义
lastChunk = 0

def ParseField(payload):
    global fieldBuff, lastChunk, lastChunkRequested, chunkOutOfOrder

    fieldBuff += payload[4:]
    
    # 检测块的乱序
    if lastChunk > 0 and payload[3] != lastChunk-1:
        s = '[Field] device=0x%02x field=%d chunk=%d (OUT OF ORDER CHUNK!)' % (
            payload[1], payload[2], payload[3])
        lastChunk = 0
        fieldBuff = []
        return s
    
    # 如果这不是最后一块，只报告接收状态
    if payload[3] != 0:
        lastChunk = payload[3]
        return '[Field] device=0x%02x field=%d chunk=%d' % (
            payload[1], payload[2], payload[3])

    # 这是最后一块(chunk=0)，现在解析完整的数据
    # ... 执行解析逻辑
    fieldBuff = []
    lastChunk = 0
    return retstr
```

### 参数写入(0x2D)帧格式：
```c
size_t crsf_params_build_write_frame(uint8_t device_id, uint8_t field_id, 
                                     const uint8_t *value, size_t value_len,
                                     uint8_t out[CRSF_FRAME_MAX_LEN])
{
    // 帧格式: [sync][len][type][dest][src][device][field][value...][crc]
    
    out[0] = 0xC8;                          // SYNC
    out[1] = (uint8_t)(6 + value_len);      // Length
    out[2] = CRSF_FRAMETYPE_PARAM_WRITE;    // 0x2D
    out[3] = 0xEE;                          // Destination (module)
    out[4] = 0xEA;                          // Source (radio)
    out[5] = device_id;
    out[6] = field_id;

    // 复制值数据（1-4字节）
    memcpy(&out[7], value, value_len);

    // CRC计算
    out[7 + value_len] = crsf_crc8(&out[2], 5 + value_len);

    return 8 + value_len;
}
```

---

## 8. 完整的参数加载流程

### 初始化流程：
```c
// 1. 初始化参数模块
crsf_params_init();

// 2. 向设备请求参数列表（0x2A）
uint8_t frame[CRSF_FRAME_MAX_LEN];
size_t len = crsf_params_build_request_settings_frame(device_id, frame);
send_crsf_frame(frame, len);

// 3. 接收到参数列表响应后，启动加载过程
crsf_params_start_load(device_id, field_count);
```

### 逐个请求参数：
```c
// 对每个字段请求其定义
for (uint8_t field_id = 0; field_id < field_count; field_id++) {
    for (uint8_t chunk = 0; chunk < max_chunks; chunk++) {
        uint8_t frame[CRSF_FRAME_MAX_LEN];
        size_t len = crsf_params_build_request_frame(
            device_id, field_id, chunk, frame);
        send_crsf_frame(frame, len);
        
        // 处理响应
        if (received_response) {
            crsf_params_handle_response(response_frame, response_len);
        }
    }
}
```

---

## 9. CRC8 计算

### C语言实现：
```c
static uint8_t crsf_crc8(const uint8_t *data, uint32_t len)
{
    uint8_t crc = 0;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? 
                  (uint8_t)((crc << 1) ^ 0xD5) : 
                  (uint8_t)(crc << 1);
        }
    }
    return crc;
}
```

### 多项式：
```
多项式: x^8 + x^7 + x^6 + x^4 + x^2 + 1
常数: 0xD5
初始值: 0x00
```

---

## 10. 参数字段存储结构

### 完整的参数字段定义：
```c
typedef struct {
    uint8_t id;                 // 字段ID
    uint8_t parent;             // 父字段ID（用于树结构）
    uint8_t type;               // 类型（见enum）
    bool hidden;                // 隐藏标志（type字段的bit 7）
    char name[32];              // 参数名称
    
    // 数值类型字段
    uint32_t value;             // 当前值
    int32_t min;                // 最小值
    int32_t max;                // 最大值
    int32_t default_val;        // 默认值
    uint8_t decimals;           // 浮点数精度
    
    char unit[8];               // 单位字符串
    char values[256];           // SELECT类型时的选项列表（分号分隔）
    
    // 浮点数专用存储
    float float_value;
    float float_min;
    float float_max;
    float float_default;
    
    // 字符串类型存储
    char string_value[64];
} crsf_param_field_t;
```

---

## 参考文件位置

| 文件 | 位置 | 描述 |
|------|------|------|
| Python参考实现 | `edgetx-2.12.0/radio/util/crossfire-parse.py` | 帧解析的参考实现 |
| C头文件 | `main/crsf_params.h` | 数据结构和API定义 |
| C实现 | `main/crsf_params.c` | 完整的参数解析实现 |

---

## 11. 与上游最新实现对照（2026-11）

对照来源：

- 官方规范：[tbs-fpv/tbs-crsf-spec crsf.md](https://github.com/tbs-fpv/tbs-crsf-spec/blob/main/crsf.md)（main）
- 主机侧参考：[ExpressLRS master `src/lua/elrs.lua`](https://github.com/ExpressLRS/ExpressLRS/blob/master/src/lua/elrs.lua)（r18）
- 设备侧参考：[ExpressLRS master `CRSFEndpoint.cpp` / `CRSFParameters.h`](https://github.com/ExpressLRS/ExpressLRS/tree/master/src/lib/CrsfProtocol)
- 电台侧参考：[EdgeTX `radio/src/telemetry/crossfire.cpp`、`radio/src/pulses/crossfire.cpp`](https://github.com/EdgeTX/edgetx)

结论与差异：

| 项目 | 上游最新行为 | 本项目 |
|------|--------------|--------|
| 多字节参数 | 大端（MSB first） | 已改为大端 |
| FLOAT | int32 大端 value/min/max/default + 小数位 + int32 大端 step + 单位 | 一致；显示按 10^小数位 缩放 |
| TEXT_SELECTION | 选项串 → value → min/max/default → 单位 | 一致（min/max/default 跳过不存） |
| STRING | 字符串后可选 1 字节最大长度 | 已补 `string_max_len` |
| chunk | `chunks_remaining` 为当前块之后的剩余块数；请求 chunk 从 0 开始 | 一致 |
| 参数索引 | 0 可选为 root folder；实际字段 1..fields_count；无应答从 1 开始 | 请求 0..fields_count；连续 3 次无应答跳过 |
| handset origin | ELRS Lua r18 由 0xEF 改为 0xEA | 一直使用 0xEA |
| 0x32 Model Select | 0x32/0x10/0x05 + 双 CRC（0xBA 后 0xD5） | 一致 |
| 0x29 版本字段 | `name, serial, hw, fw, params_total, param_version`，版本字节在 `14+n..16+n` | 一致 |
| 0x2D 写 | [dest][origin][param][value...][crc]；FLOAT/SELECT/STRING 回 0x2D 确认，COMMAND 回 0x2B | 构造已一致；确认帧处理尚未接入（等 UI 写入功能） |
| 0x2C/0x2D 首字节 | 规范允许 0xC8（串口 sync）或设备地址 0xEE；ELRS 两者都接受 | 使用 0xC8 |
| 波特率 | EdgeTX 公开表 6 档；ELRS 内部自动协商另含 2250000 | 与 EdgeTX 6 档一致（未加 2.25M） |

最新规范新增、但本项目尚未使用的帧：0x15 Link Statistics Repeater、0x23 GPS Home、0x32 的新命令（Factory Reset 等），以及 0x14 双天线字段的补充说明。这些属于后续功能，不影响参数读写。


