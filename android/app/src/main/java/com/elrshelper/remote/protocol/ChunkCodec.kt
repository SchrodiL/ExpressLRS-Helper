package com.elrshelper.remote.protocol

/**
 * Chunk transport for a BLE characteristic:
 *   marker 0xA5 | msg_id (1..255) | chunk index (0-based) | chunk count (1..255) | 0..16 data bytes
 */
object ChunkCodec {
    fun chunkCount(frameLength: Int, maxData: Int = ProtocolConstants.CHUNK_MAX_DATA): Int {
        require(frameLength in 1..ProtocolConstants.MAX_FRAME_SIZE) { "Invalid frame length: $frameLength" }
        require(maxData in 1..ProtocolConstants.CHUNK_MAX_DATA_LARGE) { "Invalid chunk data size: $maxData" }
        val count = (frameLength + maxData - 1) / maxData
        require(count <= ProtocolConstants.MAX_CHUNKS) { "Too many chunks: $count" }
        return count
    }

    /**
     * Split a frame into chunks with up to [maxData] payload bytes each. The
     * default 16-byte payload (20-byte chunk) fits a default 23-byte ATT MTU;
     * after large-chunk negotiation the sender may use up to the negotiated
     * size (at most [ProtocolConstants.CHUNK_MAX_DATA_LARGE]).
     */
    fun split(frame: ByteArray, msgId: Int, maxData: Int = ProtocolConstants.CHUNK_MAX_DATA): List<ByteArray> {
        require(msgId in 1..ProtocolConstants.MAX_MSG_ID) { "msg_id out of range: $msgId" }
        val count = chunkCount(frame.size, maxData)
        val chunks = ArrayList<ByteArray>(count)
        var offset = 0
        for (index in 0 until count) {
            val len = minOf(maxData, frame.size - offset)
            val chunk = ByteArray(ProtocolConstants.CHUNK_HEADER_SIZE + len)
            chunk[0] = ProtocolConstants.CHUNK_MARKER.toByte()
            chunk[1] = msgId.toByte()
            chunk[2] = index.toByte()
            chunk[3] = count.toByte()
            frame.copyInto(chunk, ProtocolConstants.CHUNK_HEADER_SIZE, offset, offset + len)
            chunks.add(chunk)
            offset += len
        }
        return chunks
    }
}

/**
 * Reassembles chunks for ONE characteristic. Response and telemetry each need
 * their own instance. Not thread-safe on its own; the BLE layer feeds it from a
 * single thread.
 */
class ChunkReassembler {
    private var msgId: Int = -1
    private var count: Int = 0
    private val slots = arrayOfNulls<ByteArray>(ProtocolConstants.MAX_CHUNKS)
    private var received: Int = 0
    private var lastSingleId: Int = -1
    private var lastSingleChunk: ByteArray? = null

    val inProgress: Boolean get() = msgId != -1

    fun reset() {
        resetFrame()
        lastSingleId = -1
        lastSingleChunk = null
    }

    private fun resetFrame() {
        msgId = -1
        count = 0
        received = 0
        for (i in slots.indices) slots[i] = null
    }

    /**
     * Feed one ATT notification/write payload. Returns the assembled frame when
     * the final missing chunk arrives, otherwise null.
     *
     * Invalid chunks (length outside 4..132, marker != 0xA5, msg_id == 0,
     * count == 0, index >= count, count > 32) are ignored and leave the current
     * partial frame untouched.
     */
    fun add(chunk: ByteArray): ByteArray? {
        if (chunk.size < ProtocolConstants.CHUNK_MIN_TOTAL || chunk.size > ProtocolConstants.CHUNK_MAX_TOTAL) return null
        if ((chunk[0].toInt() and 0xFF) != ProtocolConstants.CHUNK_MARKER) return null
        val id = chunk[1].toInt() and 0xFF
        val index = chunk[2].toInt() and 0xFF
        val total = chunk[3].toInt() and 0xFF
        if (id == 0 || total == 0 || index >= total || total > ProtocolConstants.MAX_CHUNKS) return null

        // Vendor stacks may deliver the same notification twice (both
        // onCharacteristicChanged overloads). For a single-chunk frame the
        // reassembler is idle again when the duplicate arrives, so drop exact
        // repeats of the last completed single-chunk frame.
        if (total == 1 && id == lastSingleId &&
            lastSingleChunk?.contentEquals(chunk) == true) {
            return null
        }

        if (id != msgId || total != count) {
            // A different frame started: drop the old partial frame and restart at this chunk.
            resetFrame()
            lastSingleId = -1
            lastSingleChunk = null
            msgId = id
            count = total
        }
        if (slots[index] != null) return null // duplicate chunk index: ignore

        val data = chunk.copyOfRange(ProtocolConstants.CHUNK_HEADER_SIZE, chunk.size)
        slots[index] = data
        received++
        if (received < count) return null

        var totalLen = 0
        for (i in 0 until count) totalLen += slots[i]!!.size
        if (totalLen > ProtocolConstants.MAX_FRAME_SIZE) {
            resetFrame()
            return null
        }
        val out = ByteArray(totalLen)
        var pos = 0
        for (i in 0 until count) {
            val part = slots[i]!!
            part.copyInto(out, pos)
            pos += part.size
        }
        val completedSingle = count == 1
        resetFrame()
        if (completedSingle) {
            lastSingleId = id
            lastSingleChunk = chunk.copyOf()
        }
        return out
    }
}
