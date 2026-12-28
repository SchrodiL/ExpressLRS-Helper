package com.elrshelper.remote.voice

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.media.SoundPool
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import java.io.InputStream
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException

/**
 * Local WAV playback using SoundPool (no TTS, no network).
 *
 *  - the 10 fixed alert/config clips are preloaded at startup
 *  - FC mode announcement clips are loaded on demand and can be preloaded per
 *    language with [preloadLanguage]
 *  - one clip plays at a time (maxStreams = 1)
 *  - lower priority number = more urgent: a higher-priority clip interrupts a
 *    lower-priority one; mode announcements sit below all fixed clips
 *  - mode announcements can repeat up to a count within a time window
 *  - audio focus is requested with AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK and
 *    abandoned when idle
 *  - muted playback drops requests and stops the current clip
 *
 * Public methods must be called on the main thread. Mode-clip preloading runs
 * on a worker thread and synchronizes with the main-thread playback state.
 */
class VoicePlayer(context: Context) {
    private data class Queued(
        val resId: Int,
        val priority: Int,
        val order: Long,
        val isAlert: Boolean,
        val alertId: String?,
        val fixedClip: VoiceClip?,
        val repeatTotal: Int = 1,
        val maxDurationMs: Long = 0L
    )

    private class Playing(
        val resId: Int,
        val priority: Int,
        val streamId: Int,
        val isAlert: Boolean,
        val alertId: String?,
        val fixedClip: VoiceClip?,
        val repeatTotal: Int,
        val maxDurationMs: Long,
        val windowStartMs: Long,
        val repeatIndex: Int
    )

    private val appContext = context.applicationContext
    private val handler = Handler(Looper.getMainLooper())
    private val audioAttributes: AudioAttributes = AudioAttributes.Builder()
        .setUsage(AudioAttributes.USAGE_MEDIA)
        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
        .build()
    private val soundPool: SoundPool = SoundPool.Builder()
        .setMaxStreams(1)
        .setAudioAttributes(audioAttributes)
        .build()
    private val audioManager = appContext.getSystemService(Context.AUDIO_SERVICE) as AudioManager

    private val soundIdByRes = HashMap<Int, Int>()
    private val sampleToRes = HashMap<Int, Int>()
    private val durationByRes = HashMap<Int, Long>()
    private val loadingRes = HashSet<Int>()
    private val loadedRes = HashSet<Int>()
    private val failedRes = HashSet<Int>()
    private val queue = ArrayList<Queued>()
    private var order = 0L
    private var current: Playing? = null
    @Volatile
    private var released = false
    @Volatile
    private var preloadGeneration = 0
    private val preloadExecutor = Executors.newSingleThreadExecutor { runnable ->
        Thread(runnable, "voice-preload").apply { isDaemon = true }
    }

    var isMuted: Boolean = false
        private set
    private var volume: Float = 1f
    private var hasFocus = false
    private var focusRequest: AudioFocusRequest? = null

    /** Validator for queued alert clips; return false when the alert condition has recovered. */
    var shouldPlayAlert: ((String) -> Boolean)? = null

    private val focusListener = AudioManager.OnAudioFocusChangeListener { change ->
        if (change == AudioManager.AUDIOFOCUS_LOSS ||
            change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT ||
            change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK
        ) {
            handler.post { stopAll() }
        }
    }

    private val finishRunnable = Runnable { onClipFinished() }

