package com.elrshelper.remote.alert

import com.elrshelper.remote.protocol.StatusInfo
import com.elrshelper.remote.protocol.Telemetry

/** Repeat behaviour for an alert condition that stays active. */
enum class AlertRepeatMode(val code: Int) {
    /** Re-announce every interval while the condition persists. */
    CONTINUOUS(0),
    /** Announce a fixed number of times per trigger, then stay silent until recovery. */
    SINGLE(1);

    companion object {
        fun fromCode(code: Int): AlertRepeatMode = entries.firstOrNull { it.code == code } ?: CONTINUOUS
    }
}

/** Alert identifiers; the strings match the fixed voice clip IDs in docs/ble-protocol.md. */
object AlertIds {
    const val MODULE_LOST = "module_lost"
    const val TELEMETRY_LOST = "telemetry_lost"
    const val CRITICAL_BATTERY = "critical_battery"
    const val LINK_LOST = "link_lost"
    const val GPS_LOST = "gps_lost"
    const val LOW_BATTERY = "low_battery"
    const val LOW_RSSI = "low_rssi"
    const val LOW_LQ = "low_lq"

    /** Highest priority first. Used both for playback ordering and interrupt decisions. */
    val PRIORITY_ORDER: List<String> = listOf(
        MODULE_LOST,
        TELEMETRY_LOST,
        CRITICAL_BATTERY,
        LINK_LOST,
        GPS_LOST,
        LOW_BATTERY,
        LOW_RSSI,
        LOW_LQ
    )

    /** Lower number = more urgent; unknown IDs sort last. */
    fun priorityOf(id: String): Int = PRIORITY_ORDER.indexOf(id).let { if (it < 0) Int.MAX_VALUE else it }

    fun cooldownFor(id: String, thresholds: AlertThresholds): Long =
        if (id == CRITICAL_BATTERY) thresholds.criticalCooldownMs else thresholds.cooldownMs

    fun repeatModeFor(id: String, thresholds: AlertThresholds): AlertRepeatMode =
        if (id == CRITICAL_BATTERY) thresholds.criticalRepeatMode else thresholds.alertRepeatMode

    /** Playback repetitions for a SINGLE-mode trigger (1 in CONTINUOUS mode). */
    fun repeatCountFor(id: String, thresholds: AlertThresholds): Int {
        if (repeatModeFor(id, thresholds) != AlertRepeatMode.SINGLE) return 1
        val count = if (id == CRITICAL_BATTERY) thresholds.criticalRepeatCount else thresholds.alertRepeatCount
        return count.coerceIn(1, MAX_REPEAT_COUNT)
    }

    const val MAX_REPEAT_COUNT = 10
}

/** Configurable alert thresholds (stored in SharedPreferences by the Android layer). */
data class AlertThresholds(
    /** uplink_lq in 1..lowLq-1 triggers low_lq (default 70%). */
    val lowLq: Int = 70,
    /** active antenna RSSI magnitude above this value triggers low_rssi (default 90, weaker than ~-90 dBm). */
    val lowRssi: Int = 90,
    /** per-cell voltage <= this value (mV) triggers low_battery (default 3500 mV). */
    val lowBatteryCellMv: Int = 3500,
    /** per-cell voltage <= this value (mV) triggers critical_battery (default 3300 mV). */
    val criticalBatteryCellMv: Int = 3300,
    /** Repeat behaviour for every alert except critical_battery. */
    val alertRepeatMode: AlertRepeatMode = AlertRepeatMode.CONTINUOUS,
    /** Continuous re-announcement interval for every alert except critical_battery (default 10 s). */
    val cooldownMs: Long = 10_000L,
    /** Repeat count per trigger when alertRepeatMode == SINGLE. */
    val alertRepeatCount: Int = 1,
    /** Repeat behaviour for critical_battery. */
    val criticalRepeatMode: AlertRepeatMode = AlertRepeatMode.CONTINUOUS,
    /** Continuous re-announcement interval for critical_battery (default 15 s). */
    val criticalCooldownMs: Long = 15_000L,
    /** Repeat count per trigger when criticalRepeatMode == SINGLE. */
    val criticalRepeatCount: Int = 1,
    /** No telemetry notification for longer than this while BLE-connected triggers telemetry_lost. */
    val telemetryLostMs: Long = 2_000L,
    /** Startup window after BLE connect before telemetry_lost may fire if no telemetry arrived yet. */
    val telemetryStartupGraceMs: Long = 3_000L,
    /** GPS must stay invalid for longer than this after having been valid to trigger gps_lost. */
    val gpsLostMs: Long = 2_000L
)

