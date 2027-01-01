# ELRS Helper BLE GATT Protocol (v1)

Status: implemented by ESP32-C3 firmware (`main/ble_protocol.c`, `main/ble_app.c`) and
the Android app ([ELRS-Helper-App](https://github.com/SchrodiL/ELRS-Helper-App)). The
protocol is platform neutral so a future native iOS app can implement the same
specification without sharing app code.

## Advertising and GATT layout

Device name: `ELRS-Helper-XXXX` by default, where `XXXX` is a random 4-digit
suffix generated on first boot and persisted in NVS (namespace `ble_cfg`, key
`name`), e.g. `ELRS-Helper-1234`. This distinguishes several modules during a
scan. The name can be changed from the Android connection-management dialog
(see `SET_BLE_NAME`); it is 1..24 printable bytes and becomes visible in
advertising after the current connection disconnects and advertising restarts.
Scanners should match the `ELRS-Helper` name prefix or the service UUID below.
Only one BLE connection is supported at a time.

Service UUID (128-bit, lowercase canonical form):

```
e1a50001-6c2f-4b7a-9d3e-1a2b3c4d5e6f
```

| Characteristic | UUID | Properties | Direction |
|---|---|---|---|
| Command | `e1a50003-6c2f-4b7a-9d3e-1a2b3c4d5e6f` | WRITE, WRITE_NO_RESPONSE | phone -> firmware |
| Response | `e1a50004-6c2f-4b7a-9d3e-1a2b3c4d5e6f` | NOTIFY | firmware -> phone |
| Telemetry | `e1a50002-6c2f-4b7a-9d3e-1a2b3c4d5e6f` | NOTIFY | firmware -> phone |

The phone must enable notifications on both the Response and Telemetry
characteristics (write `0x01 0x00` to their CCCD `0x2902`).
Response frames are sent on the Response characteristic. Telemetry event frames
are sent on the Telemetry characteristic. Responses and telemetry have separate
chunk reassembly state and message-id counters.

All UUIDs use the same 128-bit suffix; use the full UUIDs, do not rely on Android's
base-UUID shortcut.

## Chunk transport

Every ATT write or notification carries **one chunk** with a 4-byte header and
up to `chunk_data_max` payload bytes. Without negotiation `chunk_data_max` is
16 (a 20-byte chunk fits the default 23-byte ATT MTU). After large-chunk
negotiation (see PING, capability bit 6) it may be 16..128, limited by the
negotiated ATT MTU; each connection starts at 16.

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | start marker `0xA5` |
| 1 | 1 | message id (`msg_id`, 1..255, wraps; one id per reassembled frame) |
| 2 | 1 | chunk index, 0-based |
| 3 | 1 | chunk count, 1..32 |
| 4 | 0..128 | chunk payload bytes (default 0..16; negotiated up to 128) |

Rules:

- A frame is split into `chunk_count = ceil(frame_len / chunk_data_max)`
  chunks (`chunk_count` 1..32); the last chunk may be shorter. All chunks of
  one frame use the same `msg_id` and `chunk_count`, with `chunk_index` 0..count-1.
  Chunks of one frame may have variable lengths when large chunks are used.
- The sender must not start a new frame on a characteristic until the current
  frame's chunks have been written/notified on that characteristic. The phone
  may keep multiple logical requests in flight (responses are matched by frame
  `seq`), but transport writes on Command are serialized one frame at a time;
  the firmware likewise sends complete response frames sequentially.
- The receiver supports chunks arriving out of order (including the short last
  chunk arriving first) and reassembles them by chunk index. It assembles a
  frame when chunks `0..count-1` with the same `msg_id`/`count` have arrived;
  if a chunk with a different `msg_id` or `count` arrives, the old partial
  frame is dropped and reassembly restarts at that chunk. Duplicate chunk
  indices are ignored. A single frame is limited to 512 bytes.
- A chunk whose length is not 4..132, or marker != `0xA5`, `msg_id == 0`,
  `count == 0`, `index >= count` or `count > 32` is ignored.
- On the Command characteristic the phone writes with WRITE-with-response and
  waits for the reply on Response. Each logical request has a 3 s timeout
  starting after its last chunk write completes (pipelined requests have
  independent timers). BLE guarantees in-order delivery per connection.

## Frame format

After chunk reassembly the logical frame is:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | version = `0x01` |
| 1 | 1 | opcode |
| 2 | 1 | sequence (`seq`, request id; response echoes it; events use 0) |
| 3 | 2 | payload length, u16 little-endian |
| 5 | N | payload bytes |
| 5+N | 2 | CRC-16/CCITT-FALSE (poly `0x1021`, init `0xFFFF`, no reflection, xorout `0x0000`) over bytes `0..5+N-1`, u16 little-endian |

Total frame length is `7 + N` (5-byte header + N payload + 2 CRC bytes); payload length N <= 502. A frame with a bad
version, length mismatch or CRC mismatch is discarded (no response).

Multi-byte integers in this protocol are **little-endian unless explicitly
marked BE**. CRSF parameter wire values are the exception (see WRITE_PARAM).

## Authentication, pairing and modes

The connection starts unauthenticated (the Android app calls this read-only
mode): telemetry notifications, `PING`, `GET_STATUS`, `GET_THEME`, the pairing
opcodes, and `GET_PAIRS` work, while `ENTER_CONFIG`, every
configuration/parameter request, `DELETE_PAIR`, and `SET_BLE_NAME` return
`AUTH_REQUIRED`. `PAIR_CLEAR` remains available in read-only mode with its
module physical confirmation prompt.

Firmware reports capability bit 9 (`BLE_CAP_PAIRING`). Pairing uses an
app-layer random code confirmation and persistent per-phone tokens (no NimBLE
SMP bonding is used, so the BLE link itself is not encrypted):

1. The phone sends `PAIR_REQUEST` (`0x05`) with its device label
   (`[len u8][UTF-8 bytes]`, 1..24 printable bytes). The firmware generates a
   random 6-digit code (`0..999999`) and a session id, remembers the label for
   this session, and opens a modal prompt on the module screen showing the same
   code; `CONFIRM` is preselected.
2. The phone shows the code in a static themed dialog and waits; the phone
   does not need a separate confirm click. The user confirms on the module
   (UP/DOWN to select `CONFIRM`/`CANCEL`, CENTER to confirm, LEFT to cancel).
   A 30 s timeout, either side cancelling, or disconnect cancels the session.
   `PAIR_CONFIRM` (`0x06`) remains available for clients that explicitly
   acknowledge from the phone side, but module confirmation alone is sufficient.
3. When the module confirms (or both `APP_CONFIRMED` and `MODULE_CONFIRMED` are
   set for clients that send `PAIR_CONFIRM`), the firmware generates a random
   128-bit token, stores it in NVS (namespace `ble_auth`, key `peers`; up to 8
   phones) together with the phone label from `PAIR_REQUEST`, marks the current
   connection authorised and returns the token with state `PAIRED` and flag
   `TOKEN_VALID`.
4. The phone stores one token per module BLE address. On later connections it
   sends `PAIR_TOKEN_AUTH` (`0x08`) with the saved token and becomes authorised
   without showing a code. This lets one module authorise several phones and
   one phone pair with several modules. Clearing or reflashing the module makes
   the old token fail with `BAD_TOKEN`.

The module's pairing and clear-authorisation prompts use the active theme
editor theme (colours, classic/ELRS style and animation speed/easing) with the
same centre-ripple transition and sliding CONFIRM/CANCEL preselection frame as
the Android dialog. `GET_THEME` (`0x0B`) lets the app match its dialogs to that
theme.

Unpairing (`PAIR_UNPAIR`, `0x09`) removes the stored token used by the current
connection and returns it to read-only; it exits CONFIG if owned. A read-only
(unauthenticated) connection has no token to remove, so `PAIR_UNPAIR` is a
no-op (the Android `取消配对` button is also disabled in read-only mode).
Clearing all module authorisations (`PAIR_CLEAR`, `0x0A`) requires a separate
physical confirmation on the module screen; if no phones are authorised it
completes immediately with `CLEAR_DONE`.

Modes reported by the firmware:

- `0` = MONITOR: normal bridge/forwarding mode (RC forwarding active).
- `1` = CONFIG: helper-owned CRSF configuration session
  (`v2_bridge_set_settings_mode`) for parameter reads/writes, UID/bind phrase,
  model ID and RX Model ID lookup. RC forwarding and module telemetry stay
  active throughout; helper-origin frames are injected into free gaps of the
  module UART scheduler. Entering requires AUTH and explicit `ENTER_CONFIG`.
  Only one owner is supported: if the physical UI is in its own settings/CONFIG
  session or while the OTA Wi-Fi page/hotspot is active, `ENTER_CONFIG` returns
  `BUSY`. While BLE owns config mode the physical UI must not enter its own
  settings/OTA; the UI shows a toast and ignores the long-press/OTA gesture.
- If the BLE connection drops while BLE owns CONFIG, or no authenticated control
  request arrives for 60 seconds, the firmware automatically exits CONFIG; RC
  forwarding has not been interrupted either way. The app should send `PING` or
  `GET_STATUS` at least every 2 s while connected in CONFIG to keep ownership
  alive.

## Opcodes

Responses have opcode `request_opcode | 0x80` and echo the request `seq`.

### 0x01 PING -> 0x81 PONG

Request payload empty (query), or 1 byte (large-chunk negotiation, see below).
Response payload:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | protocol version = 1 |
| 1 | 1 | helper firmware major |
| 2 | 1 | helper firmware minor |
| 3 | 1 | helper firmware patch |
| 4 | 2 | capabilities bitmap (see below), u16 LE |
| 6 | 1 | current mode (0 monitor, 1 config) |

Capabilities: bit0 telemetry notify, bit1 parameter read, bit2 parameter write,
bit3 config mode request, bit4 reload parameters, bit5 FC mode fetch
(`0x30..0x32`), bit6 large chunk transport (`0x40`), bit7 model ID write
(`0x80`, `SET_MODEL_ID`), bit8 parameter profile slots (`0x100`,
`GET_PROFILES`/`SAVE_PROFILE`/`APPLY_PROFILE`/`PROFILE_STATUS`), bit9 pairing
and persistent tokens (`0x200`, opcodes `0x04..0x0B`), bit10 connection
management (`0x400`, opcodes `0x0C..0x0E`: authorized-device list, single
delete, BLE rename). `BLE_CAP_ALL` is `0x07FF` for this firmware revision.

**Large-chunk negotiation:** after a PONG reports capability bit 6, the phone
may send `PING` with a 1-byte payload holding the desired `chunk_data_max` N
(`16..128`). The firmware accepts the request only when
`N <= ATT_MTU - 7` (so the 4-byte chunk header plus N data bytes fits in an ATT
write/notification payload: packet length minus the 3-byte ATT header), then
uses N for subsequent response and telemetry chunks and replies with PONG. It
replies with PONG once and applies the new size immediately. No PONG is sent when the
payload length is neither 0 nor 1, or when a 1-byte payload is outside
`16..128` or exceeds `ATT_MTU - 7`; the phone keeps the 16-byte default on
failure. Negotiation is per connection and resets to 16 on connect or
disconnect. An empty-payload PING always returns PONG and leaves the chunk size
unchanged.

### 0x02 GET_STATUS -> 0x82 STATUS

Request empty. Response payload:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | mode (0 monitor, 1 config) |
| 1 | 1 | flags: bit0 module connected, bit1 device info ready, bit2 params loaded, bit3 ELRS valid, bit4 ELRS connected, bit5 ELRS armed, bit6 ELRS model mismatch, bit7 BLE owns config |
| 2 | 1 | parameter count (0..64) |
| 3 | 1 | module CRSF device id (`0xEE`) |
| 4 | 4 | parameter cache revision, u32 LE |
| 8 | 4 | uptime ms, u32 LE |
| 12 | 1 | module FW major |
| 13 | 1 | module FW minor |
| 14 | 1 | module FW patch |
| 15 | 1 | module name length `L1` (0..31) |
| 16 | L1 | module name UTF-8 |
| 16+L1 | 1 | ELRS status message length `L2` (0..23) |
| 17+L1 | L2 | ELRS status message UTF-8 |

### 0x04..0x0A Pairing and persistent authorisation

All responses `0x84..0x8A` carry the same 28-byte pair payload
(`ble_pair_payload_t`):

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status (`BLE_PAIR_*`, see below) |
| 1 | 1 | state (`BLE_PAIR_STATE_*`, see below) |
| 2 | 1 | flags: bit0 AUTHORIZED, bit1 APP_CONFIRMED, bit2 MODULE_CONFIRMED, bit3 TOKEN_VALID |
| 3 | 1 | `authorized_count`: phones stored on the module (`0..8`) |
| 4 | 4 | session id, u32 LE (0 when no session) |
| 8 | 4 | six-digit pairing code, u32 LE (`0..999999`; 0 for clear / none) |
| 12 | 16 | token bytes, valid only when TOKEN_VALID is set |

Status codes: 0 `OK`, 1 `BAD_TOKEN`, 2 `BUSY`, 3 `FULL`, 4 `BAD_ARGS`,
5 `NO_SESSION`. States: 0 `IDLE`, 1 `WAIT`, 2 `PAIRED`, 3 `CANCELLED`,
4 `TIMEOUT`, 5 `CLEAR_WAIT`, 6 `CLEAR_DONE`, 7 `FULL`. Decoders reject a
payload whose status/state/count/code is out of range, or whose length is not
28 bytes.

| Opcode | Request payload | Response opcode | Behaviour |
|---|---|---|---|
| `0x04 PAIR_STATE` | empty | `0x84 PAIR_STATE_RESP` | Returns the current pair payload. Non-empty request -> `BAD_ARGS`. Used to poll pairing/clear state. |
| `0x05 PAIR_REQUEST` | `[name_len u8][UTF-8 client label]` | `0x85 PAIR_REQUEST_RESP` | Starts a pairing session: generates session/code, stores the client label (1..24 printable bytes, no `0x00..0x1F`/`0x7F`), shows the module prompt, returns `OK` with state `WAIT` and the code. `FULL` + state `FULL` when 8 phones are already authorised. `BUSY` when already authorised, another pairing/clear session is active, or the module prompt cannot be shown. Empty or malformed label -> `BAD_ARGS`. |
| `0x06 PAIR_CONFIRM` | u32 LE session (4 bytes) | `0x86 PAIR_CONFIRM_RESP` | Optional phone-side confirmation: marks `APP_CONFIRMED` for the matching active pairing session. Module confirmation alone already finalises pairing; this opcode is not required by the Android app. Reply is `OK` with current payload (`WAIT` while waiting for the module, or `PAIRED`/`TOKEN_VALID` once module confirm has completed); repeated confirm for an already `PAIRED` session is idempotent; wrong session -> `NO_SESSION`; wrong length -> `BAD_ARGS`. |
| `0x07 PAIR_CANCEL` | u32 LE session (4 bytes) | `0x87 PAIR_CANCEL_RESP` | Cancels the matching active pairing/clear session, closes the module prompt and sets state `CANCELLED` (code cleared). Idempotent for an already `CANCELLED`/`TIMEOUT`/`CLEAR_DONE` session; unknown session -> `NO_SESSION`; wrong length -> `BAD_ARGS`. |
| `0x08 PAIR_TOKEN_AUTH` | 16-byte token | `0x88 PAIR_TOKEN_AUTH_RESP` | If the token matches a stored phone token, authorises the connection (`AUTHORIZED`, state `IDLE`, session cleared) and returns `OK`. Already authorised -> `OK`. Unknown token -> `BAD_TOKEN`. Wrong length -> `BAD_ARGS`. |
| `0x09 PAIR_UNPAIR` | empty | `0x89 PAIR_UNPAIR_RESP` | Removes the stored token associated with the current connection and clears its authorisation, exits CONFIG if owned, resets pair state to `IDLE`, returns `OK` with updated `authorized_count`. No-op (`OK`) when the connection is unauthenticated/read-only (read-only mode cannot unpair). Non-empty -> `BAD_ARGS`. |
| `0x0A PAIR_CLEAR` | empty | `0x8A PAIR_CLEAR_RESP` | Clears all authorised phones. If `authorized_count == 0`, returns `OK` + state `CLEAR_DONE` immediately without a prompt. Otherwise opens the module physical confirmation prompt and returns `OK` + state `CLEAR_WAIT` with session/code 0; poll `PAIR_STATE`. On module confirm all tokens are deleted (and CONFIG exits if owned), state `CLEAR_DONE`; on module cancel `CANCELLED`; timeout `TIMEOUT`. `BUSY` if another prompt/session is active or the prompt cannot be shown; non-empty -> `BAD_ARGS`. |

The module prompt is modal (`CONFIRM` preselected; UP/DOWN switch, CENTER
confirms, LEFT/back cancels). Pairing and clear sessions time out after 30 s
(`TIMEOUT`). The 8-token store is persisted as NVS blob `peers` in namespace
`ble_auth` (328 bytes: magic `0x41555448`, count, 3 reserved bytes, 8 x 16-byte
tokens, then 8 x 24-byte client labels).

### 0x0C..0x0E Connection management

Advertised by capability bit 10 (`BLE_CAP_MANAGE`). Status byte
(`BLE_MANAGE_*`) is shared by `0x8C..0x8E`: 0 `OK`, 1 `AUTH_REQUIRED`,
2 `BAD_ARGS`, 3 `NOT_FOUND`, 4 `FAILED`.

**0x0C GET_PAIRS -> 0x8C GET_PAIRS_RESP**

Request payload empty (non-empty returns a response with status `BAD_ARGS`).
Does not require authorisation so read-only connections can display the list.
Response payload:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status (`OK` or `BAD_ARGS`) |
| 1 | 1 | `count` of stored devices (`0..8`; still filled on errors) |
| 2 | 1 | `current_index` of the device matched by this connection's token, or `0xFF` if the connection is not authorised |
| 3 | 1 | BLE device name length `N` (`0..24`) |
| 4 | N | current module BLE device name UTF-8 |
| ... | ... | `count` entries, each: `[flags u8][id u32 LE][name_len u8][name UTF-8]` |

Each device entry has flags bit0 `CURRENT` (set on at most one entry; it must
match `current_index`) and id = FNV-1a 32-bit fingerprint of the 16-byte token
(`h = 2166136261; h ^= b; h *= 16777619`). Labels are UTF-8 (0..24 bytes; empty
when stored by firmware without a name). Decoders reject out-of-range
status/count/name lengths, trailing/truncated data, and inconsistent
`current_index`/`CURRENT` flags. The id is only a list handle, not a secret.

**0x0D DELETE_PAIR -> 0x8D DELETE_PAIR_RESP**

Requires AUTH. Request payload: `[id u32 LE]` (4 bytes) as returned by
`GET_PAIRS`. Deletes that single stored token (and its label). Response payload
(3 bytes): `[status u8][count u8][flags u8]`; flags bit0 `LOCAL_REMOVED` is set
when the deleted device is the one paired with the current connection—the
firmware then clears the connection's authorisation, exits CONFIG if owned, and
the phone must discard its local token. Unknown id -> `NOT_FOUND` (count still
reported); wrong length -> `BAD_ARGS`; unauthenticated -> `AUTH_REQUIRED`.

**0x0E SET_BLE_NAME -> 0x8E SET_BLE_NAME_RESP**

Requires AUTH. Request payload: raw UTF-8 name, 1..24 bytes, every byte
printable (`>= 0x20` and `!= 0x7F`; no trimming or NUL). Wrong/empty/too-long ->
`BAD_ARGS`. The firmware persists the name to NVS `ble_cfg/name`, updates the
GAP device name immediately, and returns `[status u8][name_len u8][current name
UTF-8]` (`OK` or `FAILED` on NVS error, always including the current name).
Advertising is stopped while connected, so the new name is advertised after the
connection drops and advertising restarts.

### 0x0B GET_THEME -> 0x8B GET_THEME_RESP

Request payload empty (a non-empty request is ignored, no response). Does not
require authorisation. Response payload (16 bytes):

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | background colour, RGB565 u16 LE |
| 2 | 2 | panel colour, RGB565 u16 LE |
| 4 | 2 | accent colour, RGB565 u16 LE |
| 6 | 2 | alert colour, RGB565 u16 LE |
| 8 | 2 | text colour, RGB565 u16 LE |
| 10 | 2 | dim text colour, RGB565 u16 LE |
| 12 | 1 | UI style: 0 classic, 1 ELRS |
| 13 | 1 | animation speed percent (`25..250`) |
| 14 | 1 | animation curve: 0 standard, 1 linear, 2 in, 3 out, 4 in-out |
| 15 | 1 | reserved (0) |

Values mirror the module's active theme-editor theme (presets and custom
themes); the app uses them for the static colours/style of its pairing and
confirmation dialogs (the module prompt itself keeps the themed motion).

### 0x10 ENTER_CONFIG -> 0x90 CONFIG_ENTER_RESP

Requires AUTH. Request payload empty.
Response payload: `[status u8]`: 0 OK, 1 AUTH_REQUIRED, 2 BUSY (physical UI is in
settings mode or OTA Wi-Fi mode), 3 NO_MODULE, 4 FAILED.
On 0 the firmware resets the parameter cache and starts loading the CRSF
parameter tree while RC forwarding and module telemetry continue; helper
frames are interleaved in free gaps of the module bus. The phone polls
`GET_STATUS` until `params_loaded` (bit2) is set before reading parameters.
Each field request uses a short 150 ms timeout (up to 3 attempts) and the
loader retries a partial tree after 150 ms, so a full CRSF load normally
completes in a few hundred milliseconds.

### 0x11 EXIT_CONFIG -> 0x91 CONFIG_EXIT_RESP

Requires AUTH. Request payload empty.
Response payload: `[status u8]`: 0 OK, 1 AUTH_REQUIRED, 2 NOT_OWNER, 3 FAILED.
On 0 the CONFIG session ends and the parameter cache is cleared; RC forwarding
and module telemetry have remained active throughout the session.

### 0x20 GET_PARAM -> 0xA0 PARAM_RESP

Requires AUTH + CONFIG. Request payload: `[device_id u8][field_id u8]`
(device_id normally `0xEE`). Field `0` is the module's unused root folder and is
rejected with status 4 (`NOT_FOUND`); valid descriptors are fields
`1..param_count-1`, where `STATUS.param_count` is the inclusive module field
count plus one (e.g. `param_count == 41` exposes fields `1..40`).

Response payload starts with `[status u8]`; on status 0 it continues with the
field descriptor:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status: 0 OK, 1 AUTH_REQUIRED, 2 NOT_CONFIG, 3 NOT_LOADED, 4 NOT_FOUND, 5 BAD_ARGS |
| 1 | 1 | device_id |
| 2 | 1 | field_id |
| 3 | 1 | parent field id (0 = root) |
| 4 | 1 | CRSF type byte: bits 0..6 type enum (0 uint8, 1 int8, 2 uint16, 3 int16, 4 uint32, 5 int32, 6 uint64, 7 int64, 8 float, 9 select, 10 string, 11 folder, 12 info, 13 command, 14 back, 15 device, 16 device folder), bit7 hidden flag |
| 5 | 1 | decimals |
| 6 | 1 | string max length (`crsf_param_field_t.string_max_len`) |
| 7 | 2 | reserved (0) |
| 9 | 4 | step, i32 LE |
| 13 | 4 | value union `value`, u32 LE (unsigned/raw) |
| 17 | 4 | min, i32 LE |
| 21 | 4 | max, i32 LE |
| 25 | 4 | default value, i32 LE |
| 29 | 4 | float value, f32 LE |
| 33 | 4 | float min, f32 LE |
| 37 | 4 | float max, f32 LE |
| 41 | 4 | float default, f32 LE |
| 45 | 1 | name length `LN` (0..31) |
| 46 | LN | name UTF-8 |
| 46+LN | 1 | unit length `LU` (0..16) |
| 47+LN | LU | unit UTF-8 |
| 47+LN+LU | 2 | text length `LT`, u16 LE (0..320) |
| 49+LN+LU | LT | type-specific text UTF-8: select option string with `;` separators, info text, command info, string value, or empty |

The descriptor fits one protocol frame (max 416 bytes = 49 fixed + 31 name +
16 unit + 320 text, well below 502). Signed numeric values for int8/int16/int32
are obtained by sign-extending the low 8/16/32 bits of `value`; unsigned types
use the low bits as-is. Float fields use the float fields. Select value is the
option index (`value` low byte). Command status is `value` low byte (0 idle/ready,
1 running?, values follow existing firmware).

The `hidden` bit (bit7 of the type byte) is evaluated by the module from the
current parameter values: fields can become hidden or visible again after a
write. The firmware keeps field 0 out of the cache/status count and re-reads
the whole tree after writes (see `WRITE_PARAM`), bumping `params_revision` when
the refresh completes so clients can re-read descriptors and rebuild the list.

### 0x21 WRITE_PARAM -> 0xA1 WRITE_RESP

Requires AUTH + CONFIG. Request payload:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | device_id |
| 1 | 1 | field_id |
| 2 | 2 | value length `VL`, u16 LE (1..57) |
| 4 | VL | value bytes in CRSF wire format |

Value bytes are passed to the existing CRSF parameter write path unchanged:
- UINT8/INT8/SELECT: 1 byte (select option index; command writes `0x04` = confirm
  for COMMAND fields, matching the local UI)
- UINT16/INT16: 2 bytes **big-endian**
- UINT32/INT32: 4 bytes **big-endian**
- FLOAT: 4 bytes **big-endian** signed int32 fixed-point; the wire integer is
  `round(value * 10^decimals)` using the descriptor's `decimals` byte (the
  module divides by the same scale). This matches the CRSF FLOAT format. The
  descriptor's own `float value/min/max/default` fields remain IEEE-754 f32 LE.