    @Synchronized
    private fun onClipFinished() {
        val cur = current
        current = null
        if (cur != null) {
            try {
                soundPool.stop(cur.streamId)
            } catch (_: Exception) {
            }
        }
        if (cur != null && cur.repeatIndex + 1 < cur.repeatTotal) {
            val dur = durationByRes[cur.resId] ?: DEFAULT_DURATION_MS
            val soundId = soundIdByRes[cur.resId]
            // Alerts stop repeating once their condition recovers; mode
            // announcements (maxDurationMs > 0) must still fit a full clip in
            // their window, while alert repeats (maxDurationMs == 0) only use
            // repeatTotal.
            val conditionActive = !cur.isAlert || shouldPlayAlert?.invoke(cur.alertId ?: "") != false
            val windowOk = if (cur.maxDurationMs > 0L) {
                cur.windowStartMs + cur.maxDurationMs - SystemClock.elapsedRealtime() >= dur
            } else {
                true
            }
            if (conditionActive && windowOk && soundId != null && cur.resId in loadedRes) {
                val streamId = try {
                    soundPool.play(soundId, volume, volume, 1, 0, 1f)
                } catch (_: Exception) {
                    0
                }
                if (streamId != 0) {
                    current = Playing(
                        cur.resId, cur.priority, streamId, cur.isAlert, cur.alertId,
                        cur.fixedClip, cur.repeatTotal, cur.maxDurationMs,
                        cur.windowStartMs, cur.repeatIndex + 1
                    )
                    scheduleFinish()
                    return
                }
            }
        }
        pump()
        if (current == null && queue.isEmpty()) abandonFocus()
    }

    init {
        soundPool.setOnLoadCompleteListener { _, sampleId, status ->
            onSampleLoaded(sampleId, status)
        }
        for (clip in VoiceClip.entries) {
            ensureLoaded(clip.rawRes)
        }
    }

    @Synchronized
    private fun onSampleLoaded(sampleId: Int, status: Int) {
        val resId = sampleToRes[sampleId] ?: return
        loadingRes.remove(resId)
        if (status == 0) {
            loadedRes.add(resId)
            pump()
        } else {
            failedRes.add(resId)
            queue.removeAll { it.resId == resId }
            pump()
        }
    }

    @Synchronized
    fun loadedCount(): Int = VoiceClip.entries.count { it.rawRes in loadedRes }

    /** Start loading every bundled mode clip for [language] on a worker thread. */
    fun preloadLanguage(language: VoiceLanguage) {
        if (released) return
        val generation = ++preloadGeneration
        val resources = ModeVoiceCatalog.rawResources(language)
        try {
            preloadExecutor.execute {
                for (resId in resources) {
                    if (released || generation != preloadGeneration) return@execute
                    ensureLoaded(resId)
                }
            }
        } catch (_: RejectedExecutionException) {
            // Player was released while scheduling the preload.
        }
    }

    /**
     * Request playback of one fixed clip, subject to mute/priority rules.
     * [repeatCount] repeats the clip back-to-back (used by SINGLE-mode alerts).
     */
    @Synchronized
    fun play(clip: VoiceClip, repeatCount: Int = 1) {
        if (released || isMuted) return
        if (clip.isAlert && shouldPlayAlert?.invoke(clip.id) == false) return
        if (current?.fixedClip == clip) return
        if (queue.any { it.fixedClip == clip }) return
        val resId = clip.rawRes
        ensureLoaded(resId)
        enqueue(
            Queued(
                resId = resId,
                priority = clip.priority,
                order = order++,
                isAlert = clip.isAlert,
                alertId = if (clip.isAlert) clip.id else null,
                fixedClip = clip,
                repeatTotal = repeatCount.coerceIn(1, MAX_REPEAT_COUNT),
                maxDurationMs = 0L
            )
        )
    }

    /** Play an AlertEngine alert ID if it maps to an alert clip. */
    @Synchronized
    fun playAlertId(alertId: String, repeatCount: Int = 1): Boolean {
        val clip = VoiceClip.forAlertId(alertId) ?: return false
        play(clip, repeatCount)
        return true
    }

    /**
     * Queue a mode announcement: [clipId] from [ModeVoiceCatalog], spoken in
     * [language], repeated up to [repeatCount] times within [maxDurationMs].
     * Returns false when the clip is suppressed/unknown.
     */
    @Synchronized
    fun playAnnouncement(
        clipId: String,
        language: VoiceLanguage,
        repeatCount: Int,
        maxDurationMs: Long
    ): Boolean {
        if (released || isMuted) return false
        if (ModeVoiceCatalog.isNoClip(clipId)) return false
        val resId = ModeVoiceCatalog.rawRes(clipId, language) ?: return false
        ensureLoaded(resId)
        val modeQueued = queue.count { it.fixedClip == null }
        if (modeQueued >= MAX_MODE_QUEUE) {
            queue.filter { it.fixedClip == null }.minByOrNull { it.order }?.let { queue.remove(it) }
        }
        enqueue(
            Queued(
                resId = resId,
                priority = MODE_PRIORITY,
                order = order++,
                isAlert = false,
                alertId = null,
                fixedClip = null,
                repeatTotal = repeatCount.coerceIn(1, 10),
                maxDurationMs = maxDurationMs.coerceIn(500L, 30_000L)
            )
        )
        return true
    }

