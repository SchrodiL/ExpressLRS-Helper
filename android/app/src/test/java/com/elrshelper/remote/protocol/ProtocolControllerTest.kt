package com.elrshelper.remote.protocol

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ProtocolControllerTest {

    private class FakeScheduler : ProtocolScheduler {
        private class Task(val at: Long, val action: () -> Unit)
        private val tasks = ArrayList<Task>()
        var now = 0L

        override fun postDelayed(delayMs: Long, task: () -> Unit): Cancellable {
            val t = Task(now + delayMs, task)
            tasks.add(t)
            return Cancellable { tasks.remove(t) }
        }

        fun advanceBy(ms: Long) {
            now += ms
            while (true) {
                val due = tasks.filter { it.at <= now }.minByOrNull { it.at } ?: break
                tasks.remove(due)
                due.action()
            }
        }

        fun pendingCount(): Int = tasks.size
    }

    private class FakeTransport : FrameTransport {
        class Sent(val msgId: Int, val chunks: List<ByteArray>, val onSent: (Boolean) -> Unit)
        val sent = ArrayList<Sent>()
        var autoReply: Boolean? = null
        /** When true, a send arriving before the previous callback fails like BleClient. */
        var rejectOverlappingSends = false
        private var outstanding: Sent? = null

        override fun sendFrame(msgId: Int, chunks: List<ByteArray>, onSent: (Boolean) -> Unit) {
            if (rejectOverlappingSends && outstanding != null) {
                onSent(false)
                return
            }
            val entry = Sent(msgId, chunks, onSent)
            sent.add(entry)
            outstanding = entry
            autoReply?.let { complete(sent.size - 1, it) }
        }

        fun complete(index: Int, ok: Boolean) {
            val entry = sent[index]
            if (outstanding === entry) outstanding = null
            entry.onSent(ok)
        }
    }

    private class Harness {
        val scheduler = FakeScheduler()
        val transport = FakeTransport()
        val controller = ProtocolController(transport, scheduler)
        val outcomes = ArrayList<RequestOutcome?>()

        fun request(opcode: Int, payload: ByteArray = ByteArray(0)): Int {
            val index = outcomes.size
            outcomes.add(null)
            controller.request(opcode, payload) { outcomes[index] = it }
            return index
        }

        fun respond(requestIndex: Int, opcode: Int, seq: Int, payload: ByteArray, msgId: Int = 0x40): ByteArray {
            val frame = FrameCodec.encode(opcode, seq, payload)
            controller.onResponseFrame(frame)
            return frame
        }

        fun outcome(index: Int): RequestOutcome = outcomes[index]!!
    }

    /** Rebuild the logical frame that was handed to the transport, verifying chunk headers. */
    private fun sentFrame(sent: FakeTransport.Sent): ByteArray {
        val first = sent.chunks.first()
        val count = first[3].toInt() and 0xFF
        assertEquals(count, sent.chunks.size)
        val r = ChunkReassembler()
        var frame: ByteArray? = null
        for (i in 0 until count) {
            val c = sent.chunks[i]
            assertTrue(c.size in 5..20)
            assertEquals(0xA5, c[0].toInt() and 0xFF)
            assertEquals(sent.msgId, c[1].toInt() and 0xFF)
            assertEquals(i, c[2].toInt() and 0xFF)
            assertEquals(count, c[3].toInt() and 0xFF)
            frame = r.add(c) ?: frame
        }
        assertNotNull(frame)
        assertFalse(r.inProgress)
        return frame!!
    }

    @Test
    fun firstRequestUsesChunkHeaderAndGoldenFrame() {
        val h = Harness()
        h.transport.autoReply = true
        val idx = h.request(Opcodes.PING)

        assertEquals(1, h.transport.sent.size)
        val sent = h.transport.sent[0]
        assertEquals(1, sent.msgId)
        assertEquals(1, sent.chunks.size)
        assertEquals(11, sent.chunks[0].size) // 4-byte chunk header + 7-byte PING frame (5 header + 2 CRC)
        // PING frame: version 01, opcode 01, seq 01, len 0000, crc
        val expectedFrame = FrameCodec.encode(Opcodes.PING, 1, ByteArray(0))
        assertArrayEquals(expectedFrame, sentFrame(sent))
        assertArrayEquals(byteArrayOf(0xA5.toByte(), 1, 0, 1), sent.chunks[0].copyOfRange(0, 4))
        // timeout scheduled only after send completed
        assertEquals(1, h.scheduler.pendingCount())
        assertNull(h.outcomes[idx])
    }

    @Test
    fun responseWithMatchingSeqAndOpcodeCompletesRequest() {
        val h = Harness()
        h.transport.autoReply = true
        val idx = h.request(Opcodes.PING)
        val pongPayload = hexToBytes("010102031f0001")
        h.respond(idx, Opcodes.PONG, 1, pongPayload)
        val outcome = h.outcome(idx)
        assertTrue(outcome is RequestOutcome.Success)
        outcome as RequestOutcome.Success
        assertEquals(Opcodes.PONG, outcome.opcode)
        assertEquals(1, outcome.seq)
        assertArrayEquals(pongPayload, outcome.payload)
        assertEquals(0, h.scheduler.pendingCount()) // timeout cancelled
        assertFalse(h.controller.isBusy)
    }

    @Test
    fun ignoresMalformedNonMatchingAndRequestOpcodeFrames() {
        val h = Harness()
        h.transport.autoReply = true
        val idx = h.request(Opcodes.PING)
        val pongPayload = byteArrayOf(1, 2, 3, 4, 5, 6, 7)

        // wrong seq
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 2, pongPayload))
        // wrong opcode (STATUS instead of PONG)
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.STATUS, 1, pongPayload))
        // opcode is a request, not a response
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PING, 1, pongPayload))
        // garbage / truncated
        h.controller.onResponseFrame(ByteArray(0))
        h.controller.onResponseFrame(byteArrayOf(1, 2, 3))
        // valid frame with corrupted CRC
        val badCrc = FrameCodec.encode(Opcodes.PONG, 1, pongPayload).also { it[it.size - 1] = (it[it.size - 1].toInt() xor 0x01).toByte() }
        h.controller.onResponseFrame(badCrc)
        // valid frame but trailing byte
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 1, pongPayload) + byteArrayOf(0))
        assertNull(h.outcomes[idx])
        assertEquals(1, h.scheduler.pendingCount())

        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 1, pongPayload))
        val outcome = h.outcome(idx) as RequestOutcome.Success
        assertArrayEquals(pongPayload, outcome.payload)
    }

    @Test
    fun responseArrivingBeforeSendCallbackCompletesRequest() {
        val h = Harness()
        h.transport.autoReply = null
        val b = h.request(Opcodes.GET_STATUS)
        val idx = h.request(Opcodes.PING)
        // BLE notifications and write callbacks can be delivered out of order: the
        // firmware may answer before onSent(true) reports the write finished.
        h.transport.complete(0, true)
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.STATUS, 1, byteArrayOf(1)))
        assertTrue(h.outcome(b) is RequestOutcome.Success)
        val pong = byteArrayOf(1, 2, 3, 4, 5, 6, 7)
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 2, pong))
        val out = h.outcome(idx) as RequestOutcome.Success
        assertArrayEquals(pong, out.payload)
        // Late/duplicate send callbacks for a completed request must be ignored.
        h.transport.complete(1, true)
        h.transport.complete(1, false)
        assertTrue(h.outcome(idx) is RequestOutcome.Success)
        assertEquals(0, h.scheduler.pendingCount())
    }

    @Test
    fun nextSendWaitsForPreviousWriteCallbackWhenResponseArrivesEarly() {
        val h = Harness()
        h.transport.autoReply = null
        h.transport.rejectOverlappingSends = true
        val a = h.request(Opcodes.GET_STATUS)
        val b = h.request(Opcodes.PING)

        // Firmware answers A before Android reports A's last chunk written.
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.STATUS, 1, byteArrayOf(1)))
        assertTrue(h.outcome(a) is RequestOutcome.Success)
        // B must not be handed to the transport while A's write is still active.
        assertEquals(1, h.transport.sent.size)
        assertNull(h.outcomes[b])

        // Once A's write callback arrives the slot is free and B is sent.
        h.transport.complete(0, true)
        assertEquals(2, h.transport.sent.size)
        assertEquals(0, h.controller.queuedCount)
        val pong = byteArrayOf(1, 2, 3, 4, 5, 6, 7)
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 2, pong))
        val out = h.outcome(b) as RequestOutcome.Success
        assertArrayEquals(pong, out.payload)
        // B's late write callback, after its response, is ignored cleanly.
        h.transport.complete(1, true)
        h.transport.complete(1, false)
        assertEquals(0, h.scheduler.pendingCount())
        assertTrue(h.outcome(b) is RequestOutcome.Success)
    }

    @Test
    fun timeoutIsThreeSecondsAfterSendCompletesThenNextRequestStarts() {
        val h = Harness()
        h.transport.autoReply = null
        val a = h.request(Opcodes.PING)
        val b = h.request(Opcodes.GET_STATUS)
        assertEquals(1, h.transport.sent.size) // second request queued

        h.scheduler.advanceBy(10_000) // no timeout until the chunks were sent
        assertNull(h.outcomes[a])
        assertEquals(0, h.scheduler.pendingCount())

        h.transport.complete(0, true)
        assertEquals(1, h.scheduler.pendingCount())
        h.scheduler.advanceBy(2_999)
        assertNull(h.outcomes[a])
        h.scheduler.advanceBy(1)
        assertEquals(RequestOutcome.Failure(RequestOutcome.FailureReason.TIMEOUT), h.outcomes[a])

        // Next queued request starts immediately with incrementing seq/msg_id
        assertEquals(2, h.transport.sent.size)
        assertEquals(2, h.transport.sent[1].msgId)
        val frameB = FrameCodec.decode(sentFrame(h.transport.sent[1]))!!
        assertEquals(Opcodes.GET_STATUS, frameB.opcode)
        assertEquals(2, frameB.seq)

        // Late response for the timed-out request (seq 1) is ignored
        h.transport.complete(1, true)
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 1, byteArrayOf(1, 2, 3, 4, 5, 6, 7)))
        assertNull(h.outcomes[b])
        h.scheduler.advanceBy(3_000)
        assertEquals(RequestOutcome.Failure(RequestOutcome.FailureReason.TIMEOUT), h.outcomes[b])
    }

    @Test
    fun sendFailureCompletesRequestAndStartsNext() {
        val h = Harness()
        h.transport.autoReply = null
        val a = h.request(Opcodes.PING)
        val b = h.request(Opcodes.GET_STATUS)
        h.transport.complete(0, false)
        assertEquals(RequestOutcome.Failure(RequestOutcome.FailureReason.SEND_FAILED), h.outcomes[a])
        assertNull(h.outcomes[b])
        assertEquals(2, h.transport.sent.size)
        assertEquals(0, h.scheduler.pendingCount()) // failed request never armed a timeout

        h.transport.complete(1, true)
        val statusPayload = hexToBytes("01bf18ee03020100b2a100000305010b454c525320322e3447487a074c696e6b204f4b")
        val status = StatusCodec.decode(statusPayload)!!
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.STATUS, 2, statusPayload))
        assertTrue(h.outcome(b) is RequestOutcome.Success)
        assertEquals(24, status.paramCount)
    }

    @Test
    fun queuedRequestsAreSentFifoOneAtATime() {
        val h = Harness()
        h.transport.autoReply = true
        val a = h.request(Opcodes.PING)
        val b = h.request(Opcodes.GET_STATUS)
        val c = h.request(Opcodes.AUTH, hexToBytes("40e20100"))
        assertEquals(1, h.transport.sent.size)
        assertEquals(2, h.controller.queuedCount)

        val ping = hexToBytes("010102031f0001")
        val pong = byteArrayOf(1, 1, 2, 3, 0x1F, 0x00, 0x00)
        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 1, ping))
        assertTrue(h.outcome(a) is RequestOutcome.Success)
        assertEquals(2, h.transport.sent.size)
        assertEquals(1, h.controller.queuedCount)

        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.STATUS, 2, pong))
        assertTrue(h.outcome(b) is RequestOutcome.Success)
        assertEquals(3, h.transport.sent.size)
        val frameC = FrameCodec.decode(sentFrame(h.transport.sent[2]))!!
        assertEquals(Opcodes.AUTH, frameC.opcode)
        assertEquals(3, frameC.seq)
        assertArrayEquals(hexToBytes("40e20100"), frameC.payload)

        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.AUTH_RESP, 3, byteArrayOf(0)))
        val outC = h.outcome(c) as RequestOutcome.Success
        assertEquals(Opcodes.AUTH_RESP, outC.opcode)
        assertArrayEquals(byteArrayOf(0), outC.payload)
        assertFalse(h.controller.isBusy)
        assertEquals(0, h.scheduler.pendingCount())
    }

    @Test
    fun disconnectFailsInFlightAndQueuedThenResetsCounters() {
        val h = Harness()
        h.transport.autoReply = null
        val a = h.request(Opcodes.PING)
        val b = h.request(Opcodes.GET_STATUS)
        val c = h.request(Opcodes.AUTH)
        h.transport.complete(0, true)
        assertEquals(1, h.scheduler.pendingCount())

        h.controller.onDisconnected()
        assertEquals(RequestOutcome.Failure(RequestOutcome.FailureReason.DISCONNECTED), h.outcomes[a])
        assertEquals(RequestOutcome.Failure(RequestOutcome.FailureReason.DISCONNECTED), h.outcomes[b])
        assertEquals(RequestOutcome.Failure(RequestOutcome.FailureReason.DISCONNECTED), h.outcomes[c])
        assertEquals(0, h.scheduler.pendingCount())
        assertFalse(h.controller.isBusy)

        // Counters restart at 1 for the next connection.
        val d = h.request(Opcodes.PING)
        assertEquals(2, h.transport.sent.size)
        assertEquals(1, h.transport.sent[1].msgId)
        val frame = FrameCodec.decode(sentFrame(h.transport.sent[1]))!!
        assertEquals(1, frame.seq)
        h.transport.complete(1, true)

        // Stale send callback from the old connection must be ignored.
        h.transport.complete(0, true)
        assertEquals(1, h.scheduler.pendingCount()) // still only the new request's timeout

        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, 1, byteArrayOf(1, 2, 3, 4, 5, 6, 7)))
        assertTrue(h.outcome(d) is RequestOutcome.Success)

        // Old timer (if it had survived) must not fail anything: timeout was cancelled above.
        h.scheduler.advanceBy(10_000)
        assertTrue(h.outcome(d) is RequestOutcome.Success)
    }

    @Test
    fun multiChunkRequestReassemblesToEncodedFrame() {
        val h = Harness()
        h.transport.autoReply = true
        val value = ParamCodec.encodeString("A".repeat(56), 57) // 57 bytes
        val payload = RequestPayloads.writeParam(0xEE, 0x2A, value) // 61 bytes
        val idx = h.request(Opcodes.WRITE_PARAM, payload)
        val sent = h.transport.sent[0]
        // frame = 5 + 61 + 2 = 68 bytes -> ceil(68/16) = 5 chunks
        assertEquals(5, sent.chunks.size)
        assertEquals(5, sent.chunks[0][3].toInt() and 0xFF)
        val frame = sentFrame(sent)
        assertEquals(68, frame.size)
        val decoded = FrameCodec.decode(frame)!!
        assertEquals(Opcodes.WRITE_PARAM, decoded.opcode)
        assertEquals(1, decoded.seq)
        assertArrayEquals(payload, decoded.payload)
        assertArrayEquals(value, decoded.payload.copyOfRange(4, decoded.payload.size))
        assertEquals(1, h.scheduler.pendingCount()) // one timeout per request, not per chunk

        h.controller.onResponseFrame(FrameCodec.encode(Opcodes.WRITE_RESP, 1, byteArrayOf(0)))
        assertTrue(h.outcome(idx) is RequestOutcome.Success)
        assertEquals(0, h.scheduler.pendingCount())
    }

    @Test
    fun seqAndMsgIdWrapFrom255BackToOneSkippingZero() {
        val h = Harness()
        h.transport.autoReply = true
        for (i in 1..257) {
            val idx = h.request(Opcodes.PING)
            val sent = h.transport.sent.last()
            val expected = if (i <= 255) i else i - 255
            assertEquals(expected, sent.msgId)
            val frame = FrameCodec.decode(sentFrame(sent))!!
            assertEquals(expected, frame.seq)
            h.controller.onResponseFrame(FrameCodec.encode(Opcodes.PONG, expected, byteArrayOf(1, 1, 2, 3, 0x1F, 0x00, 0x00)))
            assertTrue(h.outcome(idx) is RequestOutcome.Success)
        }
        assertEquals(0, h.scheduler.pendingCount())
    }
}