- STRING: UTF-8 bytes, may include trailing NUL; max 57 bytes including NUL
Field `0` is rejected with status 4 (`NOT_FOUND`), like `GET_PARAM`.
Response payload: `[status u8]`: 0 QUEUED, 1 AUTH_REQUIRED, 2 NOT_CONFIG,
3 NOT_LOADED, 4 NOT_FOUND, 5 BAD_VALUE, 6 TX_QUEUE_FULL, 7 BAD_ARGS.
On success (QUEUED) the firmware immediately applies the echoed value to its
local cache (the module's later `0x2B` write echo/confirmation overwrites it
when it arrives) and debounces a full CRSF parameter-tree reload for 800 ms
after the last successful write while CONFIG stays active and `params_loaded`
is set. The reload keeps the cache readable and bumps `params_revision` when it
completes, so clients should re-read `GET_PARAM` / poll `params_revision` (and
`GET_STATUS`) to pick up updated values, dependent option lists and hidden
flags. If another write arrives before the deadline, the 800 ms timer restarts.

### 0x22 RELOAD_PARAMS -> 0xA2 RELOAD_RESP

Requires AUTH + CONFIG. Request empty. Response `[status u8]`: 0 OK,
1 AUTH_REQUIRED, 2 NOT_CONFIG, 3 FAILED. The firmware clears/reloads the CRSF
parameter tree (a refresh of an already loaded module keeps the old cache
readable until each field is overwritten); changes appear in `params_revision`
once the reload completes. If a parameter load is already in progress the
request is coalesced into it and still returns `OK` (any pending post-write
refresh stays armed); `FAILED` means the request could not be queued, e.g. the
helper is not in a CONFIG session. Poll `GET_STATUS` / `params_revision`.

