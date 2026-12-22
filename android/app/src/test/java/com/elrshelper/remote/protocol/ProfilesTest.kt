package com.elrshelper.remote.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class ProfilesTest {

    @Test
    fun pongProfilesCapabilityBit() {
        val pong = Pong(1, 1, 0, 0, Capabilities.PROFILES, 0)
        assertTrue(pong.supportsProfiles)
        assertFalse(pong.supportsFcModes)
        assertFalse(pong.supportsModelIdWrite)
        val all = PongCodec.decode(byteArrayOf(1, 1, 0, 0, 0xFF.toByte(), 0x01, 0x00))!!
        assertTrue(all.supportsProfiles)
        assertTrue(all.supportsModelIdWrite)
        assertFalse(PongCodec.decode(byteArrayOf(1, 1, 0, 0, 0xFF.toByte(), 0x00, 0x00))!!.supportsProfiles)
        assertEquals(0x100, Capabilities.PROFILES)
    }

    @Test
    fun encodeSlotValidatesRange() {
        assertArrayEquals(byteArrayOf(0), ProfilesCodec.encodeSlot(0))
        assertArrayEquals(byteArrayOf(2), ProfilesCodec.encodeSlot(2))
        assertThrows(IllegalArgumentException::class.java) { ProfilesCodec.encodeSlot(-1) }
        assertThrows(IllegalArgumentException::class.java) { ProfilesCodec.encodeSlot(3) }
    }

    @Test
    fun profilesListRoundTripAndValidation() {
        val payload = hexToBytes(
            "0003" +
                "010c140b" + "454c525320322e3447487a" +
                "00000000" +
                "013f0104" + "454c5253"
        )
        val parsed = ProfilesCodec.parseList(payload)
        assertTrue(parsed is ProfilesResponse.Ok)
        val slots = (parsed as ProfilesResponse.Ok).slots
        assertEquals(3, slots.size)
        assertEquals(ProfileSlotInfo(true, 12, 20, "ELRS 2.4GHz"), slots[0])
        assertEquals(ProfileSlotInfo(false, 0, 0, ""), slots[1])
        assertEquals(ProfileSlotInfo(true, 63, 1, "ELRS"), slots[2])

        // Max device name bytes (23) and UTF-8 names.
        val name = "模块-ELRS-Helper".toByteArray(Charsets.UTF_8)
        assertTrue(name.size <= ProfilesCodec.MAX_DEVICE_BYTES)
        val maxBytes = ByteArray(23) { 'A'.code.toByte() }
        val maxPayload = byteArrayOf(0, 3, 1, 0, 1, 23) + maxBytes + ByteArray(8)
        val maxParsed = ProfilesCodec.parseList(maxPayload) as ProfilesResponse.Ok
        assertEquals("A".repeat(23), maxParsed.slots[0].deviceName)
        val utf8Payload = byteArrayOf(0, 3, 1, 5, 2, name.size.toByte()) + name + ByteArray(8)
        val utf8Parsed = ProfilesCodec.parseList(utf8Payload) as ProfilesResponse.Ok
        assertEquals("模块-ELRS-Helper", utf8Parsed.slots[0].deviceName)

        assertNull(ProfilesCodec.parseList(ByteArray(0)))
        assertNull(ProfilesCodec.parseList(payload.copyOf(payload.size - 1)))
        assertNull(ProfilesCodec.parseList(payload + byteArrayOf(0)))
        assertNull(ProfilesCodec.parseList(payload.copyOf().also { it[1] = 2 }))
        assertNull(ProfilesCodec.parseList(payload.copyOf().also { it[2] = 2 }))
        assertNull(ProfilesCodec.parseList(payload.copyOf().also { it[4] = 65 }))
        assertNull(ProfilesCodec.parseList(payload.copyOf().also { it[5] = 24 }))
        assertNull(ProfilesCodec.parseList(payload.copyOf().also { it[0] = 9 }))
    }

    @Test
    fun profilesListErrorsAreSingleByte() {
        for (status in listOf(
            ProfileRequestStatus.AUTH_REQUIRED,
            ProfileRequestStatus.NOT_CONFIG,
            ProfileRequestStatus.BAD_ARGS
        )) {
            val response = ProfilesCodec.parseList(byteArrayOf(status.code.toByte()))
            assertTrue(response is ProfilesResponse.Error)
            assertEquals(status, (response as ProfilesResponse.Error).status)
            assertNull(ProfilesCodec.parseList(byteArrayOf(status.code.toByte(), 0)))
            assertNull(ProfilesCodec.parseList(byteArrayOf(9)))
        }
    }

    @Test
    fun saveAndApplyStartStatuses() {
        for ((code, expected) in ProfileSaveStatus.entries.withIndex()) {
            assertEquals(expected, ProfilesCodec.parseSaveStatus(byteArrayOf(code.toByte())))
        }
        assertNull(ProfilesCodec.parseSaveStatus(ByteArray(0)))
        assertNull(ProfilesCodec.parseSaveStatus(byteArrayOf(8)))
        assertNull(ProfilesCodec.parseSaveStatus(byteArrayOf(0, 0)))

        for ((code, expected) in ProfileApplyStartStatus.entries.withIndex()) {
            assertEquals(expected, ProfilesCodec.parseApplyStartStatus(byteArrayOf(code.toByte())))
        }
        assertNull(ProfilesCodec.parseApplyStartStatus(ByteArray(0)))
        assertNull(ProfilesCodec.parseApplyStartStatus(byteArrayOf(8)))
        assertNull(ProfilesCodec.parseApplyStartStatus(byteArrayOf(0, 0)))
    }

    @Test
    fun applyStatusParsing() {
        val ok = ProfilesCodec.parseStatus(byteArrayOf(0, 1, 0, 7, 20))
        assertNotNull(ok)
        assertTrue(ok is ProfileStatusResponse.Ok)
        val st = (ok as ProfileStatusResponse.Ok).status
        assertEquals(ProfileApplyState.RUNNING, st.state)
        assertEquals(ProfileApplyError.NONE, st.error)
        assertEquals(7, st.processed)
        assertEquals(20, st.total)
        assertFalse(st.isTerminal)

        val done = ProfilesCodec.parseStatus(byteArrayOf(0, 2, 0, 20, 20)) as ProfileStatusResponse.Ok
        assertTrue(done.status.isTerminal)
        val failed = ProfilesCodec.parseStatus(byteArrayOf(0, 3, 4, 3, 20)) as ProfileStatusResponse.Ok
        assertTrue(failed.status.isTerminal)
        assertEquals(ProfileApplyError.RELOAD_TIMEOUT, failed.status.error)
        val busy = ProfilesCodec.parseStatus(byteArrayOf(0, 3, 7, 0, 20)) as ProfileStatusResponse.Ok
        assertTrue(busy.status.isTerminal)
        assertEquals(ProfileApplyError.BUSY, busy.status.error)

        val auth = ProfilesCodec.parseStatus(byteArrayOf(1))
        assertTrue(auth is ProfileStatusResponse.Error)
        assertEquals(ProfileRequestStatus.AUTH_REQUIRED, (auth as ProfileStatusResponse.Error).status)

        assertNull(ProfilesCodec.parseStatus(ByteArray(0)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(0, 1, 0, 7)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(0, 1, 0, 7, 20, 0)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(0, 4, 0, 0, 0)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(0, 1, 8, 0, 0)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(0, 1, 0, 21, 20)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(0, 1, 0, 0, 65)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(1, 0)))
        assertNull(ProfilesCodec.parseStatus(byteArrayOf(9)))
    }

    @Test
    fun opcodesMapToResponses() {
        assertEquals(0x26, Opcodes.GET_PROFILES)
        assertEquals(0x27, Opcodes.SAVE_PROFILE)
        assertEquals(0x28, Opcodes.APPLY_PROFILE)
        assertEquals(0x29, Opcodes.PROFILE_STATUS)
        assertEquals(0xA6, Opcodes.PROFILES_RESP)
        assertEquals(0xA7, Opcodes.SAVE_PROFILE_RESP)
        assertEquals(0xA8, Opcodes.APPLY_PROFILE_RESP)
        assertEquals(0xA9, Opcodes.PROFILE_STATUS_RESP)
        for (op in listOf(
            Opcodes.GET_PROFILES, Opcodes.SAVE_PROFILE,
            Opcodes.APPLY_PROFILE, Opcodes.PROFILE_STATUS
        )) {
            assertEquals(op or 0x80, Opcodes.responseFor(op))
            assertTrue(Opcodes.isResponse(Opcodes.responseFor(op)))
        }
    }
}
