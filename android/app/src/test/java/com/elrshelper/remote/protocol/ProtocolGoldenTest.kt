package com.elrshelper.remote.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Golden vectors were produced by an independent reference implementation of
 * docs/ble-protocol.md (see the protocol spec tables) and are hard-coded here.
 */
class ProtocolGoldenTest {

    // ---- CRC-16/CCITT-FALSE ----

    @Test
    fun crc16_checkValue() {
        assertEquals(0x29B1, Crc16.ccittFalse("123456789".toByteArray(Charsets.US_ASCII)))
        assertEquals(0xFFFF, Crc16.ccittFalse(ByteArray(0)))
    }

    @Test
    fun crc16_offsetAndLengthSliceMatchesFullComputation() {
        val data = hexToBytes("01012a0000ee8c010301040040e201001816")
        val slice = Crc16.ccittFalse(data, 7, data.size - 7)
        assertEquals(Crc16.ccittFalse(data.copyOfRange(7, data.size)), slice)
        assertEquals(slice, Crc16.ccittFalse(hexToBytes("010301040040e201001816")))
        val full = Crc16.ccittFalse(data)
        assertTrue(full in 0..0xFFFF)
        assertTrue(full != slice)
    }

    // ---- Frame golden vectors ----

    @Test
    fun pingFrameGoldenVector() {
        val frame = FrameCodec.encode(Opcodes.PING, 0x2A, ByteArray(0))
        assertEquals("01012a0000ee8c", frame.toHex())
        val decoded = FrameCodec.decode(frame)
        assertNotNull(decoded)
        assertEquals(Opcodes.PING, decoded!!.opcode)
        assertEquals(0x2A, decoded.seq)
        assertEquals(0, decoded.payload.size)
    }

    @Test
    fun authFrameGoldenVector() {
        val payload = RequestPayloads.auth(ProtocolConstants.DEFAULT_PIN)
        assertArrayEquals(hexToBytes("40e20100"), payload)
        assertEquals("010301040040e201001816", FrameCodec.encode(Opcodes.AUTH, 1, payload).toHex())
    }

    @Test
    fun controlFramesGoldenVectors() {
        assertEquals("0102070000a5d3", FrameCodec.encode(Opcodes.GET_STATUS, 7, ByteArray(0)).toHex())
        assertEquals("01100500000a4b", FrameCodec.encode(Opcodes.ENTER_CONFIG, 5, ByteArray(0)).toHex())
        assertEquals("0111060000ee64", FrameCodec.encode(Opcodes.EXIT_CONFIG, 6, ByteArray(0)).toHex())
        assertEquals("0120090200ee036d3a", FrameCodec.encode(Opcodes.GET_PARAM, 9, hexToBytes("ee03")).toHex())
        assertEquals("01221000001822", FrameCodec.encode(Opcodes.RELOAD_PARAMS, 0x10, ByteArray(0)).toHex())
    }

    @Test
    fun writeParamFramesGoldenVectors() {
        // UINT16 1500 = 0x05DC big-endian
        val u16 = RequestPayloads.writeParam(0xEE, 7, ParamCodec.encodeInt(descriptor(ParamType.UINT16, min = 0, max = 3000), 1500))
        assertArrayEquals(hexToBytes("ee07020005dc"), u16)
        assertEquals("01210a0600ee07020005dc7e41", FrameCodec.encode(Opcodes.WRITE_PARAM, 0x0A, u16).toHex())

        // INT16 -1234 = 0xFB2E big-endian
        val i16 = RequestPayloads.writeParam(0xEE, 8, ParamCodec.encodeInt(descriptor(ParamType.INT16, min = -2000, max = 2000), -1234))
        assertArrayEquals(hexToBytes("ee080200fb2e"), i16)
        assertEquals("01210b0600ee080200fb2e3730", FrameCodec.encode(Opcodes.WRITE_PARAM, 0x0B, i16).toHex())

        // FLOAT 12.5 with decimals=2 -> fixed-point int32 1250 = 0x000004E2 big-endian
        val f32 = RequestPayloads.writeParam(
            0xEE, 9,
            ParamCodec.encodeFloat(
                descriptor(ParamType.FLOAT, decimals = 2, floatMin = -50f, floatMax = 50f),
                12.5f
            )
        )
        assertArrayEquals(hexToBytes("ee090400000004e2"), f32)
        assertEquals("01210c0800ee090400000004e2d56b", FrameCodec.encode(Opcodes.WRITE_PARAM, 0x0C, f32).toHex())

        // STRING "ELRS" + NUL
        val str = RequestPayloads.writeParam(0xEE, 0x0A, ParamCodec.encodeString("ELRS", 33))
        assertArrayEquals(hexToBytes("ee0a0500454c525300"), str)
        assertEquals("01210d0900ee0a0500454c5253002671", FrameCodec.encode(Opcodes.WRITE_PARAM, 0x0D, str).toHex())

        // SELECT index 2
        val select = RequestPayloads.writeParam(0xEE, 5, byteArrayOf(2))
        assertArrayEquals(hexToBytes("ee05010002"), select)
        assertEquals("01210e0500ee05010002867a", FrameCodec.encode(Opcodes.WRITE_PARAM, 0x0E, select).toHex())

        // COMMAND confirm 0x04
        val cmd = RequestPayloads.writeParam(0xEE, 9, ParamCodec.encodeCommand())
        assertArrayEquals(hexToBytes("ee09010004"), cmd)
        assertEquals("01210f0500ee09010004a112", FrameCodec.encode(Opcodes.WRITE_PARAM, 0x0F, cmd).toHex())
    }