### 0x23 GET_UID -> 0xA3 GET_UID_RESP

Requires AUTH + CONFIG. Request payload empty (a non-empty payload is ignored
with no response). Response payload is 8 bytes:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status: 0 OK, 1 AUTH_REQUIRED, 2 NOT_CONFIG |
| 1 | 1 | uid_valid: 1 when bytes 2..7 hold a UID read from the module, 0 otherwise |
| 2 | 6 | module binding UID (all zero when `uid_valid == 0`) |

The UID is the 6-byte value derived from the module's binding phrase (ELRS
4.1+). The firmware reads it over CRSF with an MSP-over-CRSF
`MSP_ELRS_RXTX_CONFIG` (`0x30/0x2D`) request, sub-command `0x00` (UID), and
caches it until the module link resets. If `uid_valid` is 0, the handler
triggers that request; clients poll again after a short delay until the reply
arrives. The phrase itself cannot be read back from the module; the Android app
shows this UID as a small second line under the synthetic `Binding Phrase` row
and starts polling it after the parameter tree has loaded and again after a
phrase write (the module reboots and derives a new UID).

### 0x24 SET_BIND_PHRASE -> 0xA4 SET_BIND_PHRASE_RESP

Requires AUTH + CONFIG. Request payload: binding phrase bytes in UTF-8,
length `0..16` (0 clears the binding phrase). Length > 16 returns `BAD_ARGS`.
The firmware forwards the bytes with an MSP-over-CRSF `MSP_ELRS_RXTX_CONFIG`
`MSP_WRITE` (`0x30/0x2D`) request, sub-command `0x01` (BIND_PHRASE); the module
persists the phrase and schedules a reboot after ~200 ms, so the CRSF link and
CONFIG mode drop briefly and RC re-binds to receivers using the same phrase.
ELRS 4.1+ module firmware is required. Response payload `[status u8]`:

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | Phrase queued to the module (module will reboot) |
| 1 | AUTH_REQUIRED | AUTH first |
| 2 | NOT_CONFIG | CONFIG mode required |
| 3 | BAD_ARGS | Phrase longer than 16 bytes |
| 4 | QUEUE_FULL | Firmware could not queue the MSP frame; retry |