/**
 * Pure, deterministic alert rule engine (no Android dependencies).
 *
 * Usage:
 *  - call [setBleConnected] when the BLE link becomes ready / drops
 *  - call [feed] for every telemetry notification, [feedStatus] for every STATUS response
 *  - call [tick] periodically (e.g. every 250 ms) so time-based rules (telemetry_lost, gps_lost)
 *    and cooldown re-arming are evaluated without new data
 *
 * Semantics:
 *  - Each condition is evaluated against the latest fresh state. While a condition is active it
 *    produces an alert ID whenever its cooldown has elapsed (so persistent critical conditions are
 *    re-announced slowly), and an alert is suppressed while inside its cooldown window.
 *  - When a condition recovers it is removed from [activeAlertIds]; a later re-trigger is suppressed
 *    until the cooldown since the last actual announcement has elapsed.
 *  - When telemetry is stale (telemetry_lost active), telemetry-derived conditions are cleared so
 *    stale values never trigger link/battery/GPS alerts. module_lost may still be active because it
 *    is driven by the module-connected flag / STATUS polling.
 *  - Results are returned in priority order (see [AlertIds.PRIORITY_ORDER]).
 */
class AlertEngine(thresholds: AlertThresholds = AlertThresholds()) {
    var thresholds: AlertThresholds = thresholds
        private set

    private var bleConnected = false
    private var configMode = false
    private var connectedAtMs = 0L
    private var lastTelemetryAtMs: Long? = null
    private var latestTelemetry: Telemetry? = null

    private var everModuleConnected = false
    private var moduleConnectedNow = false

    private var lastGpsValidAtMs: Long? = null
    private var gpsCurrentlyValid = false

    private var activeConditions: Set<String> = emptySet()
    private val lastFiredAtMs = HashMap<String, Long>()
    private val singleFired = HashSet<String>()

    fun updateThresholds(newThresholds: AlertThresholds) {
        thresholds = newThresholds
    }

    /**
     * Mark the BLE link as ready ([connected] = true) or dropped (false). A transition resets
     * per-connection state and cooldown memory. Calling it with the current state is a no-op.
     */
    fun setBleConnected(nowMs: Long, connected: Boolean) {
        if (connected == bleConnected) return
        bleConnected = connected
        configMode = false
        connectedAtMs = nowMs
        lastTelemetryAtMs = null
        latestTelemetry = null
        everModuleConnected = false
        moduleConnectedNow = false
        lastGpsValidAtMs = null
        gpsCurrentlyValid = false
        activeConditions = emptySet()
        lastFiredAtMs.clear()
        singleFired.clear()
    }

    val isBleConnected: Boolean get() = bleConnected

    /**
     * Pause telemetry-derived alerts while the helper bridge is in BLE CONFIG
     * mode: the firmware suppresses BLE telemetry notifications during that
     * window to give the parameter traffic bandwidth (RC forwarding itself
     * keeps running on the radio link). STATUS-driven module_lost remains
     * active. Leaving CONFIG re-baselines the telemetry-loss timeout with
     * [nowMs] so the intentional quiet window is not reported as telemetry_lost.
     */
    fun setConfigMode(nowMs: Long, inConfig: Boolean) {
        if (inConfig == configMode) return
        configMode = inConfig
        activeConditions = emptySet()
        singleFired.clear()
        latestTelemetry = null
        lastGpsValidAtMs = null
        gpsCurrentlyValid = false
        if (!inConfig && bleConnected) {
            if (lastTelemetryAtMs != null) {
                lastTelemetryAtMs = nowMs
            } else {
                connectedAtMs = nowMs
            }
        }
    }

    /**
     * Feed a newly received telemetry notification at [nowMs]. Returns the alert IDs to announce
     * (priority order), possibly empty. Ignored while BLE is not marked connected.
     */
    fun feed(nowMs: Long, telemetry: Telemetry): List<String> {
        if (!bleConnected) return emptyList()
        lastTelemetryAtMs = nowMs
        latestTelemetry = telemetry
        updateModuleState(telemetry.moduleConnected)
        if (telemetry.gpsValid) {
            gpsCurrentlyValid = true
            lastGpsValidAtMs = nowMs
        } else {
            gpsCurrentlyValid = false
        }
        if (configMode) return emptyList()
        return apply(nowMs)
    }

    /**
     * Feed a STATUS poll result (module connected = flags bit0) so module disconnects can also be
     * detected from polling even if telemetry flags bit7 is stale.
     */
    fun feedStatus(nowMs: Long, moduleConnected: Boolean): List<String> {
        if (!bleConnected) return emptyList()
        updateModuleState(moduleConnected)
        return apply(nowMs)
    }

    fun feedStatus(nowMs: Long, status: StatusInfo): List<String> = feedStatus(nowMs, status.moduleConnected)

    /** Periodic evaluation for timeout-based rules and cooldown re-arming. */
    fun tick(nowMs: Long): List<String> {
        if (!bleConnected) return emptyList()
        return apply(nowMs)
    }

