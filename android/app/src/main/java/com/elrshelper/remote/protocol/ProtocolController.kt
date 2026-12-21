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
 * Multiplexes protocol requests over the chunk transport:
 *  - up to [maxInFlight] requests may be written and awaiting responses at once
 *    (responses are matched by their echoed seq; default 1 keeps strict
 *    request/response serialization for callers that need it). When
 *    [pipelinedOpcodes] is non-empty, only those opcodes may overlap with other
 *    in-flight requests; all other requests wait until the pipeline is empty.
 *    An empty set allows any opcode to use the window.
 *  - a wrapped seq never reuses a slot that is still in flight; if every seq is
 *    busy the queued request waits for one to complete or time out
 *  - sequence and msg_id counters wrap 1..255 (0 is reserved for events)
 *  - response must echo seq and carry opcode == request | 0x80; a matching
 *    response is accepted even if its write callback is still pending (the
 *    firmware can answer before Android reports the last chunk written)
 *  - the next request's transport write waits for the previous write callback
 *    so transports with a single active send (BleClient) never reject it
 *  - 3 s timeout per request after its last chunk was written
 *  - outgoing frames use [chunkDataMax] data bytes per chunk (16 by default,
 *    up to 128 after large-chunk negotiation with the firmware)
 *  - bad/invalid response frames are ignored
 *
 * All methods and callbacks must run on the same (main) thread.
 */
class ProtocolController(
    private val transport: FrameTransport,
    private val scheduler: ProtocolScheduler,
    private val requestTimeoutMs: Long = ProtocolConstants.DEFAULT_REQUEST_TIMEOUT_MS,
    maxInFlight: Int = 1,
    private val pipelinedOpcodes: Set<Int> = emptySet()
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

    private val maxInFlight: Int = maxInFlight.coerceIn(1, ProtocolConstants.MAX_MSG_ID)
    private val queue = ArrayDeque<Pending>()
    private val inFlight = LinkedHashMap<Int, InFlight>()
    /** Token of the frame currently being written by the transport, until onSent runs. */
    private var transportSend: Any? = null
    private var nextSeq = 1
    private var nextMsgId = 1
    private var generation = 0

    /** Chunk payload size used for outgoing frames; default 16 (legacy). */
    var chunkDataMax: Int = ProtocolConstants.CHUNK_MAX_DATA
        set(value) {
            field = value.coerceIn(1, ProtocolConstants.CHUNK_MAX_DATA_LARGE)
        }

    val isBusy: Boolean get() = inFlight.isNotEmpty() || queue.isNotEmpty()
    val inFlightOpcode: Int? get() = inFlight.values.lastOrNull()?.pending?.opcode
    val inFlightCount: Int get() = inFlight.size
    val queuedCount: Int get() = queue.size

    /** Enqueue a request. [callback] is invoked exactly once (unless disconnected). */
    fun request(opcode: Int, payload: ByteArray = RequestPayloads.EMPTY, callback: (RequestOutcome) -> Unit) {
        queue.addLast(Pending(opcode, payload, callback))
        pump()
    }

    /** Feed one reassembled frame received on the Response characteristic. */
    fun onResponseFrame(frameBytes: ByteArray) {
        val frame = FrameCodec.decode(frameBytes) ?: return
        val current = inFlight[frame.seq] ?: return
        if (frame.opcode != Opcodes.responseFor(current.pending.opcode)) return
        inFlight.remove(frame.seq)
        current.timeout?.cancel()
        current.timeout = null
        val pending = current.pending
        val seq = current.seq
        pending.callback(RequestOutcome.Success(frame.opcode, seq, frame.payload))
        pump()
    }

    /** Fail every in-flight and queued request; resets counters for the next connection. */
    fun onDisconnected() {
        generation++
        val currentList = inFlight.values.toList()
        val queued = queue.toList()
        queue.clear()
        inFlight.clear()
        transportSend = null
        nextSeq = 1
        nextMsgId = 1
        for (current in currentList) {
            current.timeout?.cancel()
            current.timeout = null
            current.pending.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.DISCONNECTED))
        }
        for (p in queued) {
            p.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.DISCONNECTED))
        }
    }

    private fun canOverlapWithInFlight(opcode: Int): Boolean {
        if (inFlight.isEmpty()) return true
        if (pipelinedOpcodes.isEmpty()) return true
        if (opcode !in pipelinedOpcodes) return false
        return inFlight.values.all { it.pending.opcode in pipelinedOpcodes }
    }

    private fun pump() {
        if (transportSend != null || inFlight.size >= maxInFlight) return
        val pending = queue.firstOrNull() ?: return
        if (!canOverlapWithInFlight(pending.opcode)) return

        // Find a free sequence number; 1..255 with 0 reserved for events. A
        // wrapped seq must not overwrite an older request that is still live.
        var seq = nextSeq
        var tries = 0
        while (inFlight.containsKey(seq) && tries < ProtocolConstants.MAX_MSG_ID) {
            seq = if (seq >= ProtocolConstants.MAX_MSG_ID) 1 else seq + 1
            tries++
        }
        if (inFlight.containsKey(seq)) return
        nextSeq = if (seq >= ProtocolConstants.MAX_MSG_ID) 1 else seq + 1
        queue.removeFirst()

        val msgId = nextMsgId
        nextMsgId = if (nextMsgId >= 255) 1 else nextMsgId + 1

        val frame = FrameCodec.encode(pending.opcode, seq, pending.payload)
        val chunks = ChunkCodec.split(frame, msgId, chunkDataMax)
        val current = InFlight(pending, seq, msgId)
        inFlight[seq] = current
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
            if (inFlight[seq] !== current) {
                // A matching response already completed this request before the
                // transport reported the last chunk written. The write slot is
                // free now, so start the next queued request.
                pump()
                return@sendFrame
            }
            if (!ok) {
                inFlight.remove(seq)
                pending.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.SEND_FAILED))
                pump()
                return@sendFrame
            }
            current.timeout = scheduler.postDelayed(requestTimeoutMs) {
                if (myGeneration != generation || inFlight[seq] !== current) return@postDelayed
                inFlight.remove(seq)
                current.timeout = null
                pending.callback(RequestOutcome.Failure(RequestOutcome.FailureReason.TIMEOUT))
                pump()
            }
            pump()
        }
    }
}
