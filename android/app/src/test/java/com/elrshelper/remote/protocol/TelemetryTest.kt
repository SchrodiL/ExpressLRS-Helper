package com.elrshelper.remote.protocol

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.abs

class TelemetryTest {

    // Golden 128-byte telemetry payload (values listed in the test assertions).
    private val golden = "ff010300040302013a4857f90104033d4ff434120500e993bee8b7af204f4b000000000000000000000000000000a800ea003a0700004004486fb812686a67487b00a56915040b0018fb3a01543d414e474c450000000000000000000000e003ac001307dc05e803b00414057805dc054006a406200384034c04e80313070000"

    @Test
    fun goldenTelemetryPayloadDecodesAllFields() {
        val payload = hexToBytes(golden)
        assertEquals(ProtocolConstants.TELEMETRY_PAYLOAD_SIZE, payload.size)
        val t = TelemetryCodec.decode(payload)
        assertNotNull(t)
        t!!

        assertEquals(0xFF, t.flags)
        assertEquals(1, t.mode)
        assertEquals(0x03, t.elrsFlags)
        assertTrue(t.linkValid)
        assertTrue(t.elrsValid)
        assertTrue(t.batteryValid)
        assertTrue(t.gpsValid)
        assertTrue(t.attitudeValid)
        assertTrue(t.flightModeValid)
        assertTrue(t.channelsValid)
        assertTrue(t.moduleConnected)
        assertTrue(t.elrsConnected)
        assertTrue(t.elrsArmed)
        assertFalse(t.elrsModelMismatch)
        assertTrue(t.isConfigMode)

        assertEquals(0x01020304L, t.uptimeMs) // 16909060
        assertEquals(58, t.uplinkRssi1)
        assertEquals(72, t.uplinkRssi2)
        assertEquals(87, t.uplinkLq)
        assertEquals(-7, t.uplinkSnr)
        assertEquals(1, t.activeAntenna)
        assertEquals(4, t.rfMode)
        assertEquals(3, t.txPower)
        assertEquals(61, t.downlinkRssi)
        assertEquals(79, t.downlinkLq)
        assertEquals(-12, t.downlinkSnr)
        assertEquals(0x1234, t.pktsGood)
        assertEquals(5, t.pktsBad)
        assertEquals("链路 OK", t.statusMessage)

        assertEquals(168, t.batteryVoltageDv)
        assertEquals(16.8, t.batteryVoltageV, 1e-9)
        assertEquals(234, t.batteryCurrentDa)
        assertEquals(23.4, t.batteryCurrentA, 1e-9)
        assertEquals(1850L, t.batteryCapacityMah)
        assertEquals(64, t.batteryRemainingPct)
        assertEquals(4, t.batteryCellCount)
        assertEquals(4.2, t.batteryPerCellV!!, 1e-9)

        assertEquals(314077000, t.gpsLatitudeE7)
        assertEquals(1214737000, t.gpsLongitudeE7)
        assertEquals(31.4077, t.gpsLatitudeDeg, 1e-9)
        assertEquals(121.4737, t.gpsLongitudeDeg, 1e-9)
        assertEquals(123, t.gpsGroundspeed)
        assertEquals(12.3, t.gpsGroundspeedKmh, 1e-9)
        assertEquals(27045, t.gpsHeading)
        assertEquals(270.45, t.gpsHeadingDeg, 1e-9)
        assertEquals(1045, t.gpsAltitude)
        assertEquals(45.0, t.gpsAltitudeM, 1e-9)
        assertEquals(11, t.gpsSatellites)

        assertEquals(-1256, t.pitchRaw)
        assertEquals(314, t.rollRaw)
        assertEquals(15700, t.yawRaw)
        assertEquals(-1256 / 10000.0 * 180.0 / Math.PI, t.pitchDeg, 1e-9)
        assertEquals(314 / 10000.0 * 180.0 / Math.PI, t.rollDeg, 1e-9)
        assertEquals(15700 / 10000.0 * 180.0 / Math.PI, t.yawDeg, 1e-9)

        assertEquals("ANGLE", t.flightMode)
        assertEquals(
            listOf(992, 172, 1811, 1500, 1000, 1200, 1300, 1400, 1500, 1600, 1700, 800, 900, 1100, 1000, 1811),
            t.channels
        )
        // active antenna 1 -> RSSI2
        assertEquals(72, t.activeRssi)
    }

