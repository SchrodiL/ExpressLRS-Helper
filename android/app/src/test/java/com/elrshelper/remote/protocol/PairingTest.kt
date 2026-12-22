package com.elrshelper.remote.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class PairingTest {

    private fun state(
        status: PairStatus = PairStatus.OK,
        phase: PairPhase = PairPhase.WAIT,
        flags: Int = 0,
        count: Int = 0,
        session: Long = 0x12345678L,
        code: Int = 123456,
        token: ByteArray? = null
    ) = PairState(status, phase, flags, count, session, code, token)

    @Test
    fun pairStateRoundTripAndWireLayout() {
        val payload = hexToBytes(
            "00010103" + "78563412" + "40e20100" +
                "000102030405060708090a0b0c0d0e0f"
        )
        val decoded = PairCodec.decode(payload)
        assertNotNull(decoded)
        assertEquals(PairStatus.OK, decoded!!.status)
        assertEquals(PairPhase.WAIT, decoded.phase)
        assertEquals(0x01, decoded.flags)
        assertTrue(decoded.authorized)
        assertFalse(decoded.appConfirmed)
        assertEquals(3, decoded.authorizedCount)
        assertEquals(0x12345678L, decoded.session)
        assertEquals(123456, decoded.code)
        assertNull(decoded.token)

        val withToken = state(
            phase = PairPhase.PAIRED,
            flags = PairState.FLAG_AUTHORIZED or PairState.FLAG_TOKEN_VALID,
            count = 2,
            code = 42,
            token = ByteArray(16) { (0xA0 + it).toByte() }
        )
        val encoded = PairCodec.encode(withToken)
        assertEquals(PairCodec.PAYLOAD_SIZE, encoded.size)
        assertEquals(28, encoded.size)
        val round = PairCodec.decode(encoded)!!
        assertEquals(PairPhase.PAIRED, round.phase)
        assertEquals(42, round.code)
        assertEquals(2, round.authorizedCount)
        assertArrayEquals(withToken.token, round.token)

        assertEquals("000 042", PairCodec.formatCode(42))
        assertEquals("123 456", PairCodec.formatCode(123456))
        assertEquals("000 000", PairCodec.formatCode(0))
        assertEquals("999 999", PairCodec.formatCode(999999))
    }

    @Test
    fun pairStateRejectsMalformedPayloads() {
        val valid = PairCodec.encode(state())
        assertNull(PairCodec.decode(ByteArray(27)))
        assertNull(PairCodec.decode(ByteArray(29)))
        assertNull(PairCodec.decode(valid.copyOf().also { it[0] = 6 }))
        assertNull(PairCodec.decode(valid.copyOf().also { it[1] = 8 }))
        assertNull(PairCodec.decode(valid.copyOf().also { it[3] = 9 }))
        assertNull(PairCodec.decode(valid.copyOf().also {
            it[8] = 0x40; it[9] = 0x42; it[10] = 0x0f
        })) // 1_000_000 > 999_999
        assertThrows(IllegalArgumentException::class.java) {
            PairCodec.encode(state(count = 9))
        }
        assertThrows(IllegalArgumentException::class.java) {
            PairCodec.encode(state(code = 1_000_000))
        }
        assertThrows(IllegalArgumentException::class.java) {
            PairCodec.encode(state(session = -1L))
        }
        assertThrows(IllegalArgumentException::class.java) {
            PairCodec.encode(state(token = ByteArray(15)))
        }
    }

    @Test
    fun themeCodecDecodesColorsStyleAndMotion() {
        // bg=0x0000 (black), panel=0x18C5, accent=0xFC03, alert=0xF800,
        // text=0xEF7D, textDim=0x8410, style=1, speed=125, curve=3
        val payload = hexToBytes("0000c51803fc00f87def1084017d0300")
        val theme = ThemeCodec.decode(payload)
        assertNotNull(theme)
        assertEquals(1, theme!!.uiStyle)
        assertEquals(125, theme.animSpeed)
        assertEquals(3, theme.animCurve)
        assertEquals(0xFF000000.toInt(), theme.bg)
        assertEquals(0xFFFF0000.toInt(), theme.alert)
        assertTrue(theme.accent != theme.bg)
        assertEquals(0xFF, (theme.text ushr 24) and 0xFF)

        assertNull(ThemeCodec.decode(ByteArray(15)))
        assertNull(ThemeCodec.decode(payload.copyOf().also { it[12] = 2 }))
        assertNull(ThemeCodec.decode(payload.copyOf().also { it[13] = 24 }))
        assertNull(ThemeCodec.decode(payload.copyOf().also { it[13] = 251.toByte() }))
        assertNull(ThemeCodec.decode(payload.copyOf().also { it[14] = 5 }))
    }

    @Test
    fun requestPayloadsAndOpcodes() {
        assertArrayEquals(hexToBytes("78563412"), RequestPayloads.pairSession(0x12345678L))
        assertArrayEquals(hexToBytes("ffffffff"), RequestPayloads.pairSession(0xFFFFFFFFL))
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.pairSession(-1L) }
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.pairSession(0x1_0000_0000L) }
        val token = ByteArray(16) { it.toByte() }
        assertArrayEquals(token, RequestPayloads.pairToken(token))
        assertThrows(IllegalArgumentException::class.java) {
            RequestPayloads.pairToken(ByteArray(15))
        }
        assertEquals(0x04, Opcodes.PAIR_STATE)
        assertEquals(0x0B, Opcodes.GET_THEME)
        assertEquals(0x84, Opcodes.PAIR_STATE_RESP)
        assertEquals(0x8B, Opcodes.GET_THEME_RESP)
        assertEquals(0x200, Capabilities.PAIRING)
        assertEquals(0x400, Capabilities.MANAGE)
        assertEquals(0x0C, Opcodes.GET_PAIRS)
        assertEquals(0x0D, Opcodes.DELETE_PAIR)
        assertEquals(0x0E, Opcodes.SET_BLE_NAME)
        assertEquals(0x8C, Opcodes.GET_PAIRS_RESP)
        assertEquals(0x8D, Opcodes.DELETE_PAIR_RESP)
        assertEquals(0x8E, Opcodes.SET_BLE_NAME_RESP)
        val pong = PongCodec.decode(byteArrayOf(1, 1, 0, 0, 0xFF.toByte(), 0x07, 0))!!
        assertTrue(pong.supportsPairing)
        assertTrue(pong.supportsProfiles)
        assertTrue(pong.supportsManagement)
        val oldPong = PongCodec.decode(byteArrayOf(1, 1, 0, 0, 0xFF.toByte(), 0x03, 0))!!
        assertFalse(oldPong.supportsManagement)

        // Pair request always carries a client label.
        val labeled = RequestPayloads.pairRequest("Pixel 9")
        assertArrayEquals(byteArrayOf(7) + "Pixel 9".toByteArray(), labeled)
        assertArrayEquals(byteArrayOf(7) + "Pixel 9".toByteArray(), RequestPayloads.pairRequest("  Pixel 9  "))
        val exactly24 = "A".repeat(24)
        assertEquals(25, RequestPayloads.pairRequest(exactly24).size)
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.pairRequest("") }
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.pairRequest("   ") }
        assertThrows(IllegalArgumentException::class.java) {
            RequestPayloads.pairRequest("A".repeat(25))
        }

        // Management payloads.
        assertArrayEquals(hexToBytes("d4c3b2a1"), RequestPayloads.deletePair(0xA1B2C3D4L))
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.deletePair(-1L) }
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.deletePair(0x1_0000_0000L) }
        assertArrayEquals("ELRS-Helper-1234".toByteArray(), RequestPayloads.bleName("ELRS-Helper-1234"))
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.bleName("") }
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.bleName("A".repeat(25)) }
    }

    @Test
    fun manageCodecFingerprintAndValidation() {
        assertEquals(0xC8FFF215L, ManageCodec.tokenId(ByteArray(16) { it.toByte() }))
        assertThrows(IllegalArgumentException::class.java) { ManageCodec.tokenId(ByteArray(15)) }

        assertTrue(ManageCodec.isValidBleName("ELRS-Helper-1234"))
        assertTrue(ManageCodec.isValidBleName("模块-01"))
        assertFalse(ManageCodec.isValidBleName(""))
        assertFalse(ManageCodec.isValidBleName("A".repeat(25)))
        assertFalse(ManageCodec.isValidBleName("bad\u0001name"))
        assertFalse(ManageCodec.isValidBleName("bad\u007fname"))
        assertFalse(ManageCodec.isValidBleName("中".repeat(9))) // 27 bytes > 24
    }

    @Test
    fun manageCodecDecodesPairsResponse() {
        // status=OK, count=2, current=1, ble name "ELRS-Helper-1234", then
        // peer0 (flags=0, id=0x11223344, "Pixel 9"), peer1 (flags=1, id=0xC8FFF215, "")
        val hex = "000201" + "10" + "454c52532d48656c7065722d31323334" +
            "00" + "44332211" + "07" + "506978656c2039" +
            "01" + "15f2ffc8" + "00"
        val info = ManageCodec.decodePairs(hexToBytes(hex))!!
        assertEquals(ManageStatus.OK, info.status)
        assertEquals(2, info.count)
        assertEquals(1, info.currentIndex)
        assertEquals("ELRS-Helper-1234", info.bleName)
        assertEquals(2, info.peers.size)
        assertEquals(AuthorizedPeer(0x11223344L, "Pixel 9", false), info.peers[0])
        assertEquals(AuthorizedPeer(0xC8FFF215L, "", true), info.peers[1])

        // Empty list with no current marker.
        val empty = ManageCodec.decodePairs(hexToBytes("0000ff00"))!!
        assertEquals(0, empty.count)
        assertEquals(0xFF, empty.currentIndex)
        assertTrue(empty.peers.isEmpty())

        // Auth-required status still carries ble name and no peers.
        val denied = ManageCodec.decodePairs(hexToBytes("0100ff" + "03" + "414243"))!!
        assertEquals(ManageStatus.AUTH_REQUIRED, denied.status)
        assertEquals("ABC", denied.bleName)

        assertNull(ManageCodec.decodePairs(ByteArray(3)))
        val bytes = hexToBytes(hex)
        assertNull(ManageCodec.decodePairs(bytes.copyOf(bytes.size - 1)))
        assertNull(ManageCodec.decodePairs(bytes + 0))
        assertNull(ManageCodec.decodePairs(hexToBytes("000100" + "00" + "00" + "01000000" + "00"))) // current flag missing
        assertNull(ManageCodec.decodePairs(hexToBytes("000200" + "00" + "000100000000" + "010200000000"))) // flag/index mismatch
        assertNull(ManageCodec.decodePairs(hexToBytes("0000ff19" + "41".repeat(25)))) // ble name > 24
        assertNull(ManageCodec.decodePairs(hexToBytes("0900ff00"))) // bad status
        assertNull(ManageCodec.decodePairs(hexToBytes("000101" + "00" + "000100000000"))) // index out of range
        assertNull(ManageCodec.decodePairs(hexToBytes("0000ff00" + "00" + "01000000" + "00"))) // extra trailing data
        assertNull(ManageCodec.decodePairs(hexToBytes("0001ff" + "00" + "00" + "00000000" + "05" + "4142"))) // truncated name
    }

    @Test
    fun manageCodecDecodesDeleteAndNameResponses() {
        val del = ManageCodec.decodeDeleteResponse(byteArrayOf(0, 1, 1))!!
        assertEquals(ManageStatus.OK, del.status)
        assertEquals(1, del.count)
        assertTrue(del.localRemoved)
        val remote = ManageCodec.decodeDeleteResponse(byteArrayOf(0, 0, 0))!!
        assertFalse(remote.localRemoved)
        assertNull(ManageCodec.decodeDeleteResponse(byteArrayOf(0, 1)))
        assertNull(ManageCodec.decodeDeleteResponse(byteArrayOf(0, 1, 2)))
        assertNull(ManageCodec.decodeDeleteResponse(byteArrayOf(9, 1, 0)))
        assertNull(ManageCodec.decodeDeleteResponse(byteArrayOf(0, 9, 0)))

        val ok = ManageCodec.decodeBleNameResponse(byteArrayOf(0, 3) + "ABC".toByteArray())!!
        assertEquals(ManageStatus.OK, ok.status)
        assertEquals("ABC", ok.name)
        val failed = ManageCodec.decodeBleNameResponse(byteArrayOf(4, 0))!!
        assertEquals(ManageStatus.FAILED, failed.status)
        assertEquals("", failed.name)
        assertNull(ManageCodec.decodeBleNameResponse(byteArrayOf(0)))
        assertNull(ManageCodec.decodeBleNameResponse(byteArrayOf(0, 3) + "AB".toByteArray()))
        assertNull(ManageCodec.decodeBleNameResponse(byteArrayOf(0, 1) + "AB".toByteArray()))
        assertNull(ManageCodec.decodeBleNameResponse(byteArrayOf(9, 0)))
    }
}