    // ---- 50-byte payload -> 4 chunks golden vector ----

    @Test
    fun fiftyByteFrameSplitsIntoFourGoldenChunks() {
        val payload = ByteArray(50) { it.toByte() }
        val frame = FrameCodec.encode(Opcodes.WRITE_PARAM, 0x21, payload)
        assertEquals(
            "0121213200000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f3031855c",
            frame.toHex()
        )
        val chunks = ChunkCodec.split(frame, 0x17)
        val expected = listOf(
            "a51700040121213200000102030405060708090a",
            "a51701040b0c0d0e0f101112131415161718191a",
            "a51702041b1c1d1e1f202122232425262728292a",
            "a51703042b2c2d2e2f3031855c"
        )
        assertEquals(expected, chunks.map { it.toHex() })
        assertEquals(listOf(20, 20, 20, 13), chunks.map { it.size }) // 57-byte frame = 3*16 + 9 data bytes

        val reassembler = ChunkReassembler()
        assertNull(reassembler.add(chunks[0]))
        assertNull(reassembler.add(chunks[1]))
        assertNull(reassembler.add(chunks[2]))
        val assembled = reassembler.add(chunks[3])
        assertNotNull(assembled)
        assertArrayEquals(frame, assembled)
        val decoded = FrameCodec.decode(assembled!!)
        assertEquals(0x21, decoded!!.seq)
        assertArrayEquals(payload, decoded.payload)
        assertTrue(!reassembler.inProgress)
    }

    // ---- 502-byte payload (max) golden vector ----

    @Test
    fun maxPayloadFrameUsesThirtyTwoChunks() {
        val payload = ByteArray(502) { 0x5A }
        val frame = FrameCodec.encode(Opcodes.TELEMETRY, 0, payload)
        assertEquals(509, frame.size) // 5-byte header + 502-byte payload + 2-byte CRC (end offset 7 + N)
        assertEquals("01e000f6015a5a5a5a5a5a5a5a5a5a5a", frame.copyOfRange(0, 16).toHex())
        assertEquals("5a5a5a5a5a5a5a5a5a5a5a5a5a5a58aa", frame.copyOfRange(frame.size - 16, frame.size).toHex())
        assertEquals("58aa", frame.copyOfRange(frame.size - 2, frame.size).toHex())

        val chunks = ChunkCodec.split(frame, 0xFF)
        assertEquals(32, chunks.size)
        assertEquals("a5ff002001e000f6015a5a5a5a5a5a5a5a5a5a5a", chunks.first().toHex())
        assertEquals("a5ff1f205a5a5a5a5a5a5a5a5a5a5a58aa", chunks.last().toHex())
        assertEquals(20, chunks.first().size)
        assertEquals(17, chunks.last().size) // 4 header + 13 data bytes

        val reassembler = ChunkReassembler()
        var result: ByteArray? = null
        for (c in chunks) result = reassembler.add(c) ?: result
        assertArrayEquals(frame, result)
    }

    // ---- Frame validation ----

