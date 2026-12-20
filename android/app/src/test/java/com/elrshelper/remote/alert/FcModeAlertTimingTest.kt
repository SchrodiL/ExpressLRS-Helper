package com.elrshelper.remote.alert

import com.elrshelper.remote.protocol.FcModeInfo
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class FcModeAlertTimingTest {

    private fun rule(
        kind: FcAlertKind = FcAlertKind.VOICE,
        timing: FcAlertTiming = FcAlertTiming.X1
    ): FcModeRule = FcModeRule(
        index = 0,
        permanentId = 0,
        name = "ARM",
        auxIndex = 0,
        startStep = 0,
        endStep = 12,
        enabled = true,
        onClipId = "arm_on",
        offClipId = "arm_off",
        audioRepeat = 1,
        audioSeconds = 3,
        vibrateRepeat = 1,
        vibrateSeconds = 1,
        alertKind = kind,
        alertTiming = timing
    )

    private fun channels(raw: Int): List<Int> = MutableList(16) { if (it == 4) raw else 992 }

    @Test
    fun selectorsExposeRequestedOptionsInOrder() {
        assertEquals(listOf("语音", "振动"), FcAlertKind.entries.map { it.label })
        assertEquals(
            listOf("1x", "2x", "3x", "4x", "5x", "1s", "2s", "3s", "4s", "5s"),
            FcAlertTiming.entries.map { it.label }
        )
    }

    @Test
    fun repeatPresetsMapToVoiceAndVibrationCounts() {
        val one = rule(timing = FcAlertTiming.X1)
        assertEquals(1, one.voiceRepeatCount())
        assertEquals(4_000L, one.voiceWindowMs())
        assertEquals(1, one.vibrationRepeatCount())
        assertEquals(1_000L, one.vibrationWindowMs())

        val five = rule(timing = FcAlertTiming.X5)
        assertEquals(5, five.voiceRepeatCount())
        assertEquals(20_000L, five.voiceWindowMs())
        assertEquals(5, five.vibrationRepeatCount())
        assertEquals(1_000L, five.vibrationWindowMs())
    }

    @Test
    fun durationPresetsMapToSecondsWindow() {
        val threeSeconds = rule(timing = FcAlertTiming.S3)
        assertEquals(FcModeRule.MAX_COUNT, threeSeconds.voiceRepeatCount())
        assertEquals(3_000L, threeSeconds.voiceWindowMs())
        assertEquals(1, threeSeconds.vibrationRepeatCount())
        assertEquals(3_000L, threeSeconds.vibrationWindowMs())

        val fiveSeconds = rule(timing = FcAlertTiming.S5)
        assertEquals(FcModeRule.MAX_COUNT, fiveSeconds.voiceRepeatCount())
        assertEquals(5_000L, fiveSeconds.voiceWindowMs())
        assertEquals(1, fiveSeconds.vibrationRepeatCount())
        assertEquals(5_000L, fiveSeconds.vibrationWindowMs())
    }

    @Test
    fun freshlyFetchedRuleIsSilentUntilFirstActualChange() {
        val info = FcModeInfo(0, 1, 0, 0, 0, 12, "ARM") // 900..1200 us
        val fresh = FcModeRule.defaultForMode(info)
        assertTrue(fresh.enabled)
        assertEquals(FcAlertKind.VOICE, fresh.alertKind)
        assertEquals(FcAlertTiming.X1, fresh.alertTiming)

        val engine = FcModeAlertEngine()
        val outside = channels(600) // ~1255 us
        val inside = channels(300)  // ~1068 us
        // Fetch/selector changes defer the baseline to the next fresh frame.
        engine.setRules(listOf(fresh), null)
        assertTrue(engine.onChannels(outside).isEmpty())
        val events = engine.onChannels(inside)
        assertEquals(1, events.size)
        assertTrue(events[0].turningOn)
        assertEquals("ARM", events[0].rule.name)
    }
}
