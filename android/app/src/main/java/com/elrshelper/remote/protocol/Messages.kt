package com.elrshelper.remote.protocol

/** Decoded PONG (0x81) payload. */
data class Pong(
    val protocolVersion: Int,
    val fwMajor: Int,
    val fwMinor: Int,
    val fwPatch: Int,
    val capabilities: Int,
    val mode: Int
) {
    val fwVersion: String get() = "$fwMajor.$fwMinor.$fwPatch"
    val isConfigMode: Boolean get() = mode == 1
    val supportsTelemetry: Boolean get() = (capabilities and Capabilities.TELEMETRY) != 0
    val supportsParamRead: Boolean get() = (capabilities and Capabilities.PARAM_READ) != 0
    val supportsParamWrite: Boolean get() = (capabilities and Capabilities.PARAM_WRITE) != 0
    val supportsConfigMode: Boolean get() = (capabilities and Capabilities.CONFIG_MODE) != 0
    val supportsReloadParams: Boolean get() = (capabilities and Capabilities.RELOAD_PARAMS) != 0
    val supportsFcModes: Boolean get() = (capabilities and Capabilities.FC_MODES) != 0
    val supportsLargeChunks: Boolean get() = (capabilities and Capabilities.LARGE_CHUNKS) != 0
    val supportsModelIdWrite: Boolean get() = (capabilities and Capabilities.MODEL_ID_WRITE) != 0
    val supportsProfiles: Boolean get() = (capabilities and Capabilities.PROFILES) != 0
    val supportsPairing: Boolean get() = (capabilities and Capabilities.PAIRING) != 0
    val supportsManagement: Boolean get() = (capabilities and Capabilities.MANAGE) != 0
}

object PongCodec {
    const val PAYLOAD_SIZE = 7

    fun decode(payload: ByteArray): Pong? {
        if (payload.size < PAYLOAD_SIZE) return null
        return Pong(
            protocolVersion = Le.u8(payload, 0),
            fwMajor = Le.u8(payload, 1),
            fwMinor = Le.u8(payload, 2),
            fwPatch = Le.u8(payload, 3),
            capabilities = Le.u16(payload, 4),
            mode = Le.u8(payload, 6)
        )
    }
}

/** Decoded STATUS (0x82) payload. */
data class StatusInfo(
    val mode: Int,
    val flags: Int,
    val paramCount: Int,
    val deviceId: Int,
    val paramsRevision: Long,
    val uptimeMs: Long,
    val moduleFwMajor: Int,
    val moduleFwMinor: Int,
    val moduleFwPatch: Int,
    val moduleName: String,
    val statusMessage: String
) {
    val isConfigMode: Boolean get() = mode == 1
    val moduleConnected: Boolean get() = (flags and 0x01) != 0
    val deviceInfoReady: Boolean get() = (flags and 0x02) != 0
    val paramsLoaded: Boolean get() = (flags and 0x04) != 0
    val elrsValid: Boolean get() = (flags and 0x08) != 0
    val elrsConnected: Boolean get() = (flags and 0x10) != 0
    val elrsArmed: Boolean get() = (flags and 0x20) != 0
    val modelMismatch: Boolean get() = (flags and 0x40) != 0
    val bleOwnsConfig: Boolean get() = (flags and 0x80) != 0
    val moduleFwVersion: String get() = "$moduleFwMajor.$moduleFwMinor.$moduleFwPatch"
}

object StatusCodec {
    /** Parse a STATUS payload. Returns null for truncated payloads or bad length fields. */
    fun decode(payload: ByteArray): StatusInfo? {
        // Fixed part is 16 bytes, then L1 + name + L2 + message.
        if (payload.size < 17) return null
        val nameLen = Le.u8(payload, 15)
        if (nameLen > 31) return null
        if (payload.size < 17 + nameLen) return null
        val msgLen = Le.u8(payload, 16 + nameLen)
        if (msgLen > 23) return null
        if (payload.size != 17 + nameLen + msgLen) return null
        return StatusInfo(
            mode = Le.u8(payload, 0),
            flags = Le.u8(payload, 1),
            paramCount = Le.u8(payload, 2),
            deviceId = Le.u8(payload, 3),
            paramsRevision = Le.u32(payload, 4),
            uptimeMs = Le.u32(payload, 8),
            moduleFwMajor = Le.u8(payload, 12),
            moduleFwMinor = Le.u8(payload, 13),
            moduleFwPatch = Le.u8(payload, 14),
            moduleName = String(payload, 16, nameLen, Charsets.UTF_8),
            statusMessage = String(payload, 17 + nameLen, msgLen, Charsets.UTF_8)
        )
    }
}

enum class EnterConfigStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), BUSY(2), NO_MODULE(3), FAILED(4);

    companion object {
        fun fromCode(code: Int): EnterConfigStatus? = entries.firstOrNull { it.code == code }
    }
}

enum class ExitConfigStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_OWNER(2), FAILED(3);

    companion object {
        fun fromCode(code: Int): ExitConfigStatus? = entries.firstOrNull { it.code == code }
    }
}

/** PARAM_RESP non-zero status codes (status 0 is handled by [ParamResponseCodec]). */
enum class ParamStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_CONFIG(2), NOT_LOADED(3), NOT_FOUND(4), BAD_ARGS(5);

    companion object {
        fun fromCode(code: Int): ParamStatus? = entries.firstOrNull { it.code == code }
    }
}

enum class WriteStatus(val code: Int) {
    QUEUED(0), AUTH_REQUIRED(1), NOT_CONFIG(2), NOT_LOADED(3), NOT_FOUND(4),
    BAD_VALUE(5), TX_QUEUE_FULL(6), BAD_ARGS(7);

