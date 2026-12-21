package com.elrshelper.remote.alert

import com.elrshelper.remote.protocol.FcModeInfo
import com.elrshelper.remote.voice.ModeVoiceCatalog

/** Per-rule audio style; the quick buttons batch-apply it without locking individual rows. */
enum class FcModeAudioPreset(val label: String) {
    /** Trigger only: play the mode name without on/off suffix; no audio on exit. */
    MODE_ONLY("仅模式"),
    /** Play the mode's on/off clips on both enter and exit. */
    ON_OFF("模式开/关")
}

/** Per-mode alert modality selected in the inline dropdown. */
enum class FcAlertKind(val label: String) {
    VOICE("语音"),
    VIBRATE("振动")
}

/** Inline timing preset: 1x..5x repeat counts or 1s..5s duration caps. */
enum class FcAlertTiming(val label: String, val value: Int, val byDuration: Boolean) {
    X1("1x", 1, false),
    X2("2x", 2, false),
    X3("3x", 3, false),
    X4("4x", 4, false),
    X5("5x", 5, false),
    S1("1s", 1, true),
    S2("2s", 2, true),
    S3("3s", 3, true),
    S4("4s", 4, true),
    S5("5s", 5, true)
}

/**
 * One imported FC mode/range entry plus the user's announcement settings.
 *
 * Range semantics match Betaflight/INAV MSP_MODE_RANGES: 25 us steps from a
 * 900 us base, start inclusive, end exclusive. CRSF channel raw values
 * 172..1811 convert to ~988..2012 us, so the BF startStep=0 / endStep=48
 * special cases are naturally satisfied by the inclusive/exclusive compare.
 */
