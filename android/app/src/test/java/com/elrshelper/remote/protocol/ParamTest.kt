package com.elrshelper.remote.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class ParamTest {

    // ---- Golden descriptor payloads (PARAM_RESP, status 0) ----

    private val selectHex = "00ee050209000000000100000002000000000000000300000000000000000000000000000000000000000000000c4f757470757420506f776572026d57150031306d573b32356d573b3130306d573b3530306d57"
    private val int16Hex = "00ee060203000000000a0000002efbffff30f8ffffd00700000000000000000000000000000000000000000000045472696d0275730000"
    private val floatHex = "00ee07020802000000000000000000484100000000000000000000000000004841000048c20000484200000000044761696e0264420000"
    private val stringHex = "00ee08000a0021000000000000000000000000000000000000000000000000000000000000000000000000000009576946692053534944000b00454c52532d48656c706572"
    private val commandHex = "00ee09000d000000000000000000000000000000000000000000000000000000000000000000000000000000000442696e64000d0053746172742062696e64696e67"
    private val folderHex = "00ee02000b0000000000000000000000000000000000000000000000000000000000000000000000000000000005526164696f000000"
    private val hiddenInfoHex = "00ee0a008c0000000000000000000000000000000000000000000000000000000000000000000000000000000003554944000500312d322d33"
    private val uint32Hex = "00ee0b00040000000000000000010000f000000000ffffffff00000000000000000000000000000000000000000653657269616c000000"
    private val uint8RangeHex = "00ee0c00000000000001000000140000000a00000032000000000000000000000000000000000000000000000005506f776572026d570000"

    private fun ok(hex: String): ParamDescriptor {
        val parsed = ParamResponseCodec.parse(hexToBytes(hex))
        assertTrue("expected Ok for $hex", parsed is ParamResponse.Ok)
        return (parsed as ParamResponse.Ok).descriptor
    }

    @Test
    fun decodeSelectDescriptorGolden() {
        val d = ok(selectHex)
        assertEquals(0xEE, d.deviceId)
        assertEquals(5, d.fieldId)
        assertEquals(2, d.parentId)
        assertEquals(9, d.typeCode)
        assertEquals(ParamType.SELECT, d.type)
        assertFalse(d.hidden)
        assertEquals(0, d.decimals)
        assertEquals(1, d.step)
        assertEquals(2L, d.value)
        assertEquals(0, d.min)
        assertEquals(3, d.max)
        assertEquals("Output Power", d.name)
        assertEquals("mW", d.unit)
        assertEquals("10mW;25mW;100mW;500mW", d.text)
        assertEquals(listOf("10mW", "25mW", "100mW", "500mW"), d.selectOptions())
        assertEquals(2, d.selectIndex())
        assertEquals("100mW", d.displayValue())
        assertTrue(d.isEditable)
        assertArrayEquals(byteArrayOf(0x02), ParamCodec.encodeSelect(d, 2))
        assertArrayEquals(byteArrayOf(0x00), ParamCodec.encodeSelect(d, 0))
        assertArrayEquals(byteArrayOf(0x03), ParamCodec.encodeSelect(d, 3))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeSelect(d, 4) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeSelect(d, -1) }
    }

    @Test
    fun decodeInt16DescriptorGoldenAndSignExtension() {
        val d = ok(int16Hex)
        assertEquals(ParamType.INT16, d.type)
        assertEquals(6, d.fieldId)
        assertEquals(0xFFFFFB2EL, d.value)
        assertEquals(-1234L, d.intValue())
        assertEquals(-2000, d.min)
        assertEquals(2000, d.max)
        assertEquals(10, d.step)
        assertEquals("Trim", d.name)
        assertEquals("us", d.unit)
        assertEquals("", d.text)
        assertEquals("-1234", d.displayValue())
        assertEquals(-2000L..2000L, ParamCodec.intRange(d))
        assertArrayEquals(hexToBytes("fb2e"), ParamCodec.encodeInt(d, -1234))
        assertArrayEquals(hexToBytes("fbd0"), ParamCodec.encodeInt(d, -1072))
        assertArrayEquals(hexToBytes("07d0"), ParamCodec.encodeInt(d, 2000))
        assertArrayEquals(hexToBytes("f830"), ParamCodec.encodeInt(d, -2000))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, 2001) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, -2001) }
    }

    @Test
    fun decodeFloatDescriptorGolden() {
        val d = ok(floatHex)
        assertEquals(ParamType.FLOAT, d.type)
        assertEquals(7, d.fieldId)
        assertEquals(2, d.decimals)
        assertEquals(12.5f, d.floatValue, 0f)
        assertEquals(-50.0f, d.floatMin, 0f)
        assertEquals(50.0f, d.floatMax, 0f)
        assertEquals(0.0f, d.floatDefault, 0f)
        assertEquals("Gain", d.name)
        assertEquals("dB", d.unit)
        assertEquals("12.50", d.displayValue())
        // decimals=2 -> fixed-point int32: 12.5 -> 1250 = 0x000004E2
        assertArrayEquals(hexToBytes("000004e2"), ParamCodec.encodeFloat(d, 12.5f))
        assertArrayEquals(hexToBytes("fffffb1e"), ParamCodec.encodeFloat(d, -12.5f))
        assertArrayEquals(hexToBytes("00001388"), ParamCodec.encodeFloat(d, 50.0f))
        assertArrayEquals(hexToBytes("ffffec78"), ParamCodec.encodeFloat(d, -50.0f))
        assertArrayEquals(hexToBytes("00000000"), ParamCodec.encodeFloat(d, 0.0f))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeFloat(d, 50.0001f) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeFloat(d, -50.0001f) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeFloat(d, Float.NaN) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeFloat(d, Float.POSITIVE_INFINITY) }
    }

    @Test
    fun floatWithoutUsableRangeAcceptsAnyFiniteValue() {
        val unlimited = descriptor(ParamType.FLOAT, floatMin = 0f, floatMax = 0f)
        assertNull(ParamCodec.floatRange(unlimited))
        assertArrayEquals(hexToBytes("000003e8"), ParamCodec.encodeFloat(unlimited, 1000.0f))
        val inverted = descriptor(ParamType.FLOAT, floatMin = 10f, floatMax = -10f)
        assertNull(ParamCodec.floatRange(inverted))
        assertArrayEquals(hexToBytes("ffffff9c"), ParamCodec.encodeFloat(inverted, -100.0f))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeFloat(unlimited, Float.NaN) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeFloat(unlimited, Float.MAX_VALUE) }
    }

    @Test
    fun floatEncodingIsFixedPointNotIeeeBits() {
        // 1.0 with decimals=0 is 1 (00000001), not 0x3f800000 (IEEE bits).
        assertArrayEquals(hexToBytes("00000001"), ParamCodec.encodeFloat(descriptor(ParamType.FLOAT, decimals = 0), 1.0f))
        assertArrayEquals(hexToBytes("fffffffe"), ParamCodec.encodeFloat(descriptor(ParamType.FLOAT, decimals = 0), -2.0f))
        assertArrayEquals(hexToBytes("ffffffe7"), ParamCodec.encodeFloat(descriptor(ParamType.FLOAT, decimals = 1), -2.5f))
        assertArrayEquals(hexToBytes("0000000d"), ParamCodec.encodeFloat(descriptor(ParamType.FLOAT, decimals = 0), 12.6f))
    }

    @Test
    fun decodeStringDescriptorGoldenAndEncodeRules() {
        val d = ok(stringHex)
        assertEquals(ParamType.STRING, d.type)
        assertEquals(8, d.fieldId)
        assertEquals(33, d.stringMaxLen)
        assertEquals("WiFi SSID", d.name)
        assertEquals("ELRS-Helper", d.text)
        assertEquals("ELRS-Helper", d.displayValue())

        assertArrayEquals("ELRS-Helper\u0000".toByteArray(Charsets.UTF_8), ParamCodec.encodeString(d.text, d.stringMaxLen))
        assertArrayEquals(byteArrayOf(0), ParamCodec.encodeString("", 33))

        // 33-byte limit including NUL -> 32 ASCII bytes max
        val thirtyTwo = "A".repeat(32)
        assertEquals(33, ParamCodec.encodeString(thirtyTwo, 33).size)
        assertEquals(0, ParamCodec.encodeString(thirtyTwo, 33).last().toInt())
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeString("A".repeat(33), 33) }

        // Absolute 57-byte wire limit including NUL
        assertEquals(57, ParamCodec.encodeString("B".repeat(56), 57).size)
        assertEquals(57, ParamCodec.encodeString("B".repeat(56), 0).size) // 0 -> default 57
        assertEquals(57, ParamCodec.encodeString("B".repeat(56), 200).size) // clamp to 57
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeString("B".repeat(57), 57) }

        // UTF-8 multi-byte characters count by bytes: each Chinese char is 3 bytes
        val eighteen = "链".repeat(18) // 54 bytes + NUL = 55 <= 57
        val encoded = ParamCodec.encodeString(eighteen, 57)
        assertEquals(55, encoded.size)
        assertEquals(0, encoded.last().toInt())
        assertEquals(eighteen, String(encoded, 0, encoded.size - 1, Charsets.UTF_8))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeString("链".repeat(19), 57) } // 57+1 > 57
        // stringMaxLen limit also applies in bytes
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeString("链路", 6) } // 6 bytes + NUL > 6
        assertEquals(7, ParamCodec.encodeString("链路", 7).size)
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeString("a\u0000b", 33) }
    }

    @Test
    fun decodeCommandFolderInfoAndHiddenDescriptors() {
        val cmd = ok(commandHex)
        assertEquals(ParamType.COMMAND, cmd.type)
        assertEquals(9, cmd.fieldId)
        assertEquals("Bind", cmd.name)
        assertEquals("Start binding", cmd.text)
        assertEquals(0, cmd.commandStatus())
        assertTrue(cmd.isEditable)
        assertArrayEquals(byteArrayOf(0x04), ParamCodec.encodeCommand())

        val folder = ok(folderHex)
        assertEquals(ParamType.FOLDER, folder.type)
        assertEquals(11, folder.typeCode)
        assertEquals(2, folder.fieldId)
        assertEquals("Radio", folder.name)
        assertFalse(folder.isEditable)
        assertEquals("", folder.displayValue())

        val hidden = ok(hiddenInfoHex)
        assertEquals(ParamType.INFO, hidden.type)
        assertEquals(12, hidden.typeCode)
        assertTrue(hidden.hidden) // bit7 of type byte 0x8C
        assertEquals("UID", hidden.name)
        assertEquals("1-2-3", hidden.text)
        assertEquals("1-2-3", hidden.displayValue())
        assertFalse(hidden.isEditable)
    }

    @Test
    fun unsigned32AndNegativeMinMaxEncoding() {
        val d = ok(uint32Hex)
        assertEquals(ParamType.UINT32, d.type)
        assertEquals(0xF0000001L, d.value)
        assertEquals(4026531841L, d.intValue())
        assertEquals("4026531841", d.displayValue())
        assertEquals(-1, d.max) // raw i32; interpreted as 0xFFFFFFFF for unsigned types
        assertEquals(0L..4294967295L, ParamCodec.intRange(d))
        assertArrayEquals(hexToBytes("f0000001"), ParamCodec.encodeInt(d, 4026531841L))
        assertArrayEquals(hexToBytes("ffffffff"), ParamCodec.encodeInt(d, 4294967295L))
        assertArrayEquals(hexToBytes("00000000"), ParamCodec.encodeInt(d, 0L))
        assertArrayEquals(hexToBytes("7fffffff"), ParamCodec.encodeInt(d, 2147483647L))
        assertArrayEquals(hexToBytes("80000000"), ParamCodec.encodeInt(d, 2147483648L))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, 4294967296L) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, -1L) }
    }

    @Test
    fun uint8DescriptorRangeIsEnforced() {
        val d = ok(uint8RangeHex)
        assertEquals(ParamType.UINT8, d.type)
        assertEquals(20, d.intValue())
        assertEquals(10L..50L, ParamCodec.intRange(d))
        assertEquals("20", d.displayValue())
        assertArrayEquals(byteArrayOf(10), ParamCodec.encodeInt(d, 10))
        assertArrayEquals(byteArrayOf(50), ParamCodec.encodeInt(d, 50))
        assertArrayEquals(byteArrayOf(0xFF.toByte()), ParamCodec.encodeInt(d.copy(min = 0, max = 255), 255))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, 9) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, 51) }
    }

    @Test
    fun int8SignHandlingAndTypeBounds() {
        val d = descriptor(ParamType.INT8, value = 0xFB, min = -128, max = 127) // -5
        assertEquals(-5L, d.intValue())
        assertEquals("-5", d.displayValue())
        assertArrayEquals(byteArrayOf(0xFB.toByte()), ParamCodec.encodeInt(d, -5))
        assertArrayEquals(byteArrayOf(0x80.toByte()), ParamCodec.encodeInt(d, -128))
        assertArrayEquals(byteArrayOf(0x7F), ParamCodec.encodeInt(d, 127))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, 128) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(d, -129) }

        val u8 = descriptor(ParamType.UINT8, value = 0xFE, min = 0, max = 255)
        assertEquals(254L, u8.intValue())
        assertArrayEquals(byteArrayOf(0xFE.toByte()), ParamCodec.encodeInt(u8, 254))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(u8, 256) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(u8, -1) }
    }

    @Test
    fun uint16Int32AndZeroRangeFallbacks() {
        val u16 = descriptor(ParamType.UINT16, value = 0xFFFF, min = 0, max = 65535)
        assertEquals(65535L, u16.intValue())
        assertArrayEquals(hexToBytes("ffff"), ParamCodec.encodeInt(u16, 65535))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(u16, 65536) }

        val i32 = descriptor(ParamType.INT32, value = 0xFFFFFFFE, min = Int.MIN_VALUE, max = Int.MAX_VALUE)
        assertEquals(-2L, i32.intValue())
        assertArrayEquals(hexToBytes("fffffffe"), ParamCodec.encodeInt(i32, -2))
        assertArrayEquals(hexToBytes("80000000"), ParamCodec.encodeInt(i32, Int.MIN_VALUE.toLong()))
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.encodeInt(i32, Int.MAX_VALUE + 1L) }

        // min == max == 0 means "range not provided" -> fall back to the type range
        val unset = descriptor(ParamType.UINT16, min = 0, max = 0)
        assertEquals(0L..65535L, ParamCodec.intRange(unset))
        // Descriptor range wider than the type is intersected with the type range
        val wide = descriptor(ParamType.UINT8, min = -10, max = 9999)
        assertEquals(0L..255L, ParamCodec.intRange(wide))
        // Descriptor range outside the type range falls back to the type range
        val outside = descriptor(ParamType.UINT8, min = 300, max = 400)
        assertEquals(0L..255L, ParamCodec.intRange(outside))
        // Non-numeric descriptors have no integer range
        assertNull(ParamCodec.intRange(descriptor(ParamType.FLOAT)))
        assertThrows(IllegalArgumentException::class.java) {
            ParamCodec.encodeInt(descriptor(ParamType.FLOAT), 1L)
        }
        assertThrows(IllegalArgumentException::class.java) {
            ParamCodec.encodeFloat(descriptor(ParamType.UINT8), 1.0f)
        }
    }

    @Test
    fun writeAndGetPayloadBuilders() {
        assertArrayEquals(hexToBytes("ee03"), ParamCodec.getParamPayload(0xEE, 3))
        assertArrayEquals(
            hexToBytes("ee0a0500454c525300"),
            ParamCodec.writeParamPayload(0xEE, 0x0A, ParamCodec.encodeString("ELRS", 33))
        )
        assertArrayEquals(
            hexToBytes("ee07020005dc"),
            ParamCodec.writeParamPayload(0xEE, 7, ParamCodec.encodeInt(descriptor(ParamType.UINT16, min = 0, max = 3000), 1500))
        )
        // VL is u16 little-endian
        val big = ParamCodec.writeParamPayload(0xEE, 1, ByteArray(57) { 0x41 })
        assertEquals(61, big.size)
        assertEquals(57, big[2].toInt() and 0xFF)
        assertEquals(0, big[3].toInt())
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.writeParamPayload(0xEE, 1, ByteArray(0)) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.writeParamPayload(0xEE, 1, ByteArray(58)) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.writeParamPayload(256, 1, byteArrayOf(1)) }
        assertThrows(IllegalArgumentException::class.java) { ParamCodec.writeParamPayload(0xEE, 256, byteArrayOf(1)) }
    }

    @Test
    fun paramResponseErrorStatusesAndTruncation() {
        assertEquals(ParamResponse.Error(1), ParamResponseCodec.parse(byteArrayOf(1)))
        assertEquals(ParamResponse.Error(3), ParamResponseCodec.parse(byteArrayOf(3)))
        assertEquals(ParamResponse.Error(4), ParamResponseCodec.parse(byteArrayOf(4, 0xEE.toByte(), 1)))
        assertEquals(ParamResponse.Error(5), ParamResponseCodec.parse(byteArrayOf(5)))
        assertNull(ParamResponseCodec.parse(ByteArray(0)))

        val good = hexToBytes(selectHex)
        assertNull(ParamResponseCodec.parse(good.copyOfRange(0, good.size - 1))) // truncated text
        assertNull(ParamResponseCodec.parse(good.copyOfRange(0, 48))) // truncated fixed header
        assertNull(ParamResponseCodec.parse(good + byteArrayOf(0))) // trailing byte
        // Invalid name length > 31
        assertNull(ParamResponseCodec.parse(good.copyOf().also { it[45] = 32 }))
        // Unit length is now allowed up to 16 bytes (ELRS " (ID: 00)" is 9).
        assertNull(ParamResponseCodec.parse(good.copyOf().also { it[46 + 12] = 17 }))
        // A 9-byte unit (" (ID: 00)") parses cleanly when lengths are updated.
        val withUnit = buildDescriptorWithUnit(" (ID: 00)")
        val parsedUnit = ParamResponseCodec.parse(withUnit) as ParamResponse.Ok
        assertEquals(" (ID: 00)", parsedUnit.descriptor.unit)
        val with16 = buildDescriptorWithUnit("0123456789ABCDEF")
        assertEquals("0123456789ABCDEF", (ParamResponseCodec.parse(with16) as ParamResponse.Ok).descriptor.unit)
        assertNull(ParamResponseCodec.parse(buildDescriptorWithUnit("0123456789ABCDEFG")))
        // Invalid text length > 320
        val badTextLen = good.copyOf()
        badTextLen[47 + 12 + 2] = 0x41
        badTextLen[48 + 12 + 2] = 0x01 // 0x0141 = 321
        assertNull(ParamResponseCodec.parse(badTextLen))
    }

    @Test
    fun displayAndFormattingHelpers() {
        assertEquals("12.50", ParamCodec.formatFloat(12.5f, 2))
        assertEquals("12.5", ParamCodec.formatFloat(12.5f, 1))
        assertEquals("13", ParamCodec.formatFloat(12.6f, 0))
        assertEquals("0.0", ParamCodec.formatFloat(-0.0f, 1))
        assertEquals("NaN", ParamCodec.formatFloat(Float.NaN, 2))

        val unknown = descriptor(ParamType.SELECT, text = "", value = 0)
        assertEquals(emptyList<String>(), unknown.selectOptions())
        assertEquals("#0", unknown.displayValue())
        val sel = descriptor(ParamType.SELECT, text = "A;B;C", value = 9)
        assertEquals("#9", sel.displayValue()) // out-of-range index falls back to #index
        val emptyOpts = descriptor(ParamType.SELECT, text = "A;", value = 1)
        assertEquals(listOf("A", ""), emptyOpts.selectOptions())
    }

    private fun buildDescriptorWithUnit(unit: String): ByteArray {
        val name = "Model Match".toByteArray(Charsets.UTF_8)
        val unitBytes = unit.toByteArray(Charsets.UTF_8)
        val text = "Off;On".toByteArray(Charsets.UTF_8)
        val out = ByteArray(49 + name.size + unitBytes.size + text.size)
        out[0] = 0
        out[1] = 0xEE.toByte()
        out[2] = 5
        out[3] = 0
        out[4] = ParamType.SELECT.code.toByte()
        out[45] = name.size.toByte()
        name.copyInto(out, 46)
        out[46 + name.size] = unitBytes.size.toByte()
        unitBytes.copyInto(out, 47 + name.size)
        val ltOff = 47 + name.size + unitBytes.size
        out[ltOff] = (text.size and 0xFF).toByte()
        out[ltOff + 1] = ((text.size shr 8) and 0xFF).toByte()
        text.copyInto(out, ltOff + 2)
        return out
    }
}
