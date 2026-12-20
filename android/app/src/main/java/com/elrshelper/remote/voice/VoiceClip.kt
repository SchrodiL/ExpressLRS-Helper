package com.elrshelper.remote.voice

import com.elrshelper.remote.R
import com.elrshelper.remote.alert.AlertIds

/**
 * All fixed voice clips bundled in res/raw (16 kHz mono 16-bit WAV, generated offline).
 * Priorities: lower number = more urgent. Alert clips keep the same relative order as
 * [AlertIds.PRIORITY_ORDER]; config announcements sit above routine link warnings.
 */
enum class VoiceClip(val id: String, val priority: Int, val isAlert: Boolean) {
    MODULE_LOST(AlertIds.MODULE_LOST, 0, true),
    TELEMETRY_LOST(AlertIds.TELEMETRY_LOST, 1, true),
    CRITICAL_BATTERY(AlertIds.CRITICAL_BATTERY, 2, true),
    LINK_LOST(AlertIds.LINK_LOST, 3, true),
    CONFIG_EXIT("config_exit", 4, false),
    GPS_LOST(AlertIds.GPS_LOST, 5, true),
    LOW_BATTERY(AlertIds.LOW_BATTERY, 6, true),
    CONFIG_ENTER("config_enter", 7, false),
    LOW_RSSI(AlertIds.LOW_RSSI, 8, true),
    LOW_LQ(AlertIds.LOW_LQ, 9, true);

    val rawRes: Int
        get() = when (this) {
            CONFIG_ENTER -> R.raw.config_enter
            CONFIG_EXIT -> R.raw.config_exit
            MODULE_LOST -> R.raw.module_lost
            TELEMETRY_LOST -> R.raw.telemetry_lost
            CRITICAL_BATTERY -> R.raw.critical_battery
            LINK_LOST -> R.raw.link_lost
            GPS_LOST -> R.raw.gps_lost
            LOW_BATTERY -> R.raw.low_battery
            LOW_RSSI -> R.raw.low_rssi
            LOW_LQ -> R.raw.low_lq
        }

    companion object {
        private val byId: Map<String, VoiceClip> = entries.associateBy { it.id }

        fun forAlertId(alertId: String): VoiceClip? = byId[alertId]?.takeIf { it.isAlert }
    }
}
