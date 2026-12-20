package com.elrshelper.remote.settings

import android.content.Context
import android.content.SharedPreferences
import com.elrshelper.remote.alert.FcAlertKind
import com.elrshelper.remote.alert.FcAlertTiming
import com.elrshelper.remote.alert.FcModeRule
import com.elrshelper.remote.voice.ModeVoiceCatalog
import com.elrshelper.remote.voice.VoiceLanguage
import java.net.URLDecoder
import java.net.URLEncoder

data class FcConfigMeta(
    val variant: String = "",
    val fwVersion: String = "",
    val apiVersion: String = "",
    val rxMap: String = ""
)

/** Pure Kotlin persistence codec for fetched FC rules (unit tested on the JVM). */
object FcRuleCodec {
    private const val VERSION = "v2"
    private const val LEGACY_VERSION = "v1"
    private const val MAX_RULES = 40

    fun encodeRules(rules: List<FcModeRule>): String = buildString {
        append(VERSION).append('\n')
        for (r in rules.take(MAX_RULES)) {
            append(r.index).append('|')
            append(r.permanentId).append('|')
            append(r.auxIndex).append('|')
            append(r.startStep).append('|')
            append(r.endStep).append('|')
            append(enc(r.name)).append('|')
            append(if (r.enabled) "1" else "0").append('|')
            append(r.onClipId).append('|')
            append(r.offClipId).append('|')
            append(r.audioRepeat).append('|')
            append(r.audioSeconds).append('|')
            append(r.vibrateRepeat).append('|')
            append(r.vibrateSeconds).append('|')
            append(r.alertKind.name).append('|')
            append(r.alertTiming.name).append('\n')
        }
    }

    fun decodeRules(text: String?): List<FcModeRule> {
        if (text.isNullOrBlank()) return emptyList()
        val lines = text.split('\n').map { it.trim() }.filter { it.isNotEmpty() }
        if (lines.isEmpty() || (lines[0] != VERSION && lines[0] != LEGACY_VERSION)) return emptyList()
        val legacy = lines[0] == LEGACY_VERSION
        val result = ArrayList<FcModeRule>()
        for (line in lines.drop(1)) {
            if (result.size >= MAX_RULES) break
            val parts = line.split('|')
            if (legacy) {
                if (parts.size != 13) continue
            } else {
                if (parts.size != 15) continue
            }
            val index = parts[0].toIntOrNull()?.takeIf { it in 0..255 } ?: continue
            val permanentId = parts[1].toIntOrNull()?.takeIf { it in 0..255 } ?: continue
            val auxIndex = parts[2].toIntOrNull()?.takeIf { it in 0..11 } ?: continue
            val startStep = parts[3].toIntOrNull()?.takeIf { it in 0..48 } ?: continue
            val endStep = parts[4].toIntOrNull()?.takeIf { it in 0..48 } ?: continue
            if (startStep >= endStep) continue
            val name = dec(parts[5]).take(31)
            if (name.isEmpty()) continue
            val enabled = parts[6] == "1"
            val onClip = ModeVoiceCatalog.repairClipId(parts[7], name, on = true)
            val offClip = ModeVoiceCatalog.repairClipId(parts[8], name, on = false)
            val audioRepeat = (parts[9].toIntOrNull() ?: FcModeRule.DEFAULT_AUDIO_REPEAT)
                .coerceIn(FcModeRule.MIN_COUNT, FcModeRule.MAX_COUNT)
            val audioSeconds = (parts[10].toIntOrNull() ?: FcModeRule.DEFAULT_AUDIO_SECONDS)
                .coerceIn(FcModeRule.MIN_SECONDS, FcModeRule.MAX_SECONDS)
            val vibrateRepeat = (parts[11].toIntOrNull() ?: FcModeRule.DEFAULT_VIBRATE_REPEAT)
                .coerceIn(FcModeRule.MIN_COUNT, FcModeRule.MAX_COUNT)
            val vibrateSeconds = (parts[12].toIntOrNull() ?: FcModeRule.DEFAULT_VIBRATE_SECONDS)
                .coerceIn(FcModeRule.MIN_SECONDS, FcModeRule.MAX_SECONDS)
            val alertKind = if (legacy) {
                FcAlertKind.VOICE
            } else {
                FcAlertKind.entries.firstOrNull { it.name == parts[13] } ?: FcAlertKind.VOICE
            }
            val alertTiming = if (legacy) {
                legacyTiming(audioRepeat, audioSeconds)
            } else {
                FcAlertTiming.entries.firstOrNull { it.name == parts[14] } ?: FcAlertTiming.X1
            }
            result.add(
                FcModeRule(
                    index = index,
                    permanentId = permanentId,
                    name = name,
                    auxIndex = auxIndex,
                    startStep = startStep,
                    endStep = endStep,
                    enabled = enabled,
                    onClipId = onClip,
                    offClipId = offClip,
                    audioRepeat = audioRepeat,
                    audioSeconds = audioSeconds,
                    vibrateRepeat = vibrateRepeat,
                    vibrateSeconds = vibrateSeconds,
                    alertKind = alertKind,
                    alertTiming = alertTiming
                )
            )
        }
        return result
    }

