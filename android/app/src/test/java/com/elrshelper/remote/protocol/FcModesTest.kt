package com.elrshelper.remote.protocol

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FcModesTest {

    @Test
    fun fetchStatusRoundTripAndErrors() {
        val payload = byteArrayOf(
            0, 1, 0, 52, 4,
            'B'.code.toByte(), 'T'.code.toByte(), 'F'.code.toByte(), 'L'.code.toByte(),
            4, 5, 5, 1, 46, 3, 8,
            'A'.code.toByte(), 'E'.code.toByte(), 'T'.code.toByte(), 'R'.code.toByte(),
            '1'.code.toByte(), '2'.code.toByte(), '3'.code.toByte(), '4'.code.toByte()
        )
        val info = FcFetchStatusCodec.decode(payload)
        assertNotNull(info)
        info!!
        assertEquals(FcStatus.OK, info.status)
        assertEquals(FcFetchState.RUNNING, info.state)
        assertEquals(FcFetchError.NONE, info.error)
        assertEquals(52, info.progress)
        assertEquals("BTFL", info.variant)
        assertEquals("4.5.5", info.fwVersion)
        assertEquals("1.46", info.apiVersion)
        assertEquals(3, info.modeCount)
        assertEquals("AETR1234", info.rxMap)

        val err = FcFetchStatusCodec.decode(byteArrayOf(1))
        assertNotNull(err)
        assertEquals(FcStatus.AUTH_REQUIRED, err!!.status)
        assertEquals(FcFetchState.IDLE, err.state)

        assertNull(FcFetchStatusCodec.decode(ByteArray(0)))
        assertNull(FcFetchStatusCodec.decode(byteArrayOf(99)))
        assertNull(FcFetchStatusCodec.decode(byteArrayOf(0, 1)))
        assertNull(FcFetchStatusCodec.decode(payload.copyOf(payload.size - 1)))
        assertNull(FcFetchStatusCodec.decode(payload + byteArrayOf(0)))
        assertNull(FcFetchStatusCodec.decode(byteArrayOf(1, 0)))
        // Invalid variant length (>8).
        val badVariant = payload.copyOf()
        badVariant[4] = 9
        assertNull(FcFetchStatusCodec.decode(badVariant))
        // Invalid rx map length and bad total.
        val badMap = payload.copyOf()
        badMap[15] = 17
        assertNull(FcFetchStatusCodec.decode(badMap))
        // Unknown state/error byte falls back to defaults rather than crashing.
        val weird = payload.copyOf()
        weird[1] = 99
        weird[2] = 99
        val w = FcFetchStatusCodec.decode(weird)
        assertNotNull(w)
        assertEquals(FcFetchState.IDLE, w!!.state)
        assertEquals(FcFetchError.NONE, w.error)

        // Minimal valid OK payload (no variant, no RX map): 12 bytes.
        val minimal = byteArrayOf(0, 2, 0, 100, 0, 1, 2, 3, 4, 5, 0, 0)
        val m = FcFetchStatusCodec.decode(minimal)
        assertNotNull(m)
        assertEquals(FcFetchState.DONE, m!!.state)
        assertEquals("", m.variant)
        assertEquals("1.2.3", m.fwVersion)
        assertEquals("4.5", m.apiVersion)
        assertEquals("", m.rxMap)
        assertNull(FcFetchStatusCodec.decode(minimal.copyOf(minimal.size - 1)))
    }

    @Test
    fun modeDecodeAndDerivedValues() {
        val name = "POS HOLD"
        val payload = byteArrayOf(
            0, 2, 5, 33, 4, 9, 41, name.length.toByte()
        ) + name.toByteArray(Charsets.US_ASCII)
        val result = FcModeCodec.decode(payload)
        assertNotNull(result)
        result!!
        assertEquals(FcStatus.OK, result.status)
        val mode = result.mode!!
        assertEquals(2, mode.index)
        assertEquals(5, mode.modeCount)
        assertEquals(33, mode.permanentId)
        assertEquals(4, mode.auxIndex)
        assertEquals(9, mode.startStep)
        assertEquals(41, mode.endStep)
        assertEquals("POS HOLD", mode.name)
        assertEquals(9, mode.channel) // AUX5 -> CH9
        assertEquals(1125, mode.startUs)
        assertEquals(1925, mode.endUs)
        assertTrue(mode.rangeText.contains("AUX5"))
        assertTrue(mode.rangeText.contains("CH9"))

        val err = FcModeCodec.decode(byteArrayOf(7))
        assertNotNull(err)
        assertEquals(FcStatus.NOT_READY, err!!.status)
        assertNull(err.mode)
        assertNull(FcModeCodec.decode(ByteArray(0)))
        assertNull(FcModeCodec.decode(byteArrayOf(0, 1, 1, 1, 0, 0, 0)))
        assertNull(FcModeCodec.decode(payload.copyOf(payload.size - 1)))
        assertNull(FcModeCodec.decode(payload + byteArrayOf(0)))
        val tooLong = payload.copyOf()
        tooLong[7] = 32
        assertNull(FcModeCodec.decode(tooLong))

        val req = FcRequests.getMode(7)
        assertEquals(1, req.size)
        assertEquals(7, req[0].toInt())
    }

    @Test
    fun pongCapabilityReportsFcModes() {
        val pong = Pong(1, 1, 0, 0, Capabilities.FC_MODES, 0)
        assertTrue(pong.supportsFcModes)
        assertFalse(pong.supportsTelemetry)
        assertFalse(Pong(1, 1, 0, 0, 0x1F, 0).supportsFcModes)
        assertEquals(0x20, Capabilities.FC_MODES)
        assertTrue((Capabilities.FC_MODES and 0x20) != 0)
        assertEquals(0xB0, Opcodes.responseFor(Opcodes.FC_FETCH_START))
        assertEquals(0xB1, Opcodes.responseFor(Opcodes.FC_FETCH_STATUS))
        assertEquals(0xB2, Opcodes.responseFor(Opcodes.FC_GET_MODE))
    }
}
