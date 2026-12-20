package com.elrshelper.remote.alert

import kotlin.math.roundToInt

/**
 * Pure range math for the BF/INAV-style mode range slider.
 *
 * Matches Betaflight/INAV Configurator MODE_RANGES semantics: 900..2100 us in
 * 25 us steps with a minimum 25 us range width. The slider is a local edit of
 * the fetched rule; it is not written back to the FC.
 */
object FcModeRange {
    const val MIN_US = 900
    const val MAX_US = 2100
    const val STEP_US = 25
    const val MIN_GAP_US = 25

    enum class Handle { START, END, WHOLE }

    fun snapUs(us: Float): Int {
        val steps = ((us - MIN_US) / STEP_US).roundToInt()
        return (MIN_US + steps * STEP_US).coerceIn(MIN_US, MAX_US)
    }

    /** Clamp and snap an arbitrary pair; guarantees start + 25 <= end. */
    fun normalize(startUs: Int, endUs: Int): Pair<Int, Int> {
        var start = snapUs(startUs.toFloat())
        var end = snapUs(endUs.toFloat())
        if (end - start < MIN_GAP_US) {
            end = minOf(MAX_US, start + MIN_GAP_US)
        }
        if (end - start < MIN_GAP_US) {
            start = maxOf(MIN_US, end - MIN_GAP_US)
        }
        return start to end
    }

    /** Apply a drag delta to one endpoint or the whole segment. */
    fun drag(handle: Handle, originStartUs: Int, originEndUs: Int, deltaUs: Float): Pair<Int, Int> {
        return when (handle) {
            Handle.START -> {
                val start = snapUs(originStartUs + deltaUs)
                    .coerceIn(MIN_US, originEndUs - MIN_GAP_US)
                start to originEndUs
            }
            Handle.END -> {
                val end = snapUs(originEndUs + deltaUs)
                    .coerceIn(originStartUs + MIN_GAP_US, MAX_US)
                originStartUs to end
            }
            Handle.WHOLE -> {
                val width = originEndUs - originStartUs
                val start = snapUs(originStartUs + deltaUs)
                    .coerceIn(MIN_US, MAX_US - width)
                start to start + width
            }
        }
    }

    fun toStep(us: Int): Int =
        ((snapUs(us.toFloat()) - MIN_US) / STEP_US).coerceIn(0, (MAX_US - MIN_US) / STEP_US)
}
