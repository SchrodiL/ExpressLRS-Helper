package com.elrshelper.remote.settings

import android.content.Context
import android.content.SharedPreferences
import com.elrshelper.remote.alert.AlertRepeatMode
import com.elrshelper.remote.alert.AlertThresholds

/**
 * Persists the alert thresholds and voice mute flag in SharedPreferences.
 * All values are clamped on load so corrupted preferences can never disable alerts silently.
 */
class AlertPrefs(context: Context) {
    private val prefs: SharedPreferences =
        context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    var muted: Boolean
        get() = prefs.getBoolean(KEY_MUTED, false)
        set(value) = prefs.edit().putBoolean(KEY_MUTED, value).apply()

    fun loadThresholds(): AlertThresholds {
        val defaults = AlertThresholds()
        return AlertThresholds(
            lowLq = clamp(prefs.getInt(KEY_LOW_LQ, defaults.lowLq), 1, 100),
            lowRssi = clamp(prefs.getInt(KEY_LOW_RSSI, defaults.lowRssi), 1, 255),
            lowBatteryCellMv = clamp(
                prefs.getInt(KEY_LOW_BATTERY_CELL_MV, defaults.lowBatteryCellMv), 2500, 4500
            ),
            criticalBatteryCellMv = clamp(
                prefs.getInt(KEY_CRITICAL_BATTERY_CELL_MV, defaults.criticalBatteryCellMv), 2500, 4500
            ),
            alertRepeatMode = AlertRepeatMode.fromCode(
                prefs.getInt(KEY_ALERT_REPEAT_MODE, defaults.alertRepeatMode.code)
            ),
            cooldownMs = clamp(
                prefs.getInt(KEY_COOLDOWN_S, (defaults.cooldownMs / 1000L).toInt()), 1, 120
            ) * 1000L,
            alertRepeatCount = clamp(
                prefs.getInt(KEY_ALERT_REPEAT_COUNT, defaults.alertRepeatCount), 1, 10
            ),
            criticalRepeatMode = AlertRepeatMode.fromCode(
                prefs.getInt(KEY_CRITICAL_REPEAT_MODE, defaults.criticalRepeatMode.code)
            ),
            criticalCooldownMs = clamp(
                prefs.getInt(KEY_CRITICAL_COOLDOWN_S, (defaults.criticalCooldownMs / 1000L).toInt()), 1, 120
            ) * 1000L,
            criticalRepeatCount = clamp(
                prefs.getInt(KEY_CRITICAL_REPEAT_COUNT, defaults.criticalRepeatCount), 1, 10
            )
        )
    }

    fun saveThresholds(t: AlertThresholds) {
        prefs.edit()
            .putInt(KEY_LOW_LQ, t.lowLq)
            .putInt(KEY_LOW_RSSI, t.lowRssi)
            .putInt(KEY_LOW_BATTERY_CELL_MV, t.lowBatteryCellMv)
            .putInt(KEY_CRITICAL_BATTERY_CELL_MV, t.criticalBatteryCellMv)
            .putInt(KEY_ALERT_REPEAT_MODE, t.alertRepeatMode.code)
            .putInt(KEY_COOLDOWN_S, (t.cooldownMs / 1000L).toInt())
            .putInt(KEY_ALERT_REPEAT_COUNT, t.alertRepeatCount)
            .putInt(KEY_CRITICAL_REPEAT_MODE, t.criticalRepeatMode.code)
            .putInt(KEY_CRITICAL_COOLDOWN_S, (t.criticalCooldownMs / 1000L).toInt())
            .putInt(KEY_CRITICAL_REPEAT_COUNT, t.criticalRepeatCount)
            .apply()
    }

    companion object {
        const val PREFS_NAME = "elrs_helper_prefs"

        private const val KEY_MUTED = "voice_muted"
        private const val KEY_LOW_LQ = "threshold_low_lq"
        // v2: the low_rssi comparison flipped from magnitude < threshold to
        // magnitude > threshold, so previously saved values use opposite semantics.
        private const val KEY_LOW_RSSI = "threshold_low_rssi_v2"
        private const val KEY_LOW_BATTERY_CELL_MV = "threshold_low_battery_cell_mv"
        private const val KEY_CRITICAL_BATTERY_CELL_MV = "threshold_critical_battery_cell_mv"
        private const val KEY_ALERT_REPEAT_MODE = "threshold_alert_repeat_mode"
        private const val KEY_COOLDOWN_S = "threshold_cooldown_s"
        private const val KEY_ALERT_REPEAT_COUNT = "threshold_alert_repeat_count"
        private const val KEY_CRITICAL_REPEAT_MODE = "threshold_critical_repeat_mode"
        private const val KEY_CRITICAL_COOLDOWN_S = "threshold_critical_cooldown_s"
        private const val KEY_CRITICAL_REPEAT_COUNT = "threshold_critical_repeat_count"

        fun clamp(value: Int, min: Int, max: Int): Int = value.coerceIn(min, max)
    }
}
