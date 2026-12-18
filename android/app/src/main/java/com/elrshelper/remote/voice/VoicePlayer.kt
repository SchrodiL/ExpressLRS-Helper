package com.elrshelper.remote.voice

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.media.SoundPool
import android.os.Handler
import android.os.Looper
import java.util.EnumMap
import java.util.EnumSet

/**
 * Fixed-clip voice playback using SoundPool (no TTS, no network).
 *
 *  - all 10 WAV clips are preloaded once at startup
 *  - one clip plays at a time (maxStreams = 1)
 *  - a higher-priority clip interrupts a currently playing lower-priority clip
 *  - lower/equal priority clips wait in a small priority queue; a queued alert is dropped if its
 *    condition has already recovered (via [shouldPlayAlert])
 *  - audio focus is requested with AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK and abandoned when idle
 *  - muted playback drops requests and stops the current clip
 *
 * Every method must be called on the main thread.
 */
class VoicePlayer(context: Context) {
    private class Queued(val clip: VoiceClip, val priority: Int, val order: Long)
    private class Playing(val clip: VoiceClip, val priority: Int, val streamId: Int)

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

    private val soundIds = EnumMap<VoiceClip, Int>(VoiceClip::class.java)
    private val durationsMs = EnumMap<VoiceClip, Long>(VoiceClip::class.java)
    private val loaded = EnumSet.noneOf(VoiceClip::class.java)
    private val failed = EnumSet.noneOf(VoiceClip::class.java)
    private val queue = ArrayList<Queued>()
    private var order = 0L
    private var current: Playing? = null
    private var released = false

    var isMuted: Boolean = false
        private set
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

    private val finishRunnable = Runnable {
        current = null
        pump()
        if (current == null && queue.isEmpty()) abandonFocus()
    }

    init {
        soundPool.setOnLoadCompleteListener { _, sampleId, status ->
            val clip = soundIds.entries.firstOrNull { it.value == sampleId }?.key ?: return@setOnLoadCompleteListener
            if (status == 0) {
                loaded.add(clip)
                pump()
            } else {
                failed.add(clip)
                queue.removeAll { it.clip == clip }
                pump()
            }
        }
        for (clip in VoiceClip.entries) {
            val resId = clip.rawRes
            durationsMs[clip] = readWavDurationMs(resId) ?: DEFAULT_DURATION_MS
            val id = soundPool.load(appContext, resId, 1)
            if (id != 0) {
                soundIds[clip] = id
            } else {
                failed.add(clip)
            }
        }
    }

    fun loadedCount(): Int = loaded.size

    /** Request playback of one fixed clip, subject to mute/priority rules. */
    fun play(clip: VoiceClip) {
        if (released || isMuted) return
        if (clip.isAlert && shouldPlayAlert?.invoke(clip.id) == false) return
        if (current?.clip == clip) return
        if (queue.any { it.clip == clip }) return
        queue.add(Queued(clip, clip.priority, order++))
        pump()
    }

    /** Play an AlertEngine alert ID if it maps to an alert clip. */
    fun playAlertId(alertId: String): Boolean {
        val clip = VoiceClip.forAlertId(alertId) ?: return false
        play(clip)
        return true
    }

    fun setMuted(value: Boolean) {
        if (isMuted == value) return
        isMuted = value
        if (value) stopAll()
    }

    /** Stop the current clip and clear the queue (mute, BLE disconnect, Activity destroy). */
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

    fun release() {
        if (released) return
        released = true
        stopAll()
        handler.removeCallbacksAndMessages(null)
        try {
            soundPool.release()
        } catch (_: Exception) {
        }
    }

    private fun pump() {
        if (released) return
        queue.removeAll { q -> q.clip.isAlert && shouldPlayAlert?.invoke(q.clip.id) == false }
        while (true) {
            if (queue.isEmpty()) {
                if (current == null) abandonFocus()
                return
            }
            val next = queue.minWithOrNull(compareBy<Queued> { it.priority }.thenBy { it.order }) ?: return
            val cur = current
            if (cur != null && next.priority >= cur.priority) return

            val soundId = soundIds[next.clip]
            if (next.clip in failed || soundId == null) {
                queue.remove(next)
                continue
            }
            if (next.clip !in loaded) {
                // Still loading; onLoadComplete calls pump() again. Keep the clip queued.
                return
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
                soundPool.play(soundId, 1f, 1f, 1, 0, 1f)
            } catch (_: Exception) {
                0
            }
            if (streamId == 0) {
                queue.clear()
                abandonFocus()
                return
            }
            current = Playing(next.clip, next.priority, streamId)
            val waitMs = (durationsMs[next.clip] ?: DEFAULT_DURATION_MS) + GAP_MS
            handler.removeCallbacks(finishRunnable)
            handler.postDelayed(finishRunnable, waitMs)
            return
        }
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

    /** Parse the WAV data chunk duration from the uncompressed raw resource. */
    private fun readWavDurationMs(resId: Int): Long? {
        return try {
            val bytes = appContext.resources.openRawResource(resId).use { it.readBytes() }
            if (bytes.size < 44) return null
            if (String(bytes, 0, 4, Charsets.US_ASCII) != "RIFF" || String(bytes, 8, 4, Charsets.US_ASCII) != "WAVE") return null
            var pos = 12
            var byteRate = 0L
            while (pos + 8 <= bytes.size) {
                val id = String(bytes, pos, 4, Charsets.US_ASCII)
                val size = le32(bytes, pos + 4)
                val body = pos + 8
                if (id == "fmt " && body + 12 <= bytes.size) {
                    byteRate = le32(bytes, body + 8)
                } else if (id == "data") {
                    if (byteRate > 0 && size > 0) return size * 1000L / byteRate
                    return null
                }
                val advance = size + (size and 1L)
                if (advance <= 0 || body + advance > bytes.size) break
                pos = (body + advance).toInt()
            }
            null
        } catch (_: Exception) {
            null
        }
    }

    private fun le32(b: ByteArray, off: Int): Long =
        (b[off].toLong() and 0xFF) or
            ((b[off + 1].toLong() and 0xFF) shl 8) or
            ((b[off + 2].toLong() and 0xFF) shl 16) or
            ((b[off + 3].toLong() and 0xFF) shl 24)

    companion object {
        private const val GAP_MS = 180L
        private const val DEFAULT_DURATION_MS = 3_000L
    }
}