    @Test
    fun goldenTelemetryFrameDecodes() {
        val frame = FrameCodec.decode(hexToBytes("01e0008000ff010300040302013a4857f90104033d4ff434120500e993bee8b7af204f4b000000000000000000000000000000a800ea003a0700004004486fb812686a67487b00a56915040b0018fb3a01543d414e474c450000000000000000000000e003ac001307dc05e803b00414057805dc054006a406200384034c04e80313070000c007"))
        assertNotNull(frame)
        assertEquals(Opcodes.TELEMETRY, frame!!.opcode)
        assertEquals(0, frame.seq)
        assertEquals(128, frame.payload.size)
        assertEquals("链路 OK", TelemetryCodec.decode(frame.payload)!!.statusMessage)
    }

    @Test
    fun batteryAndFlagsGoldenVector() {
        val payload = hexToBytes("0c00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000066000000000000001e03000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000")
        assertEquals(128, payload.size)
        val t = TelemetryCodec.decode(payload)!!
        assertEquals(0x0C, t.flags)
        assertFalse(t.linkValid)
        assertFalse(t.elrsValid)
        assertTrue(t.batteryValid)
        assertTrue(t.gpsValid)
        assertFalse(t.attitudeValid)
        assertFalse(t.channelsValid)
        assertFalse(t.moduleConnected)
        assertFalse(t.elrsConnected)
        assertEquals(0, t.mode)
        assertEquals(102, t.batteryVoltageDv)
        assertEquals(10.2, t.batteryVoltageV, 1e-9)
        assertEquals(30, t.batteryRemainingPct)
        assertEquals(3, t.batteryCellCount) // cell count lives at offset 55
        assertEquals(3.4, t.batteryPerCellV!!, 1e-9)
        assertTrue(t.channels.all { it == 0 })
        assertEquals("", t.flightMode)
        assertEquals("", t.statusMessage)
    }

    @Test
    fun signedGpsAndAttitudeFieldsUseTwosComplement() {
        // Negative latitude/longitude, negative pitch/roll/yaw, negative battery current, snr.
        val p = ByteArray(128)
        p[0] = 0x1C // gps + attitude + battery valid
        p[11] = 0x80.toByte() // snr -128
        p[17] = 0x7F // downlink snr +127
        p[46] = 0xCE.toByte(); p[47] = 0xFF.toByte() // voltage_dv = -50
        p[48] = 0xF6.toByte(); p[49] = 0xFF.toByte() // current_da = -10
        p[55] = 0 // cells unknown
        // lat = -123456789, lon = -987654321
        val lat = -123456789
        val lon = -987654321
        p[56] = (lat and 0xFF).toByte(); p[57] = ((lat shr 8) and 0xFF).toByte()
        p[58] = ((lat shr 16) and 0xFF).toByte(); p[59] = ((lat shr 24) and 0xFF).toByte()
        p[60] = (lon and 0xFF).toByte(); p[61] = ((lon shr 8) and 0xFF).toByte()
        p[62] = ((lon shr 16) and 0xFF).toByte(); p[63] = ((lon shr 24) and 0xFF).toByte()
        val pitch = -15708 // ~ -90 deg
        p[72] = (pitch and 0xFF).toByte(); p[73] = ((pitch shr 8) and 0xFF).toByte()
        val roll = 32767
        p[74] = (roll and 0xFF).toByte(); p[75] = ((roll shr 8) and 0xFF).toByte()
        val yaw = -32768
        p[76] = (yaw and 0xFF).toByte(); p[77] = ((yaw shr 8) and 0xFF).toByte()

        val t = TelemetryCodec.decode(p)!!
        assertEquals(-128, t.uplinkSnr)
        assertEquals(127, t.downlinkSnr)
        assertEquals(-50, t.batteryVoltageDv)
        assertEquals(-10, t.batteryCurrentDa)
        assertNull(t.batteryPerCellV)
        assertEquals(-123456789, t.gpsLatitudeE7)
        assertEquals(-987654321, t.gpsLongitudeE7)
        assertEquals(-12.3456789, t.gpsLatitudeDeg, 1e-12)
        assertEquals(-98.7654321, t.gpsLongitudeDeg, 1e-12)
        assertEquals(pitch, t.pitchRaw)
        assertEquals(roll, t.rollRaw)
        assertEquals(yaw, t.yawRaw)
        assertEquals(-90.0, t.pitchDeg, 1e-3)
        assertEquals(-32768 / 10000.0 * 180.0 / Math.PI, t.yawDeg, 1e-9)
    }

