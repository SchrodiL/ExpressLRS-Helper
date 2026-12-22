package com.elrshelper.remote.protocol

/**
 * Constants for the ELRS Helper BLE GATT protocol v1 (docs/ble-protocol.md).
 * Pure Kotlin: safe to use from JVM unit tests and from the Android layer.
 */
object ProtocolConstants {
    const val DEVICE_NAME = "ELRS-Helper"

    // Full 128-bit UUIDs; do not rely on Android's 16-bit base-UUID shortcut.
    const val SERVICE_UUID = "e1a50001-6c2f-4b7a-9d3e-1a2b3c4d5e6f"
    const val CHAR_TELEMETRY_UUID = "e1a50002-6c2f-4b7a-9d3e-1a2b3c4d5e6f"
    const val CHAR_COMMAND_UUID = "e1a50003-6c2f-4b7a-9d3e-1a2b3c4d5e6f"
    const val CHAR_RESPONSE_UUID = "e1a50004-6c2f-4b7a-9d3e-1a2b3c4d5e6f"
    const val CCCD_UUID = "00002902-0000-1000-8000-00805f9b34fb"

    const val DEFAULT_DEVICE_ID = 0xEE
    const val PAIR_TOKEN_LEN = 16
    const val PAIR_MAX_PEERS = 8
    const val MANAGE_NAME_MAX_BYTES = 24

    const val FRAME_VERSION = 1
    const val FRAME_HEADER_SIZE = 5
    const val FRAME_CRC_SIZE = 2
    const val MAX_PAYLOAD_SIZE = 502
    const val MAX_FRAME_SIZE = 512

    const val CHUNK_MARKER = 0xA5
    const val CHUNK_HEADER_SIZE = 4
    const val CHUNK_MAX_DATA = 16 // default chunk payload
    const val CHUNK_MAX_DATA_LARGE = 128 // negotiated large-chunk upper bound
    const val CHUNK_MIN_TOTAL = 4
    const val CHUNK_MAX_TOTAL = CHUNK_HEADER_SIZE + CHUNK_MAX_DATA_LARGE // 132
    const val MAX_CHUNKS = MAX_FRAME_SIZE / CHUNK_MAX_DATA // 32
    const val MAX_MSG_ID = 255

    const val DEFAULT_REQUEST_TIMEOUT_MS = 3000L

    const val TELEMETRY_PAYLOAD_SIZE = 128
    const val MAX_STRING_WIRE_BYTES = 57
    const val COMMAND_CONFIRM_BYTE = 0x04

    const val DEFAULT_MTU = 23
    const val REQUESTED_MTU = 247
}

/** Logical frame opcodes. Responses are request opcode | 0x80. */
object Opcodes {
    const val PING = 0x01
    const val GET_STATUS = 0x02

    const val PAIR_STATE = 0x04
    const val PAIR_REQUEST = 0x05
    const val PAIR_CONFIRM = 0x06
    const val PAIR_CANCEL = 0x07
    const val PAIR_TOKEN_AUTH = 0x08
    const val PAIR_UNPAIR = 0x09
    const val PAIR_CLEAR = 0x0A
    const val GET_THEME = 0x0B
    const val GET_PAIRS = 0x0C
    const val DELETE_PAIR = 0x0D
    const val SET_BLE_NAME = 0x0E

    const val ENTER_CONFIG = 0x10
    const val EXIT_CONFIG = 0x11

    const val GET_PARAM = 0x20
    const val WRITE_PARAM = 0x21
    const val RELOAD_PARAMS = 0x22
    const val GET_UID = 0x23
    const val SET_BIND_PHRASE = 0x24
    const val SET_MODEL_ID = 0x25
    const val GET_PROFILES = 0x26
    const val SAVE_PROFILE = 0x27
    const val APPLY_PROFILE = 0x28
    const val PROFILE_STATUS = 0x29

    const val FC_FETCH_START = 0x30
    const val FC_FETCH_STATUS = 0x31
    const val FC_GET_MODE = 0x32

    const val TELEMETRY = 0xE0

    const val PONG = PING or 0x80
    const val STATUS = GET_STATUS or 0x80
    const val PAIR_STATE_RESP = PAIR_STATE or 0x80
    const val PAIR_REQUEST_RESP = PAIR_REQUEST or 0x80
    const val PAIR_CONFIRM_RESP = PAIR_CONFIRM or 0x80
    const val PAIR_CANCEL_RESP = PAIR_CANCEL or 0x80
    const val PAIR_TOKEN_AUTH_RESP = PAIR_TOKEN_AUTH or 0x80
    const val PAIR_UNPAIR_RESP = PAIR_UNPAIR or 0x80
    const val PAIR_CLEAR_RESP = PAIR_CLEAR or 0x80
    const val GET_THEME_RESP = GET_THEME or 0x80
    const val GET_PAIRS_RESP = GET_PAIRS or 0x80
    const val DELETE_PAIR_RESP = DELETE_PAIR or 0x80
    const val SET_BLE_NAME_RESP = SET_BLE_NAME or 0x80
    const val CONFIG_ENTER_RESP = ENTER_CONFIG or 0x80
    const val CONFIG_EXIT_RESP = EXIT_CONFIG or 0x80
    const val PARAM_RESP = GET_PARAM or 0x80
    const val WRITE_RESP = WRITE_PARAM or 0x80
    const val RELOAD_RESP = RELOAD_PARAMS or 0x80
    const val GET_UID_RESP = GET_UID or 0x80
    const val SET_BIND_PHRASE_RESP = SET_BIND_PHRASE or 0x80
    const val SET_MODEL_ID_RESP = SET_MODEL_ID or 0x80
    const val PROFILES_RESP = GET_PROFILES or 0x80
    const val SAVE_PROFILE_RESP = SAVE_PROFILE or 0x80
    const val APPLY_PROFILE_RESP = APPLY_PROFILE or 0x80
    const val PROFILE_STATUS_RESP = PROFILE_STATUS or 0x80
    const val FC_FETCH_START_RESP = FC_FETCH_START or 0x80
    const val FC_FETCH_STATUS_RESP = FC_FETCH_STATUS or 0x80
    const val FC_GET_MODE_RESP = FC_GET_MODE or 0x80

    fun isResponse(opcode: Int): Boolean = (opcode and 0x80) != 0
    fun responseFor(requestOpcode: Int): Int = requestOpcode or 0x80
}

/** Capability bitmap bits in PONG. */
object Capabilities {
    const val TELEMETRY = 0x01
    const val PARAM_READ = 0x02
    const val PARAM_WRITE = 0x04
    const val CONFIG_MODE = 0x08
    const val RELOAD_PARAMS = 0x10
    const val FC_MODES = 0x20
    const val LARGE_CHUNKS = 0x40
    const val MODEL_ID_WRITE = 0x80
    const val PROFILES = 0x100
    const val PAIRING = 0x200
    const val MANAGE = 0x400
}
