package com.elrshelper.remote.alert

/** A mode range changed state between two telemetry channel samples. */
data class FcModeEvent(val rule: FcModeRule, val turningOn: Boolean)

/**
 * Pure Kotlin transition detector for imported FC mode ranges.
 *
 * The first channel sample (or [setRules]/[resetBaseline] with channels) only
 * establishes the baseline so connecting/importing never fires announcements.
 * Disabled rules still track state so enabling one later starts cleanly.
 */
class FcModeAlertEngine {
    private var rules: List<FcModeRule> = emptyList()
    private var activeByPos = BooleanArray(0)
    private var baselineReady = false

    val currentRules: List<FcModeRule> get() = rules

    fun setRules(newRules: List<FcModeRule>, channels: List<Int>? = null) {
        rules = newRules
        activeByPos = BooleanArray(newRules.size)
        baselineReady = false
        if (channels != null) resetBaseline(channels)
    }

    fun resetBaseline(channels: List<Int>? = null) {
        activeByPos = BooleanArray(rules.size)
        baselineReady = false
        if (channels != null && channels.size >= 16) {
            for (i in rules.indices) activeByPos[i] = rules[i].isActive(channels)
            baselineReady = true
        }
    }

    fun onChannels(channels: List<Int>): List<FcModeEvent> {
        if (channels.size < 16 || rules.isEmpty()) return emptyList()
        if (!baselineReady) {
            for (i in rules.indices) activeByPos[i] = rules[i].isActive(channels)
            baselineReady = true
            return emptyList()
        }
        val onEvents = ArrayList<FcModeEvent>()
        val offEvents = ArrayList<FcModeEvent>()
        for (i in rules.indices) {
            val rule = rules[i]
            val nowActive = rule.isActive(channels)
            val changed = nowActive != activeByPos[i]
            activeByPos[i] = nowActive
            if (changed && rule.enabled) {
                if (nowActive) onEvents.add(FcModeEvent(rule, turningOn = true))
                else offEvents.add(FcModeEvent(rule, turningOn = false))
            }
        }
        if (offEvents.isEmpty()) return onEvents
        if (onEvents.isEmpty()) return offEvents
        return onEvents + offEvents
    }
}
