package com.elrshelper.remote.protocol

/** Request/reply status shared by GET_PROFILES and PROFILE_STATUS (0x26/0x29). */
enum class ProfileRequestStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_CONFIG(2), BAD_ARGS(3);

    companion object {
        fun fromCode(code: Int): ProfileRequestStatus? = entries.firstOrNull { it.code == code }
    }
}

data class ProfileSlotInfo(
    val occupied: Boolean,
    val modelId: Int,
    val paramCount: Int,
    val deviceName: String
)

sealed class ProfilesResponse {
    data class Ok(val slots: List<ProfileSlotInfo>) : ProfilesResponse()
    data class Error(val status: ProfileRequestStatus) : ProfilesResponse()
}

enum class ProfileSaveStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_CONFIG(2), BAD_ARGS(3),
    NOT_LOADED(4), EMPTY(5), STORAGE_ERROR(6), BUSY(7);

    companion object {
        fun fromCode(code: Int): ProfileSaveStatus? = entries.firstOrNull { it.code == code }
    }
}

enum class ProfileApplyStartStatus(val code: Int) {
    OK(0), AUTH_REQUIRED(1), NOT_CONFIG(2), BAD_ARGS(3),
    NOT_LOADED(4), EMPTY(5), BUSY(6), FAILED(7);

    companion object {
        fun fromCode(code: Int): ProfileApplyStartStatus? = entries.firstOrNull { it.code == code }
    }
}

enum class ProfileApplyState(val code: Int) {
    IDLE(0), RUNNING(1), DONE(2), FAILED(3);

    companion object {
        fun fromCode(code: Int): ProfileApplyState? = entries.firstOrNull { it.code == code }
    }
}

enum class ProfileApplyError(val code: Int) {
    NONE(0), EMPTY(1), NOT_LOADED(2), DISCONNECTED(3),
    RELOAD_TIMEOUT(4), APPLY_ERROR(5), CANCELLED(6), BUSY(7);

    companion object {
        fun fromCode(code: Int): ProfileApplyError? = entries.firstOrNull { it.code == code }
    }
}

data class ProfileApplyStatus(
    val state: ProfileApplyState,
    val error: ProfileApplyError,
    val processed: Int,
    val total: Int
) {
    val isTerminal: Boolean get() = state == ProfileApplyState.DONE || state == ProfileApplyState.FAILED
}

sealed class ProfileStatusResponse {
    data class Ok(val status: ProfileApplyStatus) : ProfileStatusResponse()
    data class Error(val status: ProfileRequestStatus) : ProfileStatusResponse()
}

/** Codecs for the module-stored parameter profile slots (opcodes 0x26..0x29). */
object ProfilesCodec {
    const val SLOT_COUNT = 3
    const val MAX_DEVICE_BYTES = 23
    const val MAX_ENTRIES = 64

    fun encodeSlot(slot: Int): ByteArray {
        require(slot in 0 until SLOT_COUNT) { "槽位必须在 0–${SLOT_COUNT - 1} 之间" }
        return byteArrayOf(slot.toByte())
    }

    /** Parse a 0xA6 PROFILES_RESP payload. Returns null for malformed payloads. */
    fun parseList(payload: ByteArray): ProfilesResponse? {
        if (payload.isEmpty()) return null
        val status = ProfileRequestStatus.fromCode(Le.u8(payload, 0)) ?: return null
        if (status != ProfileRequestStatus.OK) {
            return if (payload.size == 1) ProfilesResponse.Error(status) else null
        }
        if (payload.size < 2 || Le.u8(payload, 1) != SLOT_COUNT) return null
        var pos = 2
        val slots = ArrayList<ProfileSlotInfo>(SLOT_COUNT)
        repeat(SLOT_COUNT) {
            if (pos + 4 > payload.size) return null
            val occupiedByte = Le.u8(payload, pos)
            val model = Le.u8(payload, pos + 1)
            val count = Le.u8(payload, pos + 2)
            val len = Le.u8(payload, pos + 3)
            pos += 4
            if (occupiedByte > 1 || count > MAX_ENTRIES || len > MAX_DEVICE_BYTES) return null
            if (pos + len > payload.size) return null
            val name = if (len == 0) "" else String(payload, pos, len, Charsets.UTF_8)
            pos += len
            slots.add(ProfileSlotInfo(occupiedByte == 1, model, count, name))
        }
        if (pos != payload.size) return null
        return ProfilesResponse.Ok(slots)
    }

    fun parseSaveStatus(payload: ByteArray): ProfileSaveStatus? {
        if (payload.size != 1) return null
        return ProfileSaveStatus.fromCode(Le.u8(payload, 0))
    }

    fun parseApplyStartStatus(payload: ByteArray): ProfileApplyStartStatus? {
        if (payload.size != 1) return null
        return ProfileApplyStartStatus.fromCode(Le.u8(payload, 0))
    }

    /** Parse a 0xA9 PROFILE_STATUS_RESP payload. Returns null for malformed payloads. */
    fun parseStatus(payload: ByteArray): ProfileStatusResponse? {
        if (payload.isEmpty()) return null
        val status = ProfileRequestStatus.fromCode(Le.u8(payload, 0)) ?: return null
        if (status != ProfileRequestStatus.OK) {
            return if (payload.size == 1) ProfileStatusResponse.Error(status) else null
        }
        if (payload.size != 5) return null
        val state = ProfileApplyState.fromCode(Le.u8(payload, 1)) ?: return null
        val error = ProfileApplyError.fromCode(Le.u8(payload, 2)) ?: return null
        val processed = Le.u8(payload, 3)
        val total = Le.u8(payload, 4)
        if (total > MAX_ENTRIES || processed > total) return null
        return ProfileStatusResponse.Ok(ProfileApplyStatus(state, error, processed, total))
    }
}
