package com.elrshelper.remote.protocol

/** Callback-based scheduler abstraction so [ProtocolController] stays pure Kotlin. */
fun interface Cancellable {
    fun cancel()
}

interface ProtocolScheduler {
    fun postDelayed(delayMs: Long, task: () -> Unit): Cancellable
}

/** Sends all chunks of one frame on the Command characteristic, one by one. */
fun interface FrameTransport {
    /**
     * Write [chunks] in order with WRITE-with-response. [onSent] must be called
     * exactly once on the callback thread: true when every chunk was written
     * successfully, false when writing failed or the link dropped.
     */
    fun sendFrame(msgId: Int, chunks: List<ByteArray>, onSent: (Boolean) -> Unit)
}

sealed class RequestOutcome {
    data class Success(val opcode: Int, val seq: Int, val payload: ByteArray) : RequestOutcome() {
        override fun equals(other: Any?): Boolean {
            if (this === other) return true
            if (other !is Success) return false
            return opcode == other.opcode && seq == other.seq && payload.contentEquals(other.payload)
        }

        override fun hashCode(): Int {
            var result = opcode
            result = 31 * result + seq
            result = 31 * result + payload.contentHashCode()
            return result
        }
    }

    enum class FailureReason { TIMEOUT, DISCONNECTED, SEND_FAILED }

    data class Failure(val reason: FailureReason) : RequestOutcome()
}

/**
 * Serializes protocol requests over the chunk transport:
 *  - one outstanding request at a time, FIFO queue for the rest
 *  - sequence and msg_id counters wrap 1..255 (0 is reserved for events)
 *  - response must echo seq and carry opcode == request | 0x80; a matching
 *    response is accepted even if its write callback is still pending (the
 *    firmware can answer before Android reports the last chunk written)
 *  - the next request's transport write waits for the previous write callback
 *    so transports with a single active send (BleClient) never reject it
 *  - 3 s timeout after the last chunk was written
 *  - bad/invalid response frames are ignored
 *
 * All methods and callbacks must run on the same (main) thread.
 */
class ProtocolController(
    private val transport: FrameTransport,
    private val scheduler: ProtocolScheduler,
    private val requestTimeoutMs: Long = ProtocolConstants.DEFAULT_REQUEST_TIMEOUT_MS
) {
    private data class Pending(
        val opcode: Int,
        val payload: ByteArray,
        val callback: (RequestOutcome) -> Unit
    )

    private class InFlight(
        val pending: Pending,
        val seq: Int,
        val msgId: Int
    ) {
        var timeout: Cancellable? = null
    }

    private val queue = ArrayDeque<Pending>()
    private var inFlight: InFlight? = null
    /** Token of the frame currently being written by the transport, until onSent runs. */
    private var transportSend: Any? = null
    private var nextSeq = 1
    private var nextMsgId = 1
    private var generation = 0

    val isBusy: Boolean get() = inFlight != null || queue.isNotEmpty()
    val inFlightOpcode: Int? get() = inFlight?.pending?.opcode
    val queuedCount: Int get() = queue.size

    /** Enqueue a request. [callback] is invoked exactly once (unless disconnected). */
    fun request(opcode: Int, payload: ByteArray = RequestPayloads.EMPTY, callback: (RequestOutcome) -> Unit) {
        queue.addLast(Pending(opcode, payload, callback))
        pump()
    }

    /** Feed one reassembled frame received on the Response characteristic. */
    fun onResponseFrame(frameBytes: ByteArray) {
        val frame = FrameCodec.decode(frameBytes) ?: return
        val current = inFlight ?: return
        if (frame.seq != current.seq) return
        if (frame.opcode != Opcodes.responseFor(current.pending.opcode)) return
        current.timeout?.cancel()
        current.timeout = null
        inFlight = null
        val pending = current.pending
        val seq = current.seq
        pending.callback(RequestOutcome.Success(frame.opcode, seq, frame.payload))
        pump()
    }

    /** Fail the in-flight request and everything queued; resets counters for the next connection. */
    fun onDisconnected() {
        generation++
        val current = inFlight
        val queued = queue.toList()
        queue.clear()
        inFlight = null
        transportSend = null
        nextSeq = 1
        nextMsgId = 1
        if (current != null) {
            current.timeout?.cancel()
            current.timeout = null
            current.pending.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.DISCONNECTED))
        }
        for (p in queued) {
            p.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.DISCONNECTED))
        }
    }

    private fun pump() {
        if (inFlight != null || transportSend != null) return
        val pending = queue.removeFirstOrNull() ?: return
        val seq = nextSeq
        nextSeq = if (nextSeq >= 255) 1 else nextSeq + 1
        val msgId = nextMsgId
        nextMsgId = if (nextMsgId >= 255) 1 else nextMsgId + 1

        val frame = FrameCodec.encode(pending.opcode, seq, pending.payload)
        val chunks = ChunkCodec.split(frame, msgId)
        val current = InFlight(pending, seq, msgId)
        inFlight = current
        val myGeneration = generation
        val sendToken = Any()
        transportSend = sendToken

        transport.sendFrame(msgId, chunks) { ok ->
            // Ignore callbacks from a superseded send (duplicate, late, or
            // belonging to a previous connection).
            if (transportSend !== sendToken) return@sendFrame
            transportSend = null
            if (myGeneration != generation) {
                pump()
                return@sendFrame
            }
            if (inFlight !== current) {
                // A matching response already completed this request before the
                // transport reported the last chunk written. The write slot is
                // free now, so start the next queued request.
                pump()
                return@sendFrame
            }
            if (!ok) {
                inFlight = null
                pending.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.SEND_FAILED))
                pump()
                return@sendFrame
            }
            current.timeout = scheduler.postDelayed(requestTimeoutMs) {
                if (myGeneration != generation || inFlight !== current) return@postDelayed
                inFlight = null
                current.timeout = null
                pending.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.TIMEOUT))
                pump()
            }
        }
    }
}
