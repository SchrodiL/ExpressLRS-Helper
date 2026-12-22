package com.elrshelper.remote.protocol

import java.util.Locale

/** Response status byte for pairing / authorisation opcodes (0x04..0x0A). */
enum class PairStatus(val code: Int) {
    OK(0), BAD_TOKEN(1), BUSY(2), FULL(3), BAD_ARGS(4), NO_SESSION(5);

    companion object {
        fun fromCode(code: Int): PairStatus? = entries.firstOrNull { it.code == code }
    }
}

/** Pairing / clear-authorisation state in a 0x84..0x8A response. */
enum class PairPhase(val code: Int) {
    IDLE(0), WAIT(1), PAIRED(2), CANCELLED(3), TIMEOUT(4),
    CLEAR_WAIT(5), CLEAR_DONE(6), FULL(7);

    companion object {
        fun fromCode(code: Int): PairPhase? = entries.firstOrNull { it.code == code }
    }
}

/** Decoded 28-byte pair state payload shared by all pairing responses. */
data class PairState(
    val status: PairStatus,
    val phase: PairPhase,
    val flags: Int,
    val authorizedCount: Int,
    val session: Long,
    val code: Int,
    val token: ByteArray?
) {
    val authorized: Boolean get() = (flags and FLAG_AUTHORIZED) != 0
    val appConfirmed: Boolean get() = (flags and FLAG_APP_CONFIRMED) != 0
    val moduleConfirmed: Boolean get() = (flags and FLAG_MODULE_CONFIRMED) != 0

    companion object {
        const val FLAG_AUTHORIZED = 0x01
        const val FLAG_APP_CONFIRMED = 0x02
        const val FLAG_MODULE_CONFIRMED = 0x04
        const val FLAG_TOKEN_VALID = 0x08
    }
}

object PairCodec {
    const val PAYLOAD_SIZE = 28
    const val CODE_MAX = 999_999

    fun decode(payload: ByteArray): PairState? {
        if (payload.size != PAYLOAD_SIZE) return null
        val status = PairStatus.fromCode(Le.u8(payload, 0)) ?: return null
        val phase = PairPhase.fromCode(Le.u8(payload, 1)) ?: return null
        val flags = Le.u8(payload, 2)
        val count = Le.u8(payload, 3)
        if (count > ProtocolConstants.PAIR_MAX_PEERS) return null
        val session = Le.u32(payload, 4)
        val code = Le.u32(payload, 8).toInt()
        if (code < 0 || code > CODE_MAX) return null
        val tokenValid = (flags and PairState.FLAG_TOKEN_VALID) != 0
        val token = if (tokenValid) payload.copyOfRange(12, 12 + ProtocolConstants.PAIR_TOKEN_LEN) else null
        return PairState(status, phase, flags, count, session, code, token)
    }

    fun encode(state: PairState): ByteArray {
        require(state.authorizedCount in 0..ProtocolConstants.PAIR_MAX_PEERS)
        require(state.code in 0..CODE_MAX)
        require(state.session in 0L..0xFFFFFFFFL)
        val out = ByteArray(PAYLOAD_SIZE)
        out[0] = state.status.code.toByte()
        out[1] = state.phase.code.toByte()
        out[2] = (state.flags and 0xFF).toByte()
        out[3] = state.authorizedCount.toByte()
        Le.putU32(out, 4, state.session)
        Le.putU32(out, 8, state.code.toLong())
        state.token?.let { token ->
            require(token.size == ProtocolConstants.PAIR_TOKEN_LEN)
            token.copyInto(out, 12, 0, ProtocolConstants.PAIR_TOKEN_LEN)
        }
        return out
    }

    /** Six digits with a space in the middle, matching the module screen. */
    fun formatCode(code: Int): String =
        String.format(Locale.US, "%03d %03d", code / 1000, code % 1000)
}

/** Active module theme reported by GET_THEME (0x8B), colours expanded to ARGB. */
data class ThemeInfo(
    val bg: Int,
    val panel: Int,
    val accent: Int,
    val alert: Int,
    val text: Int,
    val textDim: Int,
    val uiStyle: Int,
    val animSpeed: Int,
    val animCurve: Int
)

object ThemeCodec {
    const val PAYLOAD_SIZE = 16

    fun rgb565ToArgb(c: Int): Int {
        val r5 = (c shr 11) and 0x1F
        val g6 = (c shr 5) and 0x3F
        val b5 = c and 0x1F
        val r = (r5 * 255 + 15) / 31
        val g = (g6 * 255 + 31) / 63
        val b = (b5 * 255 + 15) / 31
        return (0xFF shl 24) or (r shl 16) or (g shl 8) or b
    }

    fun decode(payload: ByteArray): ThemeInfo? {
        if (payload.size != PAYLOAD_SIZE) return null
        val style = Le.u8(payload, 12)
        val speed = Le.u8(payload, 13)
        val curve = Le.u8(payload, 14)
        if (style > 1 || speed < 25 || speed > 250 || curve > 4) return null
        return ThemeInfo(
            bg = rgb565ToArgb(Le.u16(payload, 0)),
            panel = rgb565ToArgb(Le.u16(payload, 2)),
            accent = rgb565ToArgb(Le.u16(payload, 4)),
            alert = rgb565ToArgb(Le.u16(payload, 6)),
            text = rgb565ToArgb(Le.u16(payload, 8)),
            textDim = rgb565ToArgb(Le.u16(payload, 10)),
            uiStyle = style,
            animSpeed = speed,
            animCurve = curve
        )
    }
}

