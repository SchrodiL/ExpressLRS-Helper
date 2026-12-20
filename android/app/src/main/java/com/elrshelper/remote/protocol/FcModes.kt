package com.elrshelper.remote.protocol

/** Status byte shared by FC fetch responses (opcodes 0xB0..0xB2). */
enum class FcStatus(val code: Int) {
    OK(0),
    AUTH_REQUIRED(1),
    BAD_ARGS(2),
    NOT_MONITOR(3),
    NO_MODULE(4),
    NO_LINK(5),
    BUSY(6),
    NOT_READY(7),
    BAD_INDEX(8),
    FAILED(9);

    companion object {
        fun fromCode(code: Int): FcStatus? = entries.firstOrNull { it.code == code }
    }
}

enum class FcFetchState(val code: Int) {
    IDLE(0), RUNNING(1), DONE(2), FAILED(3);

    companion object {
        fun fromCode(code: Int): FcFetchState? = entries.firstOrNull { it.code == code }
    }
}

enum class FcFetchError(val code: Int) {
    NONE(0), TIMEOUT(1), BAD_RESPONSE(2), CANCELLED(3), LINK_LOST(4);

    companion object {
        fun fromCode(code: Int): FcFetchError? = entries.firstOrNull { it.code == code }
    }
}

/** Decoded FC_FETCH_STATUS response (0xB1). */
data class FcFetchInfo(
    val status: FcStatus,
    val state: FcFetchState = FcFetchState.IDLE,
    val error: FcFetchError = FcFetchError.NONE,
    val progress: Int = 0,
    val variant: String = "",
    val fwVersion: String = "",
    val apiVersion: String = "",
    val modeCount: Int = 0,
    val rxMap: String = ""
) {
    val fwMajor: Int get() = fwVersion.substringBefore('.').toIntOrNull() ?: 0
    val fwMinor: Int get() = fwVersion.split('.').getOrNull(1)?.toIntOrNull() ?: 0
    val fwPatch: Int get() = fwVersion.split('.').getOrNull(2)?.toIntOrNull() ?: 0
}

object FcFetchStatusCodec {
    /** Decode a 0xB1 payload. Returns null on malformed/truncated payloads. */
    fun decode(payload: ByteArray): FcFetchInfo? {
        if (payload.isEmpty()) return null
        val status = FcStatus.fromCode(Le.u8(payload, 0)) ?: return null
        if (status != FcStatus.OK) {
            if (payload.size != 1) return null
            return FcFetchInfo(status)
        }
        if (payload.size < 5) return null
        val variantLen = Le.u8(payload, 4)
        if (variantLen > 8) return null
        val fixed = 5 + variantLen
        if (payload.size < fixed + 7) return null
        val rxMapLen = Le.u8(payload, fixed + 6)
        if (rxMapLen > 16) return null
        if (payload.size != fixed + 7 + rxMapLen) return null

        val variant = String(payload, 5, variantLen, Charsets.US_ASCII)
        val fwMajor = Le.u8(payload, fixed)
        val fwMinor = Le.u8(payload, fixed + 1)
        val fwPatch = Le.u8(payload, fixed + 2)
        val apiMajor = Le.u8(payload, fixed + 3)
        val apiMinor = Le.u8(payload, fixed + 4)
        val modeCount = Le.u8(payload, fixed + 5)
        val rxMap = String(payload, fixed + 7, rxMapLen, Charsets.US_ASCII)
        return FcFetchInfo(
            status = status,
            state = FcFetchState.fromCode(Le.u8(payload, 1)) ?: FcFetchState.IDLE,
            error = FcFetchError.fromCode(Le.u8(payload, 2)) ?: FcFetchError.NONE,
            progress = Le.u8(payload, 3).coerceIn(0, 100),
            variant = variant,
            fwVersion = "$fwMajor.$fwMinor.$fwPatch",
            apiVersion = "$apiMajor.$apiMinor",
            modeCount = modeCount,
            rxMap = rxMap
        )
    }
}

/** One FC mode range entry downloaded with FC_GET_MODE (0xB2). */
data class FcModeInfo(
    val index: Int,
    val modeCount: Int,
    val permanentId: Int,
    val auxIndex: Int,
    val startStep: Int,
    val endStep: Int,
    val name: String
) {
    /** CRSF channel number 1..16: AUX1 -> CH5. */
    val channel: Int get() = auxIndex + 5
    val startUs: Int get() = 900 + 25 * startStep
    val endUs: Int get() = 900 + 25 * endStep
    val rangeText: String
        get() = "AUX${auxIndex + 1} (CH$channel) $startUs–$endUs μs"
}

data class FcModeDecodeResult(
    val status: FcStatus,
    val mode: FcModeInfo? = null
)

object FcModeCodec {
    /** Decode a 0xB2 payload. Returns null on malformed payloads. */
    fun decode(payload: ByteArray): FcModeDecodeResult? {
        if (payload.isEmpty()) return null
        val status = FcStatus.fromCode(Le.u8(payload, 0)) ?: return null
        if (status != FcStatus.OK) {
            if (payload.size != 1) return null
            return FcModeDecodeResult(status)
        }
        if (payload.size < 8) return null
        val nameLen = Le.u8(payload, 7)
        if (nameLen > 31 || payload.size != 8 + nameLen) return null
        val name = String(payload, 8, nameLen, Charsets.US_ASCII)
        return FcModeDecodeResult(
            status = status,
            mode = FcModeInfo(
                index = Le.u8(payload, 1),
                modeCount = Le.u8(payload, 2),
                permanentId = Le.u8(payload, 3),
                auxIndex = Le.u8(payload, 4),
                startStep = Le.u8(payload, 5),
                endStep = Le.u8(payload, 6),
                name = name
            )
        )
    }
}

object FcRequests {
    fun getMode(index: Int): ByteArray {
        require(index in 0..255) { "mode index out of range: $index" }
        return byteArrayOf(index.toByte())
    }
}