    /** Alert IDs whose conditions are currently active, highest priority first. */
    fun activeAlertIds(): List<String> = AlertIds.PRIORITY_ORDER.filter { it in activeConditions }

    fun isConditionActive(id: String): Boolean = id in activeConditions

    /** How many times to play the clip for this alert's next announcement (1 or the SINGLE repeat count). */
    fun repeatCountFor(id: String): Int = AlertIds.repeatCountFor(id, thresholds)

    /** True while telemetry_lost is currently active. */
    fun isTelemetryLost(nowMs: Long): Boolean = bleConnected && isTelemetryTimedOut(nowMs)

    private fun updateModuleState(connected: Boolean) {
        if (connected) {
            everModuleConnected = true
            moduleConnectedNow = true
        } else {
            moduleConnectedNow = false
        }
    }

    private fun isTelemetryTimedOut(nowMs: Long): Boolean {
        if (!bleConnected || configMode) return false
        val last = lastTelemetryAtMs
        return if (last == null) {
            // Never received telemetry since BLE became ready: wait for the startup grace window.
            nowMs - connectedAtMs >= thresholds.telemetryStartupGraceMs
        } else {
            nowMs - last > thresholds.telemetryLostMs
        }
    }

    private fun perCellMvAtMost(t: Telemetry, thresholdMv: Int): Boolean {
        if (t.batteryCellCount <= 0) return false
        // voltage_dv is in 0.1 V = 100 mV units. Compare exactly with integers.
        return t.batteryVoltageDv.toLong() * 100L <= thresholdMv.toLong() * t.batteryCellCount.toLong()
    }

    private fun evaluateConditions(nowMs: Long): Set<String> {
        if (!bleConnected) return emptySet()
        val conditions = LinkedHashSet<String>()
        if (configMode) {
            if (everModuleConnected && !moduleConnectedNow) conditions.add(AlertIds.MODULE_LOST)
            return conditions
        }

        val telemetryTimedOut = isTelemetryTimedOut(nowMs)
        if (telemetryTimedOut) conditions.add(AlertIds.TELEMETRY_LOST)

        // module_lost: module was connected previously and the latest module-connected report
        // (telemetry flags bit7 or STATUS flags bit0) says disconnected.
        if (everModuleConnected && !moduleConnectedNow) conditions.add(AlertIds.MODULE_LOST)

        val fresh = !telemetryTimedOut && lastTelemetryAtMs != null
        val t = latestTelemetry
        if (fresh && t != null) {
            // link_lost: link valid AND (uplink_lq == 0 OR (elrs valid AND not connected))
            if (t.linkValid) {
                val linkLost = t.uplinkLq == 0 || (t.elrsValid && !t.elrsConnected)
                if (linkLost) {
                    conditions.add(AlertIds.LINK_LOST)
                } else {
                    if (t.uplinkLq > 0 && t.uplinkLq < thresholds.lowLq) conditions.add(AlertIds.LOW_LQ)
                    // RSSI is a positive dBm magnitude: larger means weaker signal.
                    if (t.activeRssi > thresholds.lowRssi) conditions.add(AlertIds.LOW_RSSI)
                }
            }

            // Battery rules use per-cell voltage only (critical suppresses low_battery).
            if (t.batteryValid) {
                val critical = perCellMvAtMost(t, thresholds.criticalBatteryCellMv)
                if (critical) {
                    conditions.add(AlertIds.CRITICAL_BATTERY)
                } else if (perCellMvAtMost(t, thresholds.lowBatteryCellMv)) {
                    conditions.add(AlertIds.LOW_BATTERY)
                }
            }

            // gps_lost: GPS was valid previously, is now stale (flag clear) for > gpsLostMs.
            val lastGps = lastGpsValidAtMs
            if (!t.gpsValid && !gpsCurrentlyValid && lastGps != null && nowMs - lastGps > thresholds.gpsLostMs) {
                conditions.add(AlertIds.GPS_LOST)
            }
        }
        return conditions
    }

    private fun apply(nowMs: Long): List<String> {
        val conditions = evaluateConditions(nowMs)
        activeConditions = conditions
        // A recovered condition re-arms SINGLE mode for its next trigger.
        singleFired.retainAll(conditions)
        val fired = ArrayList<String>(2)
        for (id in AlertIds.PRIORITY_ORDER) {
            if (id !in conditions) continue
            if (AlertIds.repeatModeFor(id, thresholds) == AlertRepeatMode.SINGLE) {
                if (singleFired.add(id)) {
                    fired.add(id)
                    lastFiredAtMs[id] = nowMs
                }
                continue
            }
            val last = lastFiredAtMs[id]
            val cooldown = AlertIds.cooldownFor(id, thresholds)
            if (last == null || nowMs - last >= cooldown) {
                fired.add(id)
                lastFiredAtMs[id] = nowMs
            }
        }
        return fired
    }
}