    /** Output volume for all clips, 0.0 (silent) to 1.0 (full). */
    @Synchronized
    fun setVolume(value: Float) {
        val clamped = value.coerceIn(0f, 1f)
        if (volume == clamped) return
        volume = clamped
        val cur = current
        if (cur != null) {
            try {
                soundPool.setVolume(cur.streamId, volume, volume)
            } catch (_: Exception) {
            }
        }
    }

    @Synchronized
    fun setMuted(value: Boolean) {
        if (isMuted == value) return
        isMuted = value
        if (value) stopAll()
    }

    /** Stop the current clip and clear the queue (mute, BLE disconnect, Activity destroy). */
    @Synchronized
    fun stopAll() {
        handler.removeCallbacks(finishRunnable)
        queue.clear()
        val cur = current
        current = null
        if (cur != null) {
            try {
                soundPool.stop(cur.streamId)
            } catch (_: Exception) {
            }
        }
        abandonFocus()
    }

    @Synchronized
    fun release() {
        if (released) return
        released = true
        preloadGeneration++
        preloadExecutor.shutdownNow()
        stopAll()
        handler.removeCallbacksAndMessages(null)
        try {
            soundPool.release()
        } catch (_: Exception) {
        }
    }

    @Synchronized
    private fun enqueue(request: Queued) {
        queue.add(request)
        pump()
    }

    @Synchronized
    private fun ensureLoaded(resId: Int) {
        if (released) return
        if (resId in loadedRes || resId in failedRes || resId in loadingRes) return
        if (!durationByRes.containsKey(resId)) {
            durationByRes[resId] = readWavDurationMs(resId) ?: DEFAULT_DURATION_MS
        }
        val id = try {
            soundPool.load(appContext, resId, 1)
        } catch (_: Exception) {
            0
        }
        if (id != 0) {
            soundIdByRes[resId] = id
            sampleToRes[id] = resId
            loadingRes.add(resId)
        } else {
            failedRes.add(resId)
        }
    }

    @Synchronized
    private fun pump() {
        if (released) return
        queue.removeAll { q -> q.isAlert && shouldPlayAlert?.invoke(q.alertId ?: "") == false }
        while (true) {
            if (queue.isEmpty()) {
                if (current == null) abandonFocus()
                return
            }
            val next = queue.minWithOrNull(compareBy<Queued> { it.priority }.thenBy { it.order }) ?: return
            val cur = current
            if (cur != null && next.priority >= cur.priority) return

            if (next.resId in failedRes) {
                queue.remove(next)
                continue
            }
            if (next.resId !in loadedRes) {
                // Still loading; onLoadComplete calls pump() again. Keep the request queued.
                ensureLoaded(next.resId)
                return
            }
            val soundId = soundIdByRes[next.resId]
            if (soundId == null) {
                queue.remove(next)
                continue
            }
            if (cur != null) {
                // Strictly higher priority (smaller number): interrupt the lower-priority clip.
                handler.removeCallbacks(finishRunnable)
                try {
                    soundPool.stop(cur.streamId)
                } catch (_: Exception) {
                }
                current = null
            }
            queue.remove(next)
            if (!ensureFocus()) {
                queue.clear()
                abandonFocus()
                return
            }
            val streamId = try {
                soundPool.play(soundId, volume, volume, 1, 0, 1f)
            } catch (_: Exception) {
                0
            }
            if (streamId == 0) {
                queue.clear()
                abandonFocus()
                return
            }
            val windowStart = if (next.maxDurationMs > 0L) SystemClock.elapsedRealtime() else 0L
            current = Playing(
                next.resId, next.priority, streamId, next.isAlert, next.alertId,
                next.fixedClip, next.repeatTotal, next.maxDurationMs, windowStart, 0
            )
            scheduleFinish()
            return
        }
    }