    /** Best-effort mapping of old v1 repeat/seconds fields onto the inline presets. */
    private fun legacyTiming(audioRepeat: Int, audioSeconds: Int): FcAlertTiming {
        if (audioRepeat in 1..5 &&
            (audioRepeat != FcModeRule.DEFAULT_AUDIO_REPEAT || audioSeconds == FcModeRule.DEFAULT_AUDIO_SECONDS)
        ) {
            return FcAlertTiming.entries[audioRepeat - 1] // X1..X5
        }
        if (audioSeconds in 1..5) return FcAlertTiming.entries[5 + audioSeconds - 1] // S1..S5
        return if (audioRepeat > 5) FcAlertTiming.X5 else FcAlertTiming.S5
    }

    fun encodeMeta(meta: FcConfigMeta): String = listOf(
        meta.variant, meta.fwVersion, meta.apiVersion, meta.rxMap
    ).joinToString("|") { enc(it) }

    fun decodeMeta(text: String?): FcConfigMeta? {
        if (text.isNullOrBlank()) return null
        val parts = text.split('|')
        if (parts.size != 4) return null
        return FcConfigMeta(
            variant = dec(parts[0]).take(8),
            fwVersion = dec(parts[1]).take(32),
            apiVersion = dec(parts[2]).take(32),
            rxMap = dec(parts[3]).take(32)
        )
    }

    private fun enc(value: String): String = URLEncoder.encode(value, "UTF-8")
    private fun dec(value: String): String = try {
        URLDecoder.decode(value, "UTF-8")
    } catch (_: Exception) {
        value
    }
}

/** SharedPreferences store for FC-mode fetch results and announcement rules. */
class FcModePrefs(context: Context) {
    private val prefs: SharedPreferences =
        context.applicationContext.getSharedPreferences(AlertPrefs.PREFS_NAME, Context.MODE_PRIVATE)

    fun loadLanguage(): VoiceLanguage = VoiceLanguage.fromId(prefs.getString(KEY_LANGUAGE, null))
    fun saveLanguage(language: VoiceLanguage) {
        prefs.edit().putString(KEY_LANGUAGE, language.id).apply()
    }

    fun loadMeta(): FcConfigMeta? = FcRuleCodec.decodeMeta(prefs.getString(KEY_META, null))
    fun saveMeta(meta: FcConfigMeta) {
        prefs.edit().putString(KEY_META, FcRuleCodec.encodeMeta(meta)).apply()
    }

    fun loadRules(): List<FcModeRule> = FcRuleCodec.decodeRules(prefs.getString(KEY_RULES, null))
    fun saveRules(rules: List<FcModeRule>) {
        prefs.edit().putString(KEY_RULES, FcRuleCodec.encodeRules(rules)).apply()
    }

    companion object {
        private const val KEY_LANGUAGE = "fc_voice_language"
        private const val KEY_META = "fc_config_meta"
        private const val KEY_RULES = "fc_mode_rules"
    }
}
