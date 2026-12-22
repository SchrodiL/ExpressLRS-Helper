package com.elrshelper.remote.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class MessagesTest {

    @Test
    fun pongGoldenVector() {
        val pong = PongCodec.decode(hexToBytes("010102031f0001"))
        assertNotNull(pong)
        pong!!
        assertEquals(1, pong.protocolVersion)
        assertEquals(1, pong.fwMajor)
        assertEquals(2, pong.fwMinor)
        assertEquals(3, pong.fwPatch)
        assertEquals("1.2.3", pong.fwVersion)
        assertEquals(0x001F, pong.capabilities)
        assertEquals(1, pong.mode)
        assertFalse(pong.supportsLargeChunks)
        assertTrue(pong.isConfigMode)
        assertTrue(pong.supportsTelemetry)
        assertTrue(pong.supportsParamRead)
        assertTrue(pong.supportsParamWrite)
        assertTrue(pong.supportsConfigMode)
        assertTrue(pong.supportsReloadParams)
    }

    @Test
    fun pongCapabilityBitsAndTruncation() {
        val base = PongCodec.decode(byteArrayOf(1, 10, 20, 30, 0x01, 0x00, 0x00))!!
        assertEquals("10.20.30", base.fwVersion)
        assertTrue(base.supportsTelemetry)
        assertFalse(base.supportsParamRead)
        assertFalse(base.supportsParamWrite)
        assertFalse(base.supportsConfigMode)
        assertFalse(base.supportsReloadParams)
        assertFalse(base.isConfigMode)

        val writeOnly = PongCodec.decode(byteArrayOf(1, 0, 0, 0, 0x04, 0x00, 0x01))!!
        assertTrue(writeOnly.supportsParamWrite)
        assertFalse(writeOnly.supportsTelemetry)
        assertTrue(writeOnly.isConfigMode)
        assertFalse(writeOnly.supportsLargeChunks)

        val allCaps = PongCodec.decode(byteArrayOf(1, 1, 2, 3, 0xFF.toByte(), 0x01, 0x00))!!
        assertTrue(allCaps.supportsTelemetry)
        assertTrue(allCaps.supportsParamRead)
        assertTrue(allCaps.supportsParamWrite)
        assertTrue(allCaps.supportsConfigMode)
        assertTrue(allCaps.supportsReloadParams)
        assertTrue(allCaps.supportsFcModes)
        assertTrue(allCaps.supportsLargeChunks)
        assertTrue(allCaps.supportsModelIdWrite)
        assertTrue(allCaps.supportsProfiles)
        assertFalse(base.supportsModelIdWrite)
        assertFalse(base.supportsProfiles)

        assertNull(PongCodec.decode(ByteArray(0)))
        assertNull(PongCodec.decode(ByteArray(6)))
        // Future protocol versions may append bytes; v1 fields stay in the first 7 bytes.
        assertNotNull(PongCodec.decode(byteArrayOf(1, 1, 2, 3, 0x1F, 0x00, 0x00, 0x77)))
    }

    @Test
    fun statusGoldenVector() {
        val status = StatusCodec.decode(
            hexToBytes("01bf18ee03020100b2a100000305010b454c525320322e3447487a074c696e6b204f4b")
        )
        assertNotNull(status)
        status!!
        assertEquals(1, status.mode)
        assertEquals(0xBF, status.flags)
        assertEquals(24, status.paramCount)
        assertEquals(0xEE, status.deviceId)
        assertEquals(66051L, status.paramsRevision)
        assertEquals(41394L, status.uptimeMs)
        assertEquals(3, status.moduleFwMajor)
        assertEquals(5, status.moduleFwMinor)
        assertEquals(1, status.moduleFwPatch)
        assertEquals("3.5.1", status.moduleFwVersion)
        assertEquals("ELRS 2.4GHz", status.moduleName)
        assertEquals("Link OK", status.statusMessage)

        assertTrue(status.isConfigMode)
        assertTrue(status.moduleConnected)
        assertTrue(status.deviceInfoReady)
        assertTrue(status.paramsLoaded)
        assertTrue(status.elrsValid)
        assertTrue(status.elrsConnected)
        assertTrue(status.elrsArmed)
        assertFalse(status.modelMismatch)
        assertTrue(status.bleOwnsConfig)
    }

    @Test
    fun statusEmptyStringsAndBounds() {
        // minimum payload: 16 fixed bytes + L1(0) + L2(0)
        val min = ByteArray(17)
        min[0] = 0
        min[1] = 0x01 // module connected only
        min[2] = 0
        min[3] = 0xEE.toByte()
        min[12] = 3
        val s = StatusCodec.decode(min)
        assertNotNull(s)
        assertEquals("", s!!.moduleName)
        assertEquals("", s.statusMessage)
        assertEquals("3.0.0", s.moduleFwVersion)
        assertTrue(s.moduleConnected)
        assertFalse(s.paramsLoaded)
        assertFalse(s.bleOwnsConfig)
        assertFalse(s.isConfigMode)
        // trailing bytes are a length mismatch
        assertNull(StatusCodec.decode(min + byteArrayOf(0)))
        assertNull(StatusCodec.decode(ByteArray(16)))
        assertNull(StatusCodec.decode(ByteArray(0)))

        // name length > 31 rejected
        val badNameLen = min.copyOf().also { it[15] = 32 }
        assertNull(StatusCodec.decode(badNameLen))
        // message length > 23 rejected
        val tooLongMsg = ByteArray(16 + 1 + 0 + 1 + 24)
        tooLongMsg[15] = 0
        tooLongMsg[16] = 24
        assertNull(StatusCodec.decode(tooLongMsg))
        // declared name length exceeds payload
        val shortName = ByteArray(17)
        shortName[15] = 5
        assertNull(StatusCodec.decode(shortName))
    }

    @Test
    fun statusFlagBitsAndUtf8Strings() {
        val name = "模块 A".toByteArray(Charsets.UTF_8)
        val msg = "型号不匹配".toByteArray(Charsets.UTF_8)
        val p = ByteArray(17 + name.size + msg.size)
        p[0] = 0
        p[1] = 0x40 // model mismatch
        p[2] = 64
        p[3] = 0xEE.toByte()
        p[15] = name.size.toByte()
        name.copyInto(p, 16)
        p[16 + name.size] = msg.size.toByte()
        msg.copyInto(p, 17 + name.size)
        val s = StatusCodec.decode(p)!!
        assertEquals("模块 A", s.moduleName)
        assertEquals("型号不匹配", s.statusMessage)
        assertTrue(s.modelMismatch)
        assertFalse(s.moduleConnected)
        assertEquals(64, s.paramCount)
    }

    @Test
    fun singleByteResponseStatusCodes() {
        assertEquals(AuthStatus.OK, StatusByteCodec.auth(byteArrayOf(0)))
        assertEquals(AuthStatus.BAD_PIN, StatusByteCodec.auth(byteArrayOf(1)))
        assertEquals(AuthStatus.LOCKED, StatusByteCodec.auth(byteArrayOf(2)))
        assertNull(StatusByteCodec.auth(byteArrayOf(3)))
        assertNull(StatusByteCodec.auth(ByteArray(0)))

        assertEquals(EnterConfigStatus.OK, StatusByteCodec.enterConfig(byteArrayOf(0)))
        assertEquals(EnterConfigStatus.AUTH_REQUIRED, StatusByteCodec.enterConfig(byteArrayOf(1)))
        assertEquals(EnterConfigStatus.BUSY, StatusByteCodec.enterConfig(byteArrayOf(2)))
        assertEquals(EnterConfigStatus.NO_MODULE, StatusByteCodec.enterConfig(byteArrayOf(3)))
        assertEquals(EnterConfigStatus.FAILED, StatusByteCodec.enterConfig(byteArrayOf(4)))
        assertNull(StatusByteCodec.enterConfig(byteArrayOf(5)))

        assertEquals(ExitConfigStatus.OK, StatusByteCodec.exitConfig(byteArrayOf(0)))
        assertEquals(ExitConfigStatus.AUTH_REQUIRED, StatusByteCodec.exitConfig(byteArrayOf(1)))
        assertEquals(ExitConfigStatus.NOT_OWNER, StatusByteCodec.exitConfig(byteArrayOf(2)))
        assertEquals(ExitConfigStatus.FAILED, StatusByteCodec.exitConfig(byteArrayOf(3)))

        assertEquals(WriteStatus.QUEUED, StatusByteCodec.write(byteArrayOf(0)))
        assertEquals(WriteStatus.AUTH_REQUIRED, StatusByteCodec.write(byteArrayOf(1)))
        assertEquals(WriteStatus.NOT_CONFIG, StatusByteCodec.write(byteArrayOf(2)))
        assertEquals(WriteStatus.NOT_LOADED, StatusByteCodec.write(byteArrayOf(3)))
        assertEquals(WriteStatus.NOT_FOUND, StatusByteCodec.write(byteArrayOf(4)))
        assertEquals(WriteStatus.BAD_VALUE, StatusByteCodec.write(byteArrayOf(5)))
        assertEquals(WriteStatus.TX_QUEUE_FULL, StatusByteCodec.write(byteArrayOf(6)))
        assertEquals(WriteStatus.BAD_ARGS, StatusByteCodec.write(byteArrayOf(7)))
        assertNull(StatusByteCodec.write(byteArrayOf(8)))

        assertEquals(ReloadStatus.OK, StatusByteCodec.reload(byteArrayOf(0)))
        assertEquals(ReloadStatus.AUTH_REQUIRED, StatusByteCodec.reload(byteArrayOf(1)))
        assertEquals(ReloadStatus.NOT_CONFIG, StatusByteCodec.reload(byteArrayOf(2)))
        assertEquals(ReloadStatus.FAILED, StatusByteCodec.reload(byteArrayOf(3)))

        assertEquals(ParamStatus.AUTH_REQUIRED, ParamStatus.fromCode(1))
        assertEquals(ParamStatus.NOT_CONFIG, ParamStatus.fromCode(2))
        assertEquals(ParamStatus.NOT_LOADED, ParamStatus.fromCode(3))
        assertEquals(ParamStatus.NOT_FOUND, ParamStatus.fromCode(4))
        assertEquals(ParamStatus.BAD_ARGS, ParamStatus.fromCode(5))
    }

    @Test
    fun authPinPayloadIsU32LittleEndian() {
        assertArrayEquals(hexToBytes("40e20100"), RequestPayloads.auth(123456L))
        assertArrayEquals(hexToBytes("00000000"), RequestPayloads.auth(0L))
        assertArrayEquals(hexToBytes("ffffffff"), RequestPayloads.auth(0xFFFFFFFFL))
        assertArrayEquals(hexToBytes("78563412"), RequestPayloads.auth(0x12345678L))
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.auth(-1L) }
        assertThrows(IllegalArgumentException::class.java) { RequestPayloads.auth(0x1_0000_0000L) }
    }

    @Test
    fun bindingCodecEncodesPhraseAndParsesResponses() {
        assertArrayEquals("abcd1234".toByteArray(Charsets.UTF_8), BindingCodec.encodePhrase("abcd1234"))
        assertArrayEquals(ByteArray(0), BindingCodec.encodePhrase(""))
        assertThrows(IllegalArgumentException::class.java) {
            BindingCodec.encodePhrase("12345678901234567")
        }
        assertEquals(BindingStatus.OK, BindingCodec.parsePhraseStatus(byteArrayOf(0)))
        assertEquals(BindingStatus.AUTH_REQUIRED, BindingCodec.parsePhraseStatus(byteArrayOf(1)))
        assertNull(BindingCodec.parsePhraseStatus(ByteArray(0)))

        val uidResp = byteArrayOf(0, 1, 0x12, 0x34, 0x56, 0x78, 0x9A.toByte(), 0xBC.toByte())
        val (status, uid) = BindingCodec.parseUidResponse(uidResp)!!
        assertEquals(BindingStatus.OK, status)
        assertTrue(uid!!.uidValid)
        assertEquals("123456789ABC", uid.uidHex)
        val (status2, uid2) = BindingCodec.parseUidResponse(byteArrayOf(1, 0, 0, 0, 0, 0, 0, 0))!!
        assertEquals(BindingStatus.AUTH_REQUIRED, status2)
        assertNull(uid2)
        assertNull(BindingCodec.parseUidResponse(ByteArray(7)))
        val (status3, uid3) = BindingCodec.parseUidResponse(ByteArray(8))!!
        assertEquals(BindingStatus.OK, status3)
        assertFalse(uid3!!.uidValid)
        assertEquals("000000000000", uid3.uidHex)
        assertNull(BindingCodec.parseUidResponse(byteArrayOf(99, 0, 0, 0, 0, 0, 0, 0)))
    }

    @Test
    fun modelIdCodecValidatesRangeAndStatus() {
        assertArrayEquals(byteArrayOf(0), ModelIdCodec.encodeModelId(0))
        assertArrayEquals(byteArrayOf(63), ModelIdCodec.encodeModelId(63))
        assertThrows(IllegalArgumentException::class.java) { ModelIdCodec.encodeModelId(-1) }
        assertThrows(IllegalArgumentException::class.java) { ModelIdCodec.encodeModelId(64) }
        assertEquals(ModelIdStatus.OK, ModelIdCodec.parseSetStatus(byteArrayOf(0)))
        assertEquals(ModelIdStatus.AUTH_REQUIRED, ModelIdCodec.parseSetStatus(byteArrayOf(1)))
        assertEquals(ModelIdStatus.NOT_CONFIG, ModelIdCodec.parseSetStatus(byteArrayOf(2)))
        assertEquals(ModelIdStatus.BAD_ARGS, ModelIdCodec.parseSetStatus(byteArrayOf(3)))
        assertEquals(ModelIdStatus.FAILED, ModelIdCodec.parseSetStatus(byteArrayOf(4)))
        assertNull(ModelIdCodec.parseSetStatus(byteArrayOf(5)))
        assertNull(ModelIdCodec.parseSetStatus(ByteArray(0)))
    }

    @Test
    fun opcodeResponseMapping() {
        assertEquals(0x81, Opcodes.PONG)
        assertEquals(0x82, Opcodes.STATUS)
        assertEquals(0x83, Opcodes.AUTH_RESP)
        assertEquals(0x90, Opcodes.CONFIG_ENTER_RESP)
        assertEquals(0x91, Opcodes.CONFIG_EXIT_RESP)
        assertEquals(0xA0, Opcodes.PARAM_RESP)
        assertEquals(0xA1, Opcodes.WRITE_RESP)
        assertEquals(0xA2, Opcodes.RELOAD_RESP)
        assertEquals(0xA3, Opcodes.GET_UID_RESP)
        assertEquals(0xA4, Opcodes.SET_BIND_PHRASE_RESP)
        assertEquals(0x25, Opcodes.SET_MODEL_ID)
        assertEquals(0xA5, Opcodes.SET_MODEL_ID_RESP)
        assertEquals(0xE0, Opcodes.TELEMETRY)
        assertEquals(0x80, Capabilities.MODEL_ID_WRITE)
        for (op in listOf(Opcodes.PING, Opcodes.GET_STATUS, Opcodes.AUTH, Opcodes.ENTER_CONFIG, Opcodes.EXIT_CONFIG, Opcodes.GET_PARAM, Opcodes.WRITE_PARAM, Opcodes.RELOAD_PARAMS, Opcodes.GET_UID, Opcodes.SET_BIND_PHRASE, Opcodes.SET_MODEL_ID)) {
            assertEquals(op or 0x80, Opcodes.responseFor(op))
            assertTrue(Opcodes.isResponse(Opcodes.responseFor(op)))
            assertFalse(Opcodes.isResponse(op))
        }
    }
}