### 0x25 SET_MODEL_ID -> 0xA5 SET_MODEL_ID_RESP

Requires AUTH + CONFIG. Request payload: 1 byte model ID (`0..63`, ELRS Model
Match masks the ID to 6 bits). Other lengths or values > 63 return `BAD_ARGS`.
The firmware validates the ID, persists it in NVS (`helper/model_id`), queues
the CRSF model-select command (extended command `0x32`, sub-command `0x10`,
command `0x05`, followed by the ID and the two CRSF CRCs) and schedules a
parameter-tree refresh after 250 ms so the module's `Model Match` unit
`(ID: NN)` and any per-model parameter changes are picked up through
`params_revision`.

The persisted model ID is also sent to the module by the bridge gap scheduler
at boot, when the module comes alive/resets, whenever the ID changes, and once
after a CONFIG session ends: the 10-byte model-select command is injected in a
quiet gap on the module UART without pausing RC forwarding (the PL18 CRSF2 link
only forwards channel frames, so the module would otherwise keep its
power-on/default model ID).
Response payload `[status u8]`:

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | Model ID accepted, persisted and queued |
| 1 | AUTH_REQUIRED | AUTH first |
| 2 | NOT_CONFIG | CONFIG mode required |
| 3 | BAD_ARGS | Payload not 1 byte or ID > 63 |
| 4 | FAILED | Firmware rejected the ID |