/** Status byte for connection-management responses (0x8C..0x8E). */
enum class ManageStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), BAD_ARGS(2), NOT_FOUND(3), FAILED(4);

    companion object {
        fun fromCode(code: Int): ManageStatus? = entries.firstOrNull { it.code == code }
    }
}

/** One authorised phone remembered by the module. */
data class AuthorizedPeer(
    val id: Long,
    val name: String,
    val current: Boolean
)

/** Decoded GET_PAIRS (0x8C) response. */
data class PairsInfo(
    val status: ManageStatus,
    val count: Int,
    val currentIndex: Int,
    val bleName: String,
    val peers: List<AuthorizedPeer>
)

data class DeletePairResult(
    val status: ManageStatus,
    val count: Int,
    val localRemoved: Boolean
)

data class BleNameResult(
    val status: ManageStatus,
    val name: String
)

/** Codecs for connection management: pairs list, single delete, BLE rename. */
object ManageCodec {
    const val MAX_PEERS = ProtocolConstants.PAIR_MAX_PEERS
    const val MAX_NAME_BYTES = ProtocolConstants.MANAGE_NAME_MAX_BYTES
    const val CURRENT_FLAG = 0x01
    const val LOCAL_REMOVED_FLAG = 0x01

    /** FNV-1a 32-bit fingerprint of a 16-byte pairing token. */
    fun tokenId(token: ByteArray): Long {
        require(token.size == ProtocolConstants.PAIR_TOKEN_LEN) { "token must be 16 bytes" }
        var h = 2166136261L
        for (b in token) {
            h = h xor (b.toLong() and 0xFF)
            h = (h * 16777619L) and 0xFFFFFFFFL
        }
        return h
    }

    fun decodePairs(payload: ByteArray): PairsInfo? {
        if (payload.size < 4) return null
        val status = ManageStatus.fromCode(Le.u8(payload, 0)) ?: return null
        val count = Le.u8(payload, 1)
        if (count > MAX_PEERS) return null
        val currentIndex = Le.u8(payload, 2)
        if (count == 0) {
            if (currentIndex != 0xFF) return null
        } else if (currentIndex != 0xFF && currentIndex >= count) {
            return null
        }
        val bleNameLen = Le.u8(payload, 3)
        if (bleNameLen > MAX_NAME_BYTES) return null
        var off = 4
        if (payload.size < off + bleNameLen) return null
        val bleName = String(payload, off, bleNameLen, Charsets.UTF_8)
        off += bleNameLen
        val peers = ArrayList<AuthorizedPeer>(count)
        var marked = -1
        for (i in 0 until count) {
            if (payload.size < off + 6) return null
            val flags = Le.u8(payload, off)
            if ((flags and CURRENT_FLAG.inv() and 0xFF) != 0) return null
            val id = Le.u32(payload, off + 1)
            val nameLen = Le.u8(payload, off + 5)
            off += 6
            if (nameLen > MAX_NAME_BYTES || payload.size < off + nameLen) return null
            val name = String(payload, off, nameLen, Charsets.UTF_8)
            off += nameLen
            val current = (flags and CURRENT_FLAG) != 0
            if (current) {
                if (marked >= 0) return null
                marked = i
            }
            peers.add(AuthorizedPeer(id = id, name = name, current = current))
        }
        if (off != payload.size) return null
        if (currentIndex == 0xFF) {
            if (marked >= 0) return null
        } else if (marked != currentIndex) {
            return null
        }
        return PairsInfo(status, count, currentIndex, bleName, peers)
    }

    fun decodeDeleteResponse(payload: ByteArray): DeletePairResult? {
        if (payload.size != 3) return null
        val status = ManageStatus.fromCode(Le.u8(payload, 0)) ?: return null
        val count = Le.u8(payload, 1)
        val flags = Le.u8(payload, 2)
        if (count > MAX_PEERS || (flags and LOCAL_REMOVED_FLAG.inv() and 0xFF) != 0) return null
        return DeletePairResult(status, count, (flags and LOCAL_REMOVED_FLAG) != 0)
    }

    fun decodeBleNameResponse(payload: ByteArray): BleNameResult? {
        if (payload.size < 2) return null
        val status = ManageStatus.fromCode(Le.u8(payload, 0)) ?: return null
        val nameLen = Le.u8(payload, 1)
        if (nameLen > MAX_NAME_BYTES || payload.size != 2 + nameLen) return null
        return BleNameResult(status, String(payload, 2, nameLen, Charsets.UTF_8))
    }

    /** Validate a module BLE name the same way the firmware does. */
    fun isValidBleName(name: String): Boolean {
        val bytes = name.toByteArray(Charsets.UTF_8)
        if (bytes.isEmpty() || bytes.size > MAX_NAME_BYTES) return false
        return bytes.all { (it.toInt() and 0xFF) >= 0x20 && (it.toInt() and 0xFF) != 0x7F }
    }
}