    @Test
    fun paddedStringsStopAtFirstNul() {
        val p = ByteArray(128)
        val msg = "HELLO".toByteArray(Charsets.UTF_8)
        msg.copyInto(p, 22)
        p[27] = 0
        p[28] = 'X'.code.toByte() // garbage after NUL must be ignored
        val fm = "ACRO".toByteArray(Charsets.UTF_8)
        fm.copyInto(p, 78)
        // no NUL after ACRO: full remaining region read; it's zero-padded in a real payload
        val t = TelemetryCodec.decode(p)!!
        assertEquals("HELLO", t.statusMessage)
        assertEquals("ACRO", t.flightMode)
    }

    @Test
    fun signedWireRssiIsNormalizedToPositiveMagnitude() {
        // ELRS puts a signed negative int8 on the wire: -48 -> 0xD0 (208), -70 -> 0xBA, -120 -> 0x88.
        assertEquals(48, TelemetryCodec.rssiMagnitude(0xD0))
        assertEquals(70, TelemetryCodec.rssiMagnitude(0xBA))
        assertEquals(120, TelemetryCodec.rssiMagnitude(0x88))
        assertEquals(0, TelemetryCodec.rssiMagnitude(0))
        assertEquals(58, TelemetryCodec.rssiMagnitude(58))
        assertEquals(127, TelemetryCodec.rssiMagnitude(127))

        val p = ByteArray(128)
        p[0] = 0x01
        p[8] = 0xD0.toByte() // -48 raw
        p[9] = 0xBA.toByte() // -70 raw
        p[15] = 0x88.toByte() // -120 raw
        val t = TelemetryCodec.decode(p)!!
        assertEquals(48, t.uplinkRssi1)
        assertEquals(70, t.uplinkRssi2)
        assertEquals(120, t.downlinkRssi)
    }

    @Test
    fun rxModelIdFieldAndMismatchText() {
        val p = ByteArray(128)
        p[2] = 0x04 // model mismatch bit
        p[126] = 5
        val t = TelemetryCodec.decode(p)!!
        assertTrue(t.elrsModelMismatch)
        assertEquals(5, t.rxModelIdRaw)
        assertEquals("5", t.rxModelIdText)

        p[126] = Telemetry.RX_MODEL_ID_OFF.toByte()
        assertEquals("Off", TelemetryCodec.decode(p)!!.rxModelIdText)

        p[126] = Telemetry.RX_MODEL_ID_UNKNOWN.toByte()
        assertNull(TelemetryCodec.decode(p)!!.rxModelIdText)
    }

    @Test
    fun wrongPayloadLengthsAreRejected() {
        val good = hexToBytes(golden)
        assertNull(TelemetryCodec.decode(ByteArray(0)))
        assertNull(TelemetryCodec.decode(ByteArray(127)))
        assertNull(TelemetryCodec.decode(good.copyOfRange(0, 127)))
        assertNull(TelemetryCodec.decode(good + byteArrayOf(0)))
    }

    @Test
    fun channelValuesAreLittleEndianAtOffset94() {
        val p = ByteArray(128)
        val values = (0 until 15).map { 172 + it * 100 } + 1811
        for (i in 0 until 16) {
            val v = values[i]
            p[94 + i * 2] = (v and 0xFF).toByte()
            p[95 + i * 2] = ((v shr 8) and 0xFF).toByte()
        }
        val t = TelemetryCodec.decode(p)!!
        assertEquals(values, t.channels)
        // reserved bytes 126..127 must not be read as a 17th channel
        p[126] = 0x7F; p[127] = 0x7F
        assertEquals(16, TelemetryCodec.decode(p)!!.channels.size)
        assertEquals(1811, TelemetryCodec.decode(p)!!.channels.max())
        assertTrue(abs(t.pitchDeg) < 1e-12)
    }
}