### 0x26 GET_PROFILES -> 0xA6 PROFILES_RESP

Requires AUTH + CONFIG. Request payload empty. The three slots are stored on
the ELRS Helper board in NVS namespace `profiles` (`p0`, `p1`, `p2`) and are
the same slots used by the physical UI's Profiles pages, so slots saved from
either side are visible from the other. A slot stores a name/label-keyed
snapshot of the module's parameters (numeric UINT8/INT8/UINT16/INT16/UINT32/
INT32/FLOAT and SELECT fields; STRING, COMMAND and Model Match/Model ID fields
are not stored) together with the module device name, firmware version and
model ID at save time. FLOAT values are stored as their 4-byte big-endian
fixed-point wire representation.

Response payload starts with `[status u8]`: 0 OK, 1 AUTH_REQUIRED,
2 NOT_CONFIG, 3 BAD_ARGS (non-empty request). On non-zero status the payload is
exactly that one byte. On status 0:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status = 0 |
| 1 | 1 | slot count = 3 |
| 2 | 1 | slot 0 occupied (0/1) |
| 3 | 1 | slot 0 model ID at save time |
| 4 | 1 | slot 0 stored parameter entry count (0..64) |
| 5 | 1 | slot 0 device name length `DL0` (0..23) |
| 6 | DL0 | slot 0 device name UTF-8 |
| ... | ... | slots 1 and 2 in the same `[occupied][model][count][len][name]` layout |

