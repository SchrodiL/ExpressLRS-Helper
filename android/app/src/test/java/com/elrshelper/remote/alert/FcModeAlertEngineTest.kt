package com.elrshelper.remote.alert

import com.elrshelper.remote.protocol.FcModeInfo
import com.elrshelper.remote.voice.ModeVoiceCatalog
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FcModeAlertEngineTest {

    private fun rule(
        index: Int = 0,
        name: String = "ANGLE",
        aux: Int = 0,
        start: Int = 10,
        end: Int = 20,
        enabled: Boolean = true,
        pid: Int = index
    ): FcModeRule = FcModeRule(
        index = index,
        permanentId = pid,
        name = name,
        auxIndex = aux,
        startStep = start,
        endStep = end,
        enabled = enabled,
        onClipId = "generic_on",
        offClipId = "generic_off",
        audioRepeat = 1,
        audioSeconds = 3,
        vibrateRepeat = 1,
        vibrateSeconds = 1
    )

    private fun channels(raw: Int, others: Int = 992): List<Int> = MutableList(16) { i ->
        if (i == 4) raw else others
    }

    @Test
    fun rangeBoundariesMatchBetaflightAndInav() {
        val r = rule() // 1150..1400 us
        assertFalse(r.isActive(channels(430))) // 1149 us
        assertFalse(r.isActive(channels(431))) // 1149 us (BF floor)
        assertTrue(r.isActive(channels(432)))  // 1150 us inclusive
        assertTrue(r.isActive(channels(830)))  // 1399 us
        assertTrue(r.isActive(channels(831)))  // 1399 us (BF floor)
        assertFalse(r.isActive(channels(832))) // 1400 us exclusive

        val full = rule(start = 0, end = 48)
        assertTrue(full.isActive(channels(172)))  // ~988 us
        assertTrue(full.isActive(channels(1811))) // ~2012 us
        assertFalse(full.isActive(channels(171)))
        assertFalse(full.isActive(channels(1812)))
        assertFalse(full.isActive(List(16) { 0 }))
        assertFalse(full.isActive(List(15) { 992 }))
    }

    @Test
    fun channelUsConvertsRawAndRejectsInvalidInput() {
        val r = rule(aux = 0)
        assertEquals(988, r.channelUs(channels(172)))
        assertEquals(988, r.channelUs(channels(173))) // matches BF crsfReadRawRC
        assertEquals(1500, r.channelUs(channels(992)))
        assertEquals(2012, r.channelUs(channels(1811)))
        assertNull(r.channelUs(channels(171)))
        assertNull(r.channelUs(channels(1812)))
        assertNull(r.channelUs(List(15) { 992 }))
        assertNull(rule(aux = 12).channelUs(channels(992)))
    }

    @Test
    fun auxIndexMapsToCrsfChannelFivePlus() {
        val r = rule(aux = 1) // AUX1 index 1 -> CH6 -> zero-based channel index 5
        assertTrue(r.isActive(List(16) { 992 }.toMutableList().also { it[5] = 600 }))
        assertFalse(r.isActive(List(16) { 992 }.toMutableList().also { it[4] = 600 }))
        assertEquals(6, r.channel)
    }

    @Test
    fun baselineIsSilentThenEdgesFire() {
        val engine = FcModeAlertEngine()
        val r = rule()
        engine.setRules(listOf(r), null)
        // First sample only establishes baseline.
        assertTrue(engine.onChannels(channels(1000)).isEmpty())
        // 1000 raw is below 1150: still inactive.
        assertTrue(engine.onChannels(channels(1000)).isEmpty())
        val on = engine.onChannels(channels(600)) // ~1255 us
        assertEquals(1, on.size)
        assertTrue(on[0].turningOn)
        assertEquals("ANGLE", on[0].rule.name)
        // Staying active does not re-trigger.
        assertTrue(engine.onChannels(channels(650)).isEmpty())
        val off = engine.onChannels(channels(1000))
        assertEquals(1, off.size)
        assertFalse(off[0].turningOn)
        assertTrue(engine.onChannels(channels(1000)).isEmpty())
    }

    @Test
    fun setRulesWithChannelsUsesCurrentStateAsBaseline() {
        val engine = FcModeAlertEngine()
        val r = rule()
        engine.setRules(listOf(r), channels(600)) // active baseline
        assertTrue(engine.onChannels(channels(600)).isEmpty())
        val off = engine.onChannels(channels(1000))
        assertEquals(1, off.size)
        assertFalse(off[0].turningOn)
    }

    @Test
    fun resetBaselineSuppressesTransitionsWhileUnlinked() {
        val engine = FcModeAlertEngine()
        engine.setRules(listOf(rule()), null)
        assertTrue(engine.onChannels(channels(600)).isEmpty()) // baseline active
        engine.resetBaseline()
        assertTrue(engine.onChannels(channels(1000)).isEmpty()) // re-baseline inactive, silent
        val on = engine.onChannels(channels(600))
        assertEquals(1, on.size)
        assertTrue(on[0].turningOn)
    }

    @Test
    fun disabledRulesDoNotFireAndTrackState() {
        val engine = FcModeAlertEngine()
        val disabled = rule(enabled = false)
        engine.setRules(listOf(disabled), channels(1000))
        assertTrue(engine.onChannels(channels(600)).isEmpty())
        // Replace with enabled rule and explicit baseline at the active state.
        engine.setRules(listOf(disabled.copy(enabled = true)), channels(600))
        assertTrue(engine.onChannels(channels(600)).isEmpty())
        val off = engine.onChannels(channels(1000))
        assertEquals(1, off.size)
        assertFalse(off[0].turningOn)
    }

    @Test
    fun onEventsAreOrderedBeforeOffEvents() {
        val engine = FcModeAlertEngine()
        val offRule = rule(index = 0, name = "ANGLE", start = 10, end = 20)
        val onRule = rule(index = 1, name = "HORIZON", start = 20, end = 30)
        engine.setRules(listOf(offRule, onRule), channels(600)) // ANGLE active
        val events = engine.onChannels(channels(1000)) // ~1506 us -> HORIZON active
        assertEquals(2, events.size)
        assertEquals("HORIZON", events[0].rule.name)
        assertTrue(events[0].turningOn)
        assertEquals("ANGLE", events[1].rule.name)
        assertFalse(events[1].turningOn)
    }

    @Test
    fun mergeFetchedKeepsMatchingEditsAndDefaultsNewModes() {
        val old = rule(index = 0, name = "ANGLE", start = 10, end = 20, pid = 1).copy(
            enabled = false,
            onClipId = "acro_on",
            offClipId = ModeVoiceCatalog.NO_CLIP,
            audioRepeat = 3,
            audioSeconds = 6,
            vibrateRepeat = 2,
            vibrateSeconds = 4,
            alertKind = FcAlertKind.VIBRATE,
            alertTiming = FcAlertTiming.S2
        )
        val modes = listOf(
            FcModeInfo(0, 2, 1, 0, 10, 20, "ANGLE"),
            FcModeInfo(1, 2, 2, 1, 20, 30, "POS HOLD")
        )
        val merged = FcModeRule.mergeFetched(modes, listOf(old))
        assertEquals(2, merged.size)
        assertEquals(old.matchKey, merged[0].matchKey)
        assertFalse(merged[0].enabled)
        assertEquals("acro_on", merged[0].onClipId)
        assertEquals(ModeVoiceCatalog.NO_CLIP, merged[0].offClipId)
        assertEquals(3, merged[0].audioRepeat)
        assertEquals(6, merged[0].audioSeconds)
        assertEquals(2, merged[0].vibrateRepeat)
        assertEquals(4, merged[0].vibrateSeconds)
        assertEquals(FcAlertKind.VIBRATE, merged[0].alertKind)
        assertEquals(FcAlertTiming.S2, merged[0].alertTiming)
        // New mode gets catalog defaults and default timing.
        assertEquals(1, merged[1].index)
        assertEquals("poshold_on", merged[1].onClipId)
        assertEquals("poshold_off", merged[1].offClipId)
        assertTrue(merged[1].enabled)
        assertEquals(1, merged[1].audioRepeat)
        assertEquals(3, merged[1].audioSeconds)
        assertEquals(1, merged[1].vibrateRepeat)
        assertEquals(1, merged[1].vibrateSeconds)
        assertEquals(FcAlertKind.VOICE, merged[1].alertKind)
        assertEquals(FcAlertTiming.X1, merged[1].alertTiming)
    }

    @Test
    fun mergeFetchedKeepsDraggedRangeAndUpdatesFcDefault() {
        val dragged = rule(index = 0, name = "ANGLE", aux = 0, start = 5, end = 15, pid = 1).copy(
            fcStartStep = 10,
            fcEndStep = 20,
            onClipId = "angle_mode",
            offClipId = ModeVoiceCatalog.NO_CLIP,
            alertKind = FcAlertKind.VIBRATE,
            alertTiming = FcAlertTiming.S2
        )
        assertFalse(dragged.isRangeDefault)
        val info = FcModeInfo(0, 1, 1, 0, 12, 24, "ANGLE")
        val merged = FcModeRule.mergeFetched(listOf(info), listOf(dragged))
        assertEquals(1, merged.size)
        // Re-reading FC keeps the user's dragged range and alert configuration,
        // while the FC baseline follows the newly read range for 恢复默认.
        assertEquals(5, merged[0].startStep)
        assertEquals(15, merged[0].endStep)
        assertEquals(12, merged[0].fcStartStep)
        assertEquals(24, merged[0].fcEndStep)
        assertFalse(merged[0].isRangeDefault)
        assertEquals("angle_mode", merged[0].onClipId)
        assertEquals(ModeVoiceCatalog.NO_CLIP, merged[0].offClipId)
        assertEquals(FcAlertKind.VIBRATE, merged[0].alertKind)
        assertEquals(FcAlertTiming.S2, merged[0].alertTiming)

        val reset = FcModeRule.resetRangesToFc(merged)
        assertEquals(12, reset[0].startStep)
        assertEquals(24, reset[0].endStep)
        assertTrue(reset[0].isRangeDefault)
    }

    @Test
    fun mergeFetchedUpdatesUntouchedRangeFromFc() {
        val untouched = rule(index = 0, name = "ANGLE", aux = 0, start = 10, end = 20, pid = 1)
        assertTrue(untouched.isRangeDefault)
        val info = FcModeInfo(0, 1, 1, 0, 12, 24, "ANGLE")
        val merged = FcModeRule.mergeFetched(listOf(info), listOf(untouched))
        assertEquals(1, merged.size)
        assertEquals(12, merged[0].startStep)
        assertEquals(24, merged[0].endStep)
        assertEquals(12, merged[0].fcStartStep)
        assertEquals(24, merged[0].fcEndStep)
        assertTrue(merged[0].isRangeDefault)
    }

    @Test
    fun defaultsForKnownAndUnknownModes() {
        val known = FcModeRule.defaultForMode(FcModeInfo(0, 1, 0, 0, 0, 48, "ARM"))
        assertEquals("arm_on", known.onClipId)
        assertEquals("arm_off", known.offClipId)
        assertTrue(known.enabled)
        assertEquals(FcAlertKind.VOICE, known.alertKind)
        assertEquals(FcAlertTiming.X1, known.alertTiming)
        val unknown = FcModeRule.defaultForMode(FcModeInfo(0, 1, 77, 0, 0, 48, "USER1"))
        assertEquals(ModeVoiceCatalog.GENERIC_ON, unknown.onClipId)
        assertEquals(ModeVoiceCatalog.GENERIC_OFF, unknown.offClipId)
    }
}