    @Test
    fun decodeRejectsBadVersionLengthAndCrc() {
        val good = FrameCodec.encode(Opcodes.PING, 1, hexToBytes("0102"))
        assertNotNull(FrameCodec.decode(good))

        val badVersion = good.copyOf().also { it[0] = 0x02 }
        assertNull(FrameCodec.decode(badVersion))

        val badCrc = good.copyOf().also { it[it.size - 1] = (it[it.size - 1].toInt() xor 0xFF).toByte() }
        assertNull(FrameCodec.decode(badCrc))

        val trailing = good + byteArrayOf(0x00)
        assertNull(FrameCodec.decode(trailing))

        val truncated = good.copyOf(good.size - 1)
        assertNull(FrameCodec.decode(truncated))

        // Declared payload length larger than actual bytes
        val badLen = good.copyOf().also { it[3] = (it[3] + 1).toByte() }
        assertNull(FrameCodec.decode(badLen))

        assertNull(FrameCodec.decode(ByteArray(0)))
        assertNull(FrameCodec.decode(ByteArray(7)))
    }

    @Test
    fun encodeRejectsOversizedPayloadAndBadFields() {
        assertThrows(IllegalArgumentException::class.java) {
            FrameCodec.encode(Opcodes.WRITE_PARAM, 1, ByteArray(503))
        }
        assertEquals(509, FrameCodec.encode(Opcodes.WRITE_PARAM, 1, ByteArray(502)).size)
        assertThrows(IllegalArgumentException::class.java) { FrameCodec.encode(256, 1, ByteArray(0)) }
        assertThrows(IllegalArgumentException::class.java) { FrameCodec.encode(Opcodes.PING, 256, ByteArray(0)) }
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.split(ByteArray(513), 1) }
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.split(ByteArray(8), 0) }
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.split(ByteArray(8), 256) }
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.split(ByteArray(8), 1, 0) }
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.split(ByteArray(8), 1, 129) }
        assertEquals(1, ChunkCodec.chunkCount(1))
        assertEquals(1, ChunkCodec.chunkCount(16))
        assertEquals(2, ChunkCodec.chunkCount(17))
        assertEquals(32, ChunkCodec.chunkCount(502))
        assertEquals(1, ChunkCodec.chunkCount(128, 128))
        assertEquals(2, ChunkCodec.chunkCount(129, 128))
        assertEquals(4, ChunkCodec.chunkCount(509, 128))
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.chunkCount(100, 1) } // 100 > 32 chunks
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.chunkCount(100, 0) }
        assertThrows(IllegalArgumentException::class.java) { ChunkCodec.chunkCount(100, 129) }
    }

    @Test
    fun splitWithLargeChunksProducesValidHeadersAndRoundTripsOutOfOrder() {
        val frame = ByteArray(300) { i -> (i * 7 + 3).toByte() }
        val chunks = ChunkCodec.split(frame, 0x2B, 128)
        assertEquals(3, chunks.size)
        assertEquals(listOf(132, 132, 48), chunks.map { it.size })
        for ((i, c) in chunks.withIndex()) {
            assertEquals(0xA5, c[0].toInt() and 0xFF)
            assertEquals(0x2B, c[1].toInt() and 0xFF)
            assertEquals(i, c[2].toInt() and 0xFF)
            assertEquals(3, c[3].toInt() and 0xFF)
        }
        val r = ChunkReassembler()
        assertNull(r.add(chunks[2]))
        assertNull(r.add(chunks[0]))
        assertArrayEquals(frame, r.add(chunks[1]))
        assertFalse(r.inProgress)
    }

    // ---- Chunk reassembly rules ----

    private fun chunk(msgId: Int, index: Int, count: Int, vararg data: Int): ByteArray =
        byteArrayOf(0xA5.toByte(), msgId.toByte(), index.toByte(), count.toByte(), *data.map { it.toByte() }.toByteArray())

    @Test
    fun reassemblerHandlesOutOfOrderAndDuplicates() {
        val r = ChunkReassembler()
        assertNull(r.add(chunk(7, 2, 3, 5, 6)))
        assertNull(r.add(chunk(7, 0, 3, 1, 2)))
        // duplicate index 0 is ignored and does not advance completion
        assertNull(r.add(chunk(7, 0, 3, 0xAA, 0xBB)))
        val frame = r.add(chunk(7, 1, 3, 3, 4))
        assertArrayEquals(byteArrayOf(1, 2, 3, 4, 5, 6), frame)
        assertTrue(!r.inProgress)
    }

    @Test
    fun reassemblerDropsOldFrameWhenDifferentMsgIdArrives() {
        val r = ChunkReassembler()
        assertNull(r.add(chunk(1, 0, 2, 1, 2)))
        // New msg id 2 starts at chunk 1 (old partial msg id 1 must be dropped)
        assertNull(r.add(chunk(2, 1, 2, 4, 5)))
        val frame = r.add(chunk(2, 0, 2, 7, 8))
        assertArrayEquals(byteArrayOf(7, 8, 4, 5), frame)
    }

    @Test
    fun reassemblerRestartsWithNewCountForSameMsgId() {
        val r = ChunkReassembler()
        assertNull(r.add(chunk(3, 0, 2, 1, 2)))
        // Same msg id but a different chunk count: old partial is dropped and restarted at this chunk.
        val frame = r.add(chunk(3, 0, 1, 4, 2))
        assertArrayEquals(byteArrayOf(4, 2), frame)
        assertTrue(!r.inProgress)
    }

    @Test
    fun reassemblerIgnoresInvalidChunks() {
        val r = ChunkReassembler()
        assertNull(r.add(byteArrayOf(0x00, 1, 0, 1, 9))) // bad marker
        assertNull(r.add(byteArrayOf(0xA5.toByte(), 1, 0))) // too short
        assertNull(r.add(ByteArray(133).also { it[0] = 0xA5.toByte(); it[1] = 1; it[2] = 0; it[3] = 1 })) // > 132 total
        assertNull(r.add(chunk(0, 0, 1, 9))) // msg id 0 invalid
        assertNull(r.add(chunk(1, 0, 0, 9))) // count 0 invalid
        assertNull(r.add(chunk(1, 2, 2, 9))) // index >= count
        assertNull(r.add(chunk(1, 0, 33, 9))) // > 32 chunks cannot fit in 512 bytes
        assertTrue(!r.inProgress)
        // A valid chunk still works afterwards.
        assertArrayEquals(byteArrayOf(1, 2), r.add(chunk(1, 0, 1, 1, 2)))
    }

    @Test
    fun reassemblerAcceptsHeaderOnlyChunkAsEmptyFrame() {
        val r = ChunkReassembler()
        // A 4-byte chunk (header only) is legal per the 4..132 length rule.
        val frame = r.add(chunk(9, 0, 1))
        assertNotNull(frame)
        assertEquals(0, frame!!.size)
        assertTrue(!r.inProgress)
    }

    @Test
    fun reassemblerDropsDuplicateSingleChunkNotification() {
        val r = ChunkReassembler()
        val single = chunk(21, 0, 1, 1, 2, 3)
        assertArrayEquals(byteArrayOf(1, 2, 3), r.add(single))
        // A vendor stack may deliver the exact same notification twice.
        assertNull(r.add(single))
        // A genuinely different single-chunk payload (even reusing the id) is accepted.
        val next = chunk(21, 0, 1, 4, 5, 6)
        assertArrayEquals(byteArrayOf(4, 5, 6), r.add(next))
    }

    @Test
    fun reassemblerAcceptsLargeChunksUpTo132AndRejectsOversizedFrames() {
        val r = ChunkReassembler()
        // 132-byte chunk = 4-byte header + 128 data bytes is valid; 133 bytes is not.
        val data = ByteArray(128) { i -> (i + 1).toByte() }
        val big = byteArrayOf(0xA5.toByte(), 12, 0, 1) + data
        assertArrayEquals(data, r.add(big))
        assertNull(r.add(big + byteArrayOf(0)))

        // 5 chunks x 128 data bytes = 640 > 512: rejected and state reset.
        val r2 = ChunkReassembler()
        for (i in 0 until 4) {
            assertNull(r2.add(byteArrayOf(0xA5.toByte(), 13, i.toByte(), 5) + ByteArray(128)))
        }
        assertNull(r2.add(byteArrayOf(0xA5.toByte(), 13, 4, 5) + ByteArray(128)))
        assertTrue(!r2.inProgress)
        // A 21-byte chunk (17 data bytes) is accepted after negotiation.
        val legacyOversize = byteArrayOf(0xA5.toByte(), 14, 0, 1) + ByteArray(17) { 0x33 }
        assertArrayEquals(ByteArray(17) { 0x33 }, r.add(legacyOversize))
    }
}