### 0x27 SAVE_PROFILE -> 0xA7 SAVE_PROFILE_RESP

Requires AUTH + CONFIG. Request payload: `[slot u8]` (`0..2`). The firmware
snapshots the currently loaded module parameter cache into the same slot
format used by the physical UI (overwriting any previous contents) and
persists it in NVS. Parameters must be loaded (`STATUS.params_loaded`).
Response payload `[status u8]`:

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | Snapshot written to the slot |
| 1 | AUTH_REQUIRED | AUTH first |
| 2 | NOT_CONFIG | CONFIG mode required |
| 3 | BAD_ARGS | Payload not exactly one byte or slot > 2 |
| 4 | NOT_LOADED | Parameter tree not loaded |
| 5 | EMPTY | No storable numeric/SELECT parameters in the cache |
| 6 | STORAGE_ERROR | NVS write or allocation failed |
| 7 | BUSY | A profile apply is currently running |

### 0x28 APPLY_PROFILE -> 0xA8 APPLY_PROFILE_RESP

Requires AUTH + CONFIG. Request payload: `[slot u8]` (`0..2`). Starts an
asynchronous ordered restore of the slot into the module; poll `PROFILE_STATUS`
until the state is `DONE` or `FAILED`. The firmware resolves fields by name
and SELECT option label (never by field id), restores RF Band -> Packet Rate ->
Link Mode -> Switch Mode -> Antenna Mode first with parameter-tree reloads
between dependent stages, then writes the remaining entries paced over the
module bus. RC forwarding continues throughout. Another apply, save or apply
request while one is running returns `BUSY`; clients should also wait for a
terminal status before issuing `WRITE_PARAM`/`RELOAD_PARAMS`.

Response payload `[status u8]`:

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | Apply queued/started |
| 1 | AUTH_REQUIRED | AUTH first |
| 2 | NOT_CONFIG | CONFIG mode required |
| 3 | BAD_ARGS | Payload not exactly one byte or slot > 2 |
| 4 | NOT_LOADED | Parameter tree not loaded |
| 5 | EMPTY | Slot is empty |
| 6 | BUSY | A parameter load or profile apply is already running |
| 7 | FAILED | Firmware could not queue the apply |

When the apply reaches `DONE` the firmware schedules a full parameter-tree
reload ~800 ms later so the cache, option lists and hidden flags reflect the
applied values; poll `STATUS.params_revision` and re-read `GET_PARAM` as with
`WRITE_PARAM`. A failed or cancelled apply also refreshes the tree so clients
see any partially applied writes.

### 0x29 PROFILE_STATUS -> 0xA9 PROFILE_STATUS_RESP

Requires AUTH + CONFIG. Request payload empty. Response payload starts with
`[status u8]`: 0 OK, 1 AUTH_REQUIRED, 2 NOT_CONFIG, 3 BAD_ARGS (non-empty
request). On non-zero status only that byte is present. On status 0:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status = 0 |
| 1 | 1 | apply state: 0 IDLE, 1 RUNNING, 2 DONE, 3 FAILED |
| 2 | 1 | apply error: 0 NONE, 1 EMPTY, 2 NOT_LOADED, 3 DISCONNECTED, 4 RELOAD_TIMEOUT, 5 APPLY_ERROR, 6 CANCELLED, 7 BUSY |
| 3 | 1 | processed entries (0..total) |
| 4 | 1 | total entries in the slot (0..64) |

The last terminal state is kept until the next apply, config exit or
disconnect; exiting CONFIG cancels a running apply and resets the status.

### 0x30 FC_FETCH_START -> 0xB0 FC_FETCH_START_RESP

Requires AUTH. Request payload empty. The firmware asynchronously reads the
flight controller's channel mode configuration over the CRSF MSP tunnel
(`MSP_FC_VARIANT`, `MSP_API_VERSION`, `MSP_FC_VERSION`, `MSP_RX_MAP`,
`MSP_BOXIDS`, `MSP_BOXNAMES`, `MSP_MODE_RANGES`; on INAV `MSP_BOXIDS` and
`MSP_BOXNAMES` are skipped and names come from the built-in INAV permanent-ID
table) while keeping RC forwarding
active in MONITOR mode. The helper sends CRSF extended `0x7A` frames addressed
to the FC and reassembles `0x7B` replies; FC-origin `0x7B` replies are consumed
by the helper and never forwarded to the radio, including late replies after a
fetch has timed out or finished.

Request is refused when BLE owns CONFIG, the local UI is in settings/OTA mode,
or an OTA page is active. The module must be connected and the ELRS status must
report a receiver link (`elrs.connected`). A running fetch is cancelled if the
bridge enters CONFIG/settings/OTA mode or the module disconnects.

Response payload: `[status u8]`:

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | Fetch started; poll `FC_FETCH_STATUS` |
| 1 | AUTH_REQUIRED | AUTH first |
| 2 | BAD_ARGS | Non-empty payload |
| 3 | NOT_MONITOR | Not in monitor/forwarding mode (or UI/OTA owns the bridge) |
| 4 | NO_MODULE | CRSF module not connected |
| 5 | NO_LINK | ELRS receiver link not connected / ELRS status stale |
| 6 | BUSY | A fetch is already running |
| 7 | NOT_READY | (FC_GET_MODE only) Fetch result not ready |
| 8 | BAD_INDEX | (FC_GET_MODE only) Mode index out of range |
| 9 | FAILED | Firmware was unable to queue the fetch |

The fetched result (status, metadata, modes) stays cached in the firmware until
the next fetch or reboot. The helper retries individual MSP requests (3 attempts
x 4 s timeout per chunk window); at low telemetry ratios a fetch can take from
several seconds to tens of seconds. Firmware `MSP_MODE_RANGES_EXTRA`/linked mode
logic is not fetched; each configured range entry is returned independently.

### 0x31 FC_FETCH_STATUS -> 0xB1 FC_FETCH_STATUS_RESP

Requires AUTH. Request payload empty. Response payload starts with `[status u8]`:
on non-zero status (see table above, e.g. 1 AUTH_REQUIRED) only that byte is
present and length is exactly 1. On status 0:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status = 0 |
| 1 | 1 | fetch state: 0 IDLE, 1 RUNNING, 2 DONE, 3 FAILED |
| 2 | 1 | fetch error: 0 NONE, 1 TIMEOUT, 2 BAD_RESPONSE, 3 CANCELLED, 4 LINK_LOST |
| 3 | 1 | progress 0..100 |
| 4 | 1 | variant length `VL` (0..8) |
| 5 | VL | FC variant ASCII, normally `BTFL` or `INAV` |
| 5+VL | 3 | FC firmware version major, minor, patch |
| 8+VL | 2 | MSP API version major, minor |
| 10+VL | 1 | mode count (`0..40`) |
| 11+VL | 1 | RX channel map length `RL` (0..16) |
| 12+VL | RL | RX map bytes (e.g. ASCII `AETR1234`) |