    @Synchronized
    private fun scheduleFinish() {
        val cur = current ?: return
        val dur = durationByRes[cur.resId] ?: DEFAULT_DURATION_MS
        val waitMs = if (cur.maxDurationMs > 0L) {
            val remaining = (cur.windowStartMs + cur.maxDurationMs - SystemClock.elapsedRealtime())
                .coerceAtLeast(0L)
            if (dur <= remaining) dur + GAP_MS else remaining
        } else {
            dur + GAP_MS
        }
        handler.removeCallbacks(finishRunnable)
        handler.postDelayed(finishRunnable, waitMs)
    }

    private fun ensureFocus(): Boolean {
        if (hasFocus) return true
        val request = focusRequest ?: AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK)
            .setAudioAttributes(audioAttributes)
            .setWillPauseWhenDucked(false)
            .setOnAudioFocusChangeListener(focusListener, handler)
            .build()
            .also { focusRequest = it }
        val result = try {
            audioManager.requestAudioFocus(request)
        } catch (_: Exception) {
            AudioManager.AUDIOFOCUS_REQUEST_FAILED
        }
        hasFocus = result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED
        return hasFocus
    }

    private fun abandonFocus() {
        if (hasFocus) {
            val request = focusRequest
            if (request != null) {
                try {
                    audioManager.abandonAudioFocusRequest(request)
                } catch (_: Exception) {
                }
            }
        }
        hasFocus = false
    }

    /** Parse the WAV data chunk duration by streaming only the chunk headers. */
    private fun readWavDurationMs(resId: Int): Long? {
        return try {
            appContext.resources.openRawResource(resId).use { input ->
                val stream = input.buffered()
                val riff = ByteArray(12)
                if (!readFully(stream, riff)) return null
                if (String(riff, 0, 4, Charsets.US_ASCII) != "RIFF" ||
                    String(riff, 8, 4, Charsets.US_ASCII) != "WAVE"
                ) {
                    return null
                }
                var byteRate = 0L
                val header = ByteArray(8)
                while (readFully(stream, header)) {
                    val id = String(header, 0, 4, Charsets.US_ASCII)
                    val size = le32(header, 4)
                    if (id == "fmt ") {
                        if (size < 16) {
                            if (!skipFully(stream, size + (size and 1L))) break
                        } else {
                            val fmt = ByteArray(16)
                            if (!readFully(stream, fmt)) break
                            byteRate = le32(fmt, 8)
                            if (!skipFully(stream, (size - 16) + (size and 1L))) break
                        }
                    } else if (id == "data") {
                        if (byteRate > 0 && size > 0) return size * 1000L / byteRate
                        return null
                    } else if (!skipFully(stream, size + (size and 1L))) {
                        break
                    }
                }
                null
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun readFully(stream: InputStream, buf: ByteArray): Boolean {
        var off = 0
        while (off < buf.size) {
            val n = stream.read(buf, off, buf.size - off)
            if (n < 0) return false
            off += n
        }
        return true
    }

    private fun skipFully(stream: InputStream, count: Long): Boolean {
        var remaining = count
        while (remaining > 0) {
            val skipped = stream.skip(remaining)
            if (skipped > 0) {
                remaining -= skipped
            } else if (stream.read() < 0) {
                return false
            } else {
                remaining--
            }
        }
        return true
    }

    private fun le32(b: ByteArray, off: Int): Long =
        (b[off].toLong() and 0xFF) or
            ((b[off + 1].toLong() and 0xFF) shl 8) or
            ((b[off + 2].toLong() and 0xFF) shl 16) or
            ((b[off + 3].toLong() and 0xFF) shl 24)

    companion object {
        private const val GAP_MS = 180L
        private const val DEFAULT_DURATION_MS = 3_000L
        private const val MODE_PRIORITY = 10
        private const val MAX_MODE_QUEUE = 16
        private const val MAX_REPEAT_COUNT = 10
    }
}