data class FcModeRule(
    val index: Int,
    val permanentId: Int,
    val name: String,
    val auxIndex: Int,
    val startStep: Int,
    val endStep: Int,
    val enabled: Boolean,
    val onClipId: String,
    val offClipId: String,
    val audioRepeat: Int,
    val audioSeconds: Int,
    val vibrateRepeat: Int,
    val vibrateSeconds: Int,
    val alertKind: FcAlertKind = FcAlertKind.VOICE,
    val alertTiming: FcAlertTiming = FcAlertTiming.X1,
    /** FC-original trigger range; "恢复默认" restores startStep/endStep to these. */
    val fcStartStep: Int = startStep,
    val fcEndStep: Int = endStep,
    /** Per-row 仅模式 / 模式开/关 selector; set by quick presets but still editable. */
    val alertStyle: FcModeAudioPreset = FcModeAudioPreset.ON_OFF
) {
    /** CRSF channel number 1..16 (AUX1 = CH5). */
    val channel: Int get() = auxIndex + 5
    val startUs: Int get() = 900 + 25 * startStep
    val endUs: Int get() = 900 + 25 * endStep
    val rangeText: String get() = "AUX${auxIndex + 1} (CH$channel) $startUs–$endUs μs"
    val isRangeDefault: Boolean get() = startStep == fcStartStep && endStep == fcEndStep

    val matchKey: String
        get() = "$permanentId|$auxIndex|$startStep|$endStep|${ModeVoiceCatalog.normalizeModeName(name)}"

    /**
     * Voice repeat count for the inline 1x..5x / 1s..5s selector.
     * Duration presets repeat up to [MAX_COUNT] within the N-second window.
     */
    fun voiceRepeatCount(): Int =
        if (alertTiming.byDuration) MAX_COUNT else alertTiming.value

    /**
     * Voice window: Nx leaves enough time for N bundled clips (each well under 4 s
     * including the WAV-duration fallback and inter-clip gap); Ns caps at N seconds.
     */
    fun voiceWindowMs(): Long =
        if (alertTiming.byDuration) alertTiming.value * 1000L
        else alertTiming.value * VOICE_REPEAT_UNIT_SECONDS * 1000L

    /** Vibration pulse count: Nx pulses N times inside 1 s; Ns is one continuous pulse. */
    fun vibrationRepeatCount(): Int =
        if (alertTiming.byDuration) 1 else alertTiming.value

    /** Vibration duration: Nx bursts for 1 s; Ns lasts N seconds. */
    fun vibrationWindowMs(): Long =
        if (alertTiming.byDuration) alertTiming.value * 1000L
        else VIBRATE_REPEAT_UNIT_SECONDS * 1000L

    /** Current AUX channel raw value converted to microseconds (same scaling as BF/INAV crsfReadRawRC). */
    fun channelUs(channels: List<Int>): Int? {
        if (auxIndex !in 0..11 || channels.size < 16) return null
        val raw = channels[auxIndex + 4] // CH5 is index 4
        if (raw !in CRSF_RAW_MIN..CRSF_RAW_MAX) return null
        return (raw - CRSF_RAW_MIN) * 1024 / 1639 + 988
    }

    /** Evaluate this range against the 16 CRSF channel raw values. */
    fun isActive(channels: List<Int>): Boolean {
        val us = channelUs(channels) ?: return false
        return us >= startUs && us < endUs
    }

    /**
     * Quick preset for this rule: only onClipId/offClipId change. Enabled state,
     * repeat counts, duration windows and vibration settings are left untouched
     * so the user can keep editing any rule afterwards. Unknown mode names fall
     * back to no audio for MODE_ONLY and the generic on/off clips for ON_OFF.
     */
    fun withAudioPreset(preset: FcModeAudioPreset): FcModeRule = when (preset) {
        FcModeAudioPreset.MODE_ONLY -> copy(
            onClipId = ModeVoiceCatalog.modeOnlyClipId(name) ?: ModeVoiceCatalog.NO_CLIP,
            offClipId = ModeVoiceCatalog.NO_CLIP,
            alertStyle = preset
        )
        FcModeAudioPreset.ON_OFF -> copy(
            onClipId = ModeVoiceCatalog.defaultOnClipId(name),
            offClipId = ModeVoiceCatalog.defaultOffClipId(name),
            alertStyle = preset
        )
    }

    fun withModeInfo(info: FcModeInfo): FcModeRule = copy(
        index = info.index,
        permanentId = info.permanentId,
        name = info.name,
        auxIndex = info.auxIndex,
        startStep = info.startStep,
        endStep = info.endStep,
        fcStartStep = info.startStep,
        fcEndStep = info.endStep
    )

    /** Restore the draggable trigger range to the latest values read from the FC. */
    fun withDefaultRange(): FcModeRule = copy(startStep = fcStartStep, endStep = fcEndStep)

    companion object {
        const val CRSF_RAW_MIN = 172
        const val CRSF_RAW_MAX = 1811
        const val MIN_COUNT = 1
        const val MAX_COUNT = 10
        const val VOICE_REPEAT_UNIT_SECONDS = 4
        const val VIBRATE_REPEAT_UNIT_SECONDS = 1
        const val MIN_SECONDS = 1
        const val MAX_SECONDS = 10
        const val DEFAULT_AUDIO_REPEAT = 1
        const val DEFAULT_AUDIO_SECONDS = 3
        const val DEFAULT_VIBRATE_REPEAT = 1
        const val DEFAULT_VIBRATE_SECONDS = 1

        fun defaultForMode(info: FcModeInfo): FcModeRule = FcModeRule(
            index = info.index,
            permanentId = info.permanentId,
            name = info.name,
            auxIndex = info.auxIndex,
            startStep = info.startStep,
            endStep = info.endStep,
            enabled = true,
            onClipId = ModeVoiceCatalog.defaultOnClipId(info.name),
            offClipId = ModeVoiceCatalog.defaultOffClipId(info.name),
            audioRepeat = DEFAULT_AUDIO_REPEAT,
            audioSeconds = DEFAULT_AUDIO_SECONDS,
            vibrateRepeat = DEFAULT_VIBRATE_REPEAT,
            vibrateSeconds = DEFAULT_VIBRATE_SECONDS,
            alertKind = FcAlertKind.VOICE,
            alertTiming = FcAlertTiming.X1
        )

        /** Batch-apply a quick audio preset; ordering and every non-clip field are preserved. */
        fun applyAudioPreset(rules: List<FcModeRule>, preset: FcModeAudioPreset): List<FcModeRule> =
            rules.map { it.withAudioPreset(preset) }

        /** One-shot restore of every rule's trigger range to its FC-original range. */
        fun resetRangesToFc(rules: List<FcModeRule>): List<FcModeRule> =
            rules.map { it.withDefaultRange() }

        /**
         * Keep user edits for unchanged mode entries when re-fetching from the FC.
         * An untouched range follows the FC range; a user-dragged range is preserved
         * while fcStartStep/fcEndStep track the latest FC range for "恢复默认".
         */
        fun mergeFetched(modes: List<FcModeInfo>, existing: List<FcModeRule>): List<FcModeRule> {
            return modes.map { info ->
                val infoKey = "${info.permanentId}|${info.auxIndex}|${info.startStep}|${info.endStep}|" +
                    ModeVoiceCatalog.normalizeModeName(info.name)
                val normalizedName = ModeVoiceCatalog.normalizeModeName(info.name)
                val matched = existing.firstOrNull { prev -> prev.matchKey == infoKey }
                    ?: existing.firstOrNull { prev ->
                        prev.index == info.index && prev.permanentId == info.permanentId &&
                            ModeVoiceCatalog.normalizeModeName(prev.name) == normalizedName
                    }
                if (matched != null) {
                    val merged = if (matched.isRangeDefault) {
                        matched.withModeInfo(info)
                    } else {
                        matched.copy(
                            index = info.index,
                            permanentId = info.permanentId,
                            name = info.name,
                            auxIndex = info.auxIndex,
                            fcStartStep = info.startStep,
                            fcEndStep = info.endStep
                        )
                    }
                    merged.copy(
                        onClipId = ModeVoiceCatalog.repairClipId(matched.onClipId, info.name, on = true),
                        offClipId = ModeVoiceCatalog.repairClipId(matched.offClipId, info.name, on = false)
                    )
                } else {
                    defaultForMode(info)
                }
            }
        }
    }
}