### 0x32 FC_GET_MODE -> 0xB2 FC_GET_MODE_RESP

Requires AUTH. Request payload: `[index u8]` (0-based mode entry). Response
payload starts with `[status u8]`; non-zero status is one byte. On status 0:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | status = 0 |
| 1 | 1 | mode index |
| 2 | 1 | total mode count |
| 3 | 1 | FC permanent box ID (`MSP_BOXIDS`) |
| 4 | 1 | aux channel index (0 = AUX1 = CRSF CH5) |
| 5 | 1 | start step (25 us steps from 900 us) |
| 6 | 1 | end step (25 us steps from 900 us) |
| 7 | 1 | mode name length `NL` (0..31) |
| 8 | NL | mode name ASCII (from `MSP_BOXNAMES` on BF, the built-in INAV permanent-ID table on INAV, or `MODE <id>` fallback) |

Range semantics match Betaflight/INAV `MSP_MODE_RANGES`: entries with
`start_step >= end_step`, or `aux_index >= 12` (CRSF only carries CH5..CH16),
are filtered out by the firmware. Channel raw values 172..1811 convert to
`us = 988 + (raw - 172) * 1024 / 1639` (Betaflight/INAV `crsfReadRawRC`) and the range is active when
`start_step*25 + 900 <= us < end_step*25 + 900` (start step 0 and end step 48
are always inside the CRSF range). `MSP_BOXNAMES`/`MSP_BOXIDS` responses are
chunk-reassembled and BF 4.5+ box paging (`page` argument byte) is handled.
On INAV the helper skips `MSP_BOXIDS`/`MSP_BOXNAMES` entirely and resolves names
from the INAV permanent box IDs locally, because INAV has no box paging and its
MSP-over-telemetry response buffer (256 bytes union, 255-byte MSPv1 size field)
often cannot hold the full BOXNAMES reply.

### 0xE0 Telemetry event (notify on Telemetry characteristic)

Telemetry event notifications continue at ~5 Hz while BLE owns CONFIG mode
(`mode = 1`); RC forwarding and module telemetry parsing also stay active.
Parameter responses keep priority over telemetry when the BLE link is
congested, and telemetry backs off/retries without stalling configuration.

`seq` is 0; no request. Sent at ~5 Hz while the phone has notifications enabled
on the Telemetry characteristic (also once immediately after subscribing). If
no new data is available, the latest snapshots are sent with validity flags.

Payload (little-endian unless noted):

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | flags: bit0 link valid, bit1 elrs valid, bit2 battery valid, bit3 gps valid, bit4 attitude valid, bit5 flight mode valid, bit6 channels valid, bit7 module connected |
| 1 | 1 | mode (0 monitor, 1 config) |
| 2 | 1 | ELRS status bits: bit0 connected, bit1 armed, bit2 model mismatch |
| 3 | 1 | reserved (0) |
| 4 | 4 | uptime ms, u32 LE |
| 8 | 1 | uplink_rssi1 (positive dBm magnitude; ELRS signed int8 wire value is normalized: raw 0 -> 0, raw >= 128 -> 256-raw, else raw) |
| 9 | 1 | uplink_rssi2 (same magnitude normalization) |
| 10 | 1 | uplink_lq (0..100) |
| 11 | 1 | uplink_snr (i8) |
| 12 | 1 | active_antenna (0/1) |
| 13 | 1 | rf_mode (CRSF RF mode index; ELRS 3.x/4.x enums differ, app maps it with the STATUS module FW major) |
| 14 | 1 | tx_power (CRSF power index) |
| 15 | 1 | downlink_rssi (same magnitude normalization) |
| 16 | 1 | downlink_lq (0..100) |
| 17 | 1 | downlink_snr (i8) |
| 18 | 2 | ELRS pkts_good, u16 LE |
| 20 | 1 | ELRS pkts_bad |
| 21 | 1 | reserved |
| 22 | 24 | ELRS status message, UTF-8, NUL padded |
| 46 | 2 | battery voltage_dv (i16 LE, 0.1 V) |
| 48 | 2 | battery current_da (i16 LE, 0.1 A) |
| 50 | 4 | battery capacity_mah (u32 LE) |
| 54 | 1 | battery remaining_pct (u8) |
| 55 | 1 | battery cell count (u8, 0 = unknown) |
| 56 | 4 | GPS latitude (i32 LE, deg * 1e7) |
| 60 | 4 | GPS longitude (i32 LE, deg * 1e7) |
| 64 | 2 | GPS groundspeed (u16 LE, 0.1 km/h) |
| 66 | 2 | GPS heading (u16 LE, 0.01 deg) |
| 68 | 2 | GPS altitude (u16 LE, m + 1000) |
| 70 | 1 | GPS satellites |
| 71 | 1 | reserved |
| 72 | 2 | attitude pitch (i16 LE, rad * 10000) |
| 74 | 2 | attitude roll (i16 LE, rad * 10000) |
| 76 | 2 | attitude yaw (i16 LE, rad * 10000) |
| 78 | 16 | flight mode text, UTF-8, NUL padded |
| 94 | 2 | channel 1 (u16 LE, CRSF raw 172..1811) |
| ... | ... | channels 2..16, 2 bytes each |
| 124 | 2 | channel 16 |
| 126 | 1 | RX Model ID: 0..254 = receiver `Model Id` parameter, `0xFE` = Off, `0xFF` = unknown/not read yet |
| 127 | 1 | reserved (0) |

Total payload: 128 bytes. `mode`/`elrs_flags` reflect the current state; if the
corresponding valid flag is clear the numeric fields are still present but must
be treated as stale by the app.

`rx_model_id` (byte 126) is the receiver's CRSF parameter `Model Id` string
(`"0".."254"` or `"Off"`), read over the air by the helper only while a
settings/CONFIG session is active (frames are sent in module-bus gaps while RC
forwarding continues): it sends a directed CRSF ping to the RX address `0xEC`,
reads the device-info field count, requests field `fldcnt - 1` (`Model Id` is
registered immediately before `Version`), and retries up to 3 times with a 15 s
refresh period. The last successfully read value is kept across settings/link
transitions so monitor-mode telemetry can report it when ELRS status bit2
(model mismatch) is set; it reads `0xFF` until the first successful read.

## Firmware integration constraints

