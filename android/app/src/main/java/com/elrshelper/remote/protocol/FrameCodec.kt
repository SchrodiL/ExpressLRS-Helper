package com.elrshelper.remote.protocol

/**
 * Logical protocol frame (5-byte header + N payload + 2-byte CRC = 7 + N bytes total):
 *   version(1) | opcode(1) | seq(1) | payloadLen u16 LE | payload | CRC16 u16 LE
 * CRC covers bytes [0, 5 + payloadLen). Total length is 7 + payloadLen.
 */
data class Frame(
    val opcode: Int,
    val seq: Int,
    val payload: ByteArray
) {
    override fun equals(other: Any?): Boolean {
        if (this === other) return true
        if (other !is Frame) return false
        return opcode == other.opcode && seq == other.seq && payload.contentEquals(other.payload)
    }

    override fun hashCode(): Int {
        var result = opcode
        result = 31 * result + seq
        result = 31 * result + payload.contentHashCode()
        return result
    }
}

object FrameCodec {
    /**
     * Build a v1 frame. Throws IllegalArgumentException for invalid opcode/seq or a
     * payload larger than 502 bytes.
     */
    fun encode(opcode: Int, seq: Int, payload: ByteArray): ByteArray {
        require(opcode in 0..255) { "Invalid opcode: $opcode" }
        require(seq in 0..255) { "Invalid seq: $seq" }
        require(payload.size <= ProtocolConstants.MAX_PAYLOAD_SIZE) {
            "Payload too large: ${payload.size}"
        }
        val total = ProtocolConstants.FRAME_HEADER_SIZE + payload.size + ProtocolConstants.FRAME_CRC_SIZE
        val out = ByteArray(total)
        out[0] = ProtocolConstants.FRAME_VERSION.toByte()
        out[1] = opcode.toByte()
        out[2] = seq.toByte()
        Le.putU16(out, 3, payload.size)
        payload.copyInto(out, ProtocolConstants.FRAME_HEADER_SIZE)
        val crc = Crc16.ccittFalse(out, 0, ProtocolConstants.FRAME_HEADER_SIZE + payload.size)
        Le.putU16(out, ProtocolConstants.FRAME_HEADER_SIZE + payload.size, crc)
        return out
    }

    /**
     * Decode and validate a frame. Returns null for a bad version, a payload
     * length mismatch (including trailing bytes) or a CRC mismatch.
     */
    fun decode(bytes: ByteArray): Frame? {
        if (bytes.size < ProtocolConstants.FRAME_HEADER_SIZE + ProtocolConstants.FRAME_CRC_SIZE) return null
        if (Le.u8(bytes, 0) != ProtocolConstants.FRAME_VERSION) return null
        val payloadLen = Le.u16(bytes, 3)
        if (payloadLen > ProtocolConstants.MAX_PAYLOAD_SIZE) return null
        if (bytes.size != ProtocolConstants.FRAME_HEADER_SIZE + payloadLen + ProtocolConstants.FRAME_CRC_SIZE) return null
        val expectedCrc = Le.u16(bytes, ProtocolConstants.FRAME_HEADER_SIZE + payloadLen)
        val actualCrc = Crc16.ccittFalse(bytes, 0, ProtocolConstants.FRAME_HEADER_SIZE + payloadLen)
        if (expectedCrc != actualCrc) return null
        val payload = bytes.copyOfRange(
            ProtocolConstants.FRAME_HEADER_SIZE,
            ProtocolConstants.FRAME_HEADER_SIZE + payloadLen
        )
        return Frame(Le.u8(bytes, 1), Le.u8(bytes, 2), payload)
    }
}