    companion object {
        fun fromCode(code: Int): WriteStatus? = entries.firstOrNull { it.code == code }
    }
}

enum class ReloadStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_CONFIG(2), FAILED(3);

    companion object {
        fun fromCode(code: Int): ReloadStatus? = entries.firstOrNull { it.code == code }
    }
}

/** ELRS binding/UID responses (0xA3/0xA4); ELRS 4.1+ only. */
enum class BindingStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_CONFIG(2), BAD_ARGS(3), QUEUE_FULL(4);

    companion object {
        fun fromCode(code: Int): BindingStatus? = entries.firstOrNull { it.code == code }
    }
}

data class BindingUidInfo(val uidValid: Boolean, val uidHex: String)

object BindingCodec {
    const val MAX_PHRASE_BYTES = 16

    /** UTF-8 bytes of a binding phrase; empty clears the binding. */
    fun encodePhrase(phrase: String): ByteArray {
        val bytes = phrase.toByteArray(Charsets.UTF_8)
        require(bytes.size <= MAX_PHRASE_BYTES) { "绑定短语最多 $MAX_PHRASE_BYTES 字节（UTF-8）" }
        return bytes
    }

    fun parsePhraseStatus(payload: ByteArray): BindingStatus? =
        StatusByteCodec.firstByte(payload)?.let { BindingStatus.fromCode(it) }

    fun parseUidResponse(payload: ByteArray): Pair<BindingStatus, BindingUidInfo?>? {
        if (payload.size != 8) return null
        val status = BindingStatus.fromCode(Le.u8(payload, 0)) ?: return null
        if (status != BindingStatus.OK) return status to null
        val hex = (2..7).joinToString("") { String.format("%02X", Le.u8(payload, it)) }
        return status to BindingUidInfo(Le.u8(payload, 1) != 0, hex)
    }
}

/** Model ID select response (0xA5); ELRS Model Match uses IDs 0..63. */
enum class ModelIdStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_CONFIG(2), BAD_ARGS(3), FAILED(4);

    companion object {
        fun fromCode(code: Int): ModelIdStatus? = entries.firstOrNull { it.code == code }
    }
}

object ModelIdCodec {
    const val MAX_MODEL_ID = 63

    fun encodeModelId(value: Int): ByteArray {
        require(value in 0..MAX_MODEL_ID) { "Model ID 必须在 0–$MAX_MODEL_ID 之间" }
        return byteArrayOf(value.toByte())
    }

    fun parseSetStatus(payload: ByteArray): ModelIdStatus? =
        StatusByteCodec.firstByte(payload)?.let { ModelIdStatus.fromCode(it) }
}

/** Single-status-byte response decoders shared by CONFIG/WRITE/RELOAD responses. */
object StatusByteCodec {
    fun firstByte(payload: ByteArray): Int? = if (payload.isEmpty()) null else Le.u8(payload, 0)

    fun enterConfig(payload: ByteArray): EnterConfigStatus? =
        firstByte(payload)?.let { EnterConfigStatus.fromCode(it) }
    fun exitConfig(payload: ByteArray): ExitConfigStatus? =
        firstByte(payload)?.let { ExitConfigStatus.fromCode(it) }
    fun write(payload: ByteArray): WriteStatus? = firstByte(payload)?.let { WriteStatus.fromCode(it) }
    fun reload(payload: ByteArray): ReloadStatus? = firstByte(payload)?.let { ReloadStatus.fromCode(it) }
}

/** Request payload builders. */
object RequestPayloads {
    /** Pairing confirmation/cancel payload: session id u32 LE. */
    fun pairSession(session: Long): ByteArray {
        require(session in 0L..0xFFFFFFFFL) { "session out of range: $session" }
        val out = ByteArray(4)
        Le.putU32(out, 0, session)
        return out
    }

    /** Saved-phone token payload: exactly 16 bytes. */
    fun pairToken(token: ByteArray): ByteArray {
        require(token.size == ProtocolConstants.PAIR_TOKEN_LEN) { "token must be 16 bytes" }
        return token.copyOf()
    }

    /** PAIR_REQUEST payload: [len u8][UTF-8 client label], 1..24 bytes. */
    fun pairRequest(clientName: String): ByteArray {
        val bytes = clientName.trim().toByteArray(Charsets.UTF_8)
        require(bytes.size in 1..ProtocolConstants.MANAGE_NAME_MAX_BYTES) {
            "client name must be 1..${ProtocolConstants.MANAGE_NAME_MAX_BYTES} bytes"
        }
        return ByteArray(1 + bytes.size).also {
            it[0] = bytes.size.toByte()
            bytes.copyInto(it, 1)
        }
    }

    /** DELETE_PAIR payload: u32 LE token fingerprint. */
    fun deletePair(id: Long): ByteArray {
        require(id in 0L..0xFFFFFFFFL) { "id out of range: $id" }
        val out = ByteArray(4)
        Le.putU32(out, 0, id)
        return out
    }

    /** SET_BLE_NAME payload: UTF-8 name bytes (1..24). */
    fun bleName(name: String): ByteArray {
        val bytes = name.toByteArray(Charsets.UTF_8)
        require(bytes.size in 1..ProtocolConstants.MANAGE_NAME_MAX_BYTES) {
            "name must be 1..${ProtocolConstants.MANAGE_NAME_MAX_BYTES} bytes"
        }
        return bytes
    }

    fun getParam(deviceId: Int, fieldId: Int): ByteArray = ParamCodec.getParamPayload(deviceId, fieldId)

    fun writeParam(deviceId: Int, fieldId: Int, valueBytes: ByteArray): ByteArray =
        ParamCodec.writeParamPayload(deviceId, fieldId, valueBytes)

    val EMPTY: ByteArray = ByteArray(0)
}
