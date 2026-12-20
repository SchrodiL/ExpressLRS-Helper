package com.elrshelper.remote.vibration

import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager

/**
 * Queued vibration patterns for FC mode announcements.
 *
 * Each request produces [repeat] pulses spread over [totalMs]: pulses are
 * split evenly with a short off gap between them. Requests are played one at
 * a time; [stopAll] cancels the queue (mute / disconnect / destroy).
 * Every method must be called on the main thread.
 */
class VibrationPlayer(context: Context) {
    private data class Pulse(val repeat: Int, val totalMs: Long)

    private val appContext = context.applicationContext
    private val handler = Handler(Looper.getMainLooper())
    private val queue = ArrayDeque<Pulse>()
    private var running = false
    private var enabled = true
    private var released = false

    private val vibrator: Vibrator? = try {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            (appContext.getSystemService(VibratorManager::class.java))?.defaultVibrator
        } else {
            @Suppress("DEPRECATION")
            appContext.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
        }
    } catch (_: Exception) {
        null
    }

    private val nextRunnable = Runnable {
        running = false
        pump()
    }

    fun setEnabled(value: Boolean) {
        enabled = value
        if (!value) stopAll()
    }

    /** Queue a waveform with [repeat] pulses totalling about [totalMs] ms. */
    fun play(repeat: Int, totalMs: Long) {
        if (released || !enabled) return
        val vib = vibrator ?: return
        if (!vib.hasVibrator()) return
        val pulses = repeat.coerceIn(1, 10)
        val duration = totalMs.coerceIn(100L, 10_000L)
        if (queue.size >= MAX_QUEUE) queue.removeFirst()
        queue.addLast(Pulse(pulses, duration))
        pump()
    }

    fun stopAll() {
        handler.removeCallbacks(nextRunnable)
        queue.clear()
        running = false
        try {
            vibrator?.cancel()
        } catch (_: Exception) {
        }
    }

    fun release() {
        if (released) return
        released = true
        stopAll()
        handler.removeCallbacksAndMessages(null)
    }

    private fun pump() {
        if (released || !enabled || running || queue.isEmpty()) return
        val vib = vibrator ?: run { queue.clear(); return }
        val next = queue.removeFirst()
        val timings = buildWaveform(next.repeat, next.totalMs)
        val total = timings.sum()
        try {
            vib.vibrate(VibrationEffect.createWaveform(timings, -1))
        } catch (_: Exception) {
            pump()
            return
        }
        running = true
        handler.postDelayed(nextRunnable, total + GAP_MS)
    }

    private fun buildWaveform(repeat: Int, totalMs: Long): LongArray {
        val gap = if (repeat > 1) minOf(GAP_MS, totalMs / (repeat * 4L)) else 0L
        val onMs = if (repeat > 1) {
            ((totalMs - gap * (repeat - 1)) / repeat).coerceAtLeast(MIN_ON_MS)
        } else {
            totalMs.coerceAtLeast(MIN_ON_MS)
        }
        val timings = LongArray(repeat * 2)
        timings[0] = 0L
        for (i in 0 until repeat) {
            timings[i * 2 + 1] = onMs
            if (i < repeat - 1) timings[(i + 1) * 2] = gap
        }
        return timings
    }

    companion object {
        private const val GAP_MS = 100L
        private const val MIN_ON_MS = 20L
        private const val MAX_QUEUE = 8
    }
}