- BLE only (ESP32-C3 has no Classic BT/A2DP); NimBLE peripheral, one connection.
- Telemetry notifications never stop RC forwarding; CONFIG mode and parameter
  reads/writes also keep RC forwarding and BLE telemetry event notifications
  active by scheduling helper-origin frames (parameter tree, UID/bind, RX Model
  ID, model ID, status/ping) into free gaps of the module UART scheduler.
  Response notifications wait for buffer space ahead of telemetry, which backs
  off temporarily when the BLE link is congested.
- The physical UI and BLE must not both own a CONFIG session; BLE CONFIG is
  refused while the local UI is in settings/CONFIG mode or OTA Wi-Fi mode, and
  local long-press/OTA entry is ignored while BLE owns CONFIG.
- The BLE host and controller are stopped while the helper's OTA Wi-Fi hotspot
  is active to free DRAM for WiFi, so a connected phone is disconnected; BLE
  advertising restarts when the OTA page closes, or after the post-upload reboot.
- Disconnect and 60 s inactivity auto-exit CONFIG; RC forwarding is never paused.
- Pairing/token authorisation is required for CONFIG and all parameter
  operations; an unauthenticated connection is read-only (telemetry, PING,
  STATUS, GET_THEME and pairing opcodes only). Pairing and clear-authorisation
  prompts appear on the physical module screen and require a local button
  confirmation; only one pairing/clear prompt can be active at a time (other
  requests get `BUSY`). Up to 8 phone tokens persist in NVS `ble_auth/peers`.
  BLE link encryption/bonding (e.g. NimBLE SMP) could be layered on later
  without changing this framing.

## Fixed voice pack IDs (phone-side, no TTS)

The app bundles short fixed clips (16 kHz mono 16-bit WAV, same files for future
iOS). Alert rules and cooldowns live in the app; the board only sends telemetry.

| ID | File | Trigger (app default) |
|---|---|---|
| `config_enter` | `raw/config_enter.wav` | CONFIG entered (RC forwarding continues) |
| `config_exit` | `raw/config_exit.wav` | CONFIG exited |
| `module_lost` | `raw/module_lost.wav` | module disconnected / telemetry stale |
| `link_lost` | `raw/link_lost.wav` | ELRS link invalid or uplink_lq == 0 |
| `low_lq` | `raw/low_lq.wav` | uplink_lq below threshold (default 70%) |
| `low_rssi` | `raw/low_rssi.wav` | active antenna RSSI magnitude above threshold (weaker signal) |
| `low_battery` | `raw/low_battery.wav` | batteryValid and per-cell voltage <= 3.7 V (default), suppressed by critical_battery |
| `critical_battery` | `raw/critical_battery.wav` | batteryValid and per-cell voltage <= 3.5 V (default), suppresses low_battery |
| `gps_lost` | `raw/gps_lost.wav` | GPS valid lost after being valid |
| `telemetry_lost` | `raw/telemetry_lost.wav` | no telemetry notify for > 2 s while connected |

Clips are fixed recorded/generated audio; the app never uses Android TTS.
By default every alert uses single-shot repeat (`SINGLE`, 1 playback per
trigger); the threshold dialog can switch to continuous repetition with a
configurable interval (default 10 s).

### FC mode announcement clips

The app also bundles per-mode mode-only and on/off clips in Chinese and English
for the channel-mode feature (49 modes plus generic on/off;
`raw/mode_<zh|en>_<key>.wav` mode name without on/off suffix,
`raw/mode_<zh|en>_<key>_<on|off>.wav`, plus generic
`raw/mode_<zh|en>_<on|off>.wav`; 298 files = 49 x 3 x 2 + 2 x 2). They are
derived offline from the EdgeTX v2.12.3 SD-card sound packs
(`EdgeTX/edgetx-sdcard-sounds`, GPL-2.0; source clips are 16 kHz mono 16-bit
WAV). For most modes the mode-only clip is the base mode clip and the on/off
clips concatenate it with an 80 ms gap and the pack's `on`/`off` clip. ARM uses
`armed`/`disarm` for on/off and `armed` for mode-only; TURTLE uses
`turton`/`turtof` for on/off, with mode-only `SCRIPTS/YAAPU/turtle` (English) /
`crfact` (Chinese). PREARM has no bare clip in the EdgeTX packs, so all three
files use `preact.wav` (“pre-arm active” / “激活预解锁”) for mode-only and on,
and the pack's `off.wav` for off. The 22 additional Betaflight/INAV modes are
`osd_off`, `telemetry`, `beeper`, `blackbox`, `blackbox_erase`, `failsafe`,
`headfree`, `headadj`, `home_reset`, `auto_tune`, `fpv_angle_mix`, `lights`,
`leds_off`, `gps_rescue`, `brake`, `pit_mode`, `loiter`, `servo_autotrim`,
`auto_level_trim`, `stick_commands_disable`, `soaring`, `mission`; they use
direct or concatenated EdgeTX clips, and when the Chinese pack lacks a source
phrase the Chinese file reuses the English sequence. Mode names not in the
catalog (e.g. CAMSTAB, GCS NAV, USER1..4, camera/gimbal controls) still fall
back to the generic on/off clips (and to no audio for the mode-only preset) and
can be remapped by the user. Generators: `tools/audio/build_mode_clips.py` and
`tools/audio/build_fixed_clips.py` in the
[ELRS-Helper-App](https://github.com/SchrodiL/ELRS-Helper-App) repository.

All WAVs under `app/src/main/res/raw/` in that repository (10 fixed alert clips +
298 mode clips = 308 files) are processed offline by `tools/audio/voice_dsp.py`
(`boost_pcm16`): +6 dB gain followed by a 4 ms look-ahead peak limiter with a
0.985 full-scale ceiling (peak sample 32275), so SoundPool plays at its maximum
volume 1.0 without clipping. The unboosted fixed masters remain in
`shared/voice/raw/` of the app repository. The app lets the user choose the voice
language (中文/English), pick each mode's alert modality (语音 / 振动), timing
preset (1x..5x repeat count or 1s..5s duration window) and alert style
(仅模式 / 模式开/关, positioned after the modality and timing selectors)
inline without locking the configuration, drag the orange range bar endpoints or
whole segment (25 µs snap, 900..2100 µs; edits are stored locally and not
written back to the FC, while a new FC read refreshes the ranges and keeps
per-mode alert settings), or use the three quick buttons: “仅模式” / “模式开/关”
batch-set each rule's style and clips without locking per-mode selectors (each
rule's style selector can override it afterwards), and “恢复默认” is a one-shot
button that restores every rule's draggable start/end range to the values read
from the FC (other per-mode settings are untouched).
