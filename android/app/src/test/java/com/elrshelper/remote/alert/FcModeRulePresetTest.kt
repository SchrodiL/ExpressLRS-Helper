package com.elrshelper.remote.alert

import com.elrshelper.remote.voice.ModeVoiceCatalog
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FcModeRulePresetTest {

    private fun rule(
        name: String,
        enabled: Boolean = true,
        onClipId: String = "poshold_on",
        offClipId: String = "poshold_off"
    ): FcModeRule = FcModeRule(
        index = 0,
        permanentId = 33,
        name = name,
        auxIndex = 4,
        startStep = 9,
        endStep = 41,
        enabled = enabled,
        onClipId = onClipId,
        offClipId = offClipId,
        audioRepeat = 3,
        audioSeconds = 7,
        vibrateRepeat = 2,
        vibrateSeconds = 5
    )

    @Test
    fun modeOnlyPlaysModeNameOnEnterOnlyAndKeepsOtherSettings() {
        val original = rule(
            name = "POS HOLD",
            enabled = false,
            onClipId = "generic_on",
            offClipId = "angle_off"
        ).copy(alertKind = FcAlertKind.VIBRATE, alertTiming = FcAlertTiming.X3)
        val updated = original.withAudioPreset(FcModeAudioPreset.MODE_ONLY)
        assertEquals("poshold_mode", updated.onClipId)
        assertEquals(ModeVoiceCatalog.NO_CLIP, updated.offClipId)
        // Only clip IDs change: enabling, timing and vibration remain user-editable values.
        assertFalse(updated.enabled)
        assertEquals(3, updated.audioRepeat)
        assertEquals(7, updated.audioSeconds)
        assertEquals(2, updated.vibrateRepeat)
        assertEquals(5, updated.vibrateSeconds)
        assertEquals(FcAlertKind.VIBRATE, updated.alertKind)
        assertEquals(FcAlertTiming.X3, updated.alertTiming)
        assertEquals(FcModeAudioPreset.MODE_ONLY, updated.alertStyle)
        assertEquals(
            original.copy(
                onClipId = "poshold_mode",
                offClipId = ModeVoiceCatalog.NO_CLIP,
                alertStyle = FcModeAudioPreset.MODE_ONLY
            ),
            updated
        )
    }

    @Test
    fun onOffPlaysBothStateClipsAndDoesNotLockRule() {
        val original = rule(
            name = "NAV RTH",
            enabled = false,
            onClipId = "nav_rth_mode",
            offClipId = ModeVoiceCatalog.NO_CLIP
        )
        val updated = original.withAudioPreset(FcModeAudioPreset.ON_OFF)
        assertEquals("nav_rth_on", updated.onClipId)
        assertEquals("nav_rth_off", updated.offClipId)
        assertEquals(FcModeAudioPreset.ON_OFF, updated.alertStyle)
        assertFalse(updated.enabled)
        assertEquals(3, updated.audioRepeat)
        assertEquals(2, updated.vibrateRepeat)
        // The result is a normal rule; individual fields can still be edited afterwards.
        val manuallyEdited = updated.copy(enabled = true, offClipId = ModeVoiceCatalog.NO_CLIP)
        assertTrue(manuallyEdited.enabled)
        assertEquals(ModeVoiceCatalog.NO_CLIP, manuallyEdited.offClipId)
        assertEquals("nav_rth_on", manuallyEdited.onClipId)
    }

    @Test
    fun unknownModeUsesNoAudioForModeOnlyAndGenericForOnOff() {
        val unknown = rule(name = "AUTO TUNE", onClipId = "poshold_on", offClipId = "poshold_off")
        assertNull(ModeVoiceCatalog.modeOnlyClipId(unknown.name))

        val modeOnly = unknown.withAudioPreset(FcModeAudioPreset.MODE_ONLY)
        assertEquals(ModeVoiceCatalog.NO_CLIP, modeOnly.onClipId)
        assertEquals(ModeVoiceCatalog.NO_CLIP, modeOnly.offClipId)
        assertEquals(FcModeAudioPreset.MODE_ONLY, modeOnly.alertStyle)

        val onOff = unknown.withAudioPreset(FcModeAudioPreset.ON_OFF)
        assertEquals(FcModeAudioPreset.ON_OFF, onOff.alertStyle)
        assertEquals(ModeVoiceCatalog.GENERIC_ON, onOff.onClipId)
        assertEquals(ModeVoiceCatalog.GENERIC_OFF, onOff.offClipId)
    }

    @Test
    fun batchPresetAppliesToEveryRuleAndPreservesOrderAndNonClipFields() {
        val rules = listOf(
            rule(name = "ARM", enabled = true).copy(
                index = 0, permanentId = 0, onClipId = "generic_on", offClipId = "generic_off"
            ),
            rule(name = "TURTLE", enabled = false).copy(
                index = 1, permanentId = 52, onClipId = "generic_on", offClipId = "generic_off"
            ),
            rule(name = "UNKNOWN MODE", enabled = true).copy(
                index = 2, permanentId = 99, onClipId = "generic_on", offClipId = "generic_off"
            )
        )

        val modeOnly = FcModeRule.applyAudioPreset(rules, FcModeAudioPreset.MODE_ONLY)
        assertEquals(listOf("arm_mode", "turtle_mode", "none"), modeOnly.map { it.onClipId })
        assertEquals(listOf("none", "none", "none"), modeOnly.map { it.offClipId })
        assertEquals(listOf(true, false, true), modeOnly.map { it.enabled })
        assertEquals(rules.map { it.index }, modeOnly.map { it.index })
        assertEquals(rules.map { it.audioRepeat }, modeOnly.map { it.audioRepeat })
        assertEquals(rules.map { it.vibrateSeconds }, modeOnly.map { it.vibrateSeconds })
        assertEquals(rules.map { it.alertKind }, modeOnly.map { it.alertKind })
        assertEquals(rules.map { it.alertTiming }, modeOnly.map { it.alertTiming })
        assertTrue(modeOnly.all { it.alertStyle == FcModeAudioPreset.MODE_ONLY })

        val onOff = FcModeRule.applyAudioPreset(rules, FcModeAudioPreset.ON_OFF)
        assertEquals(
            listOf("arm_on", "turtle_on", ModeVoiceCatalog.GENERIC_ON),
            onOff.map { it.onClipId }
        )
        assertEquals(
            listOf("arm_off", "turtle_off", ModeVoiceCatalog.GENERIC_OFF),
            onOff.map { it.offClipId }
        )
        assertEquals(listOf(true, false, true), onOff.map { it.enabled })
        assertTrue(onOff.all { it.alertStyle == FcModeAudioPreset.ON_OFF })
    }

    @Test
    fun perRuleStyleIsEditableAfterQuickPreset() {
        // Quick preset only sets the style; a single rule can switch style back independently.
        val rules = listOf(
            rule(name = "ANGLE").withAudioPreset(FcModeAudioPreset.MODE_ONLY),
            rule(name = "HORIZON").withAudioPreset(FcModeAudioPreset.MODE_ONLY)
        )
        val edited = rules.mapIndexed { i, r ->
            if (i == 0) r.withAudioPreset(FcModeAudioPreset.ON_OFF) else r
        }
        assertEquals(FcModeAudioPreset.ON_OFF, edited[0].alertStyle)
        assertEquals("angle_on", edited[0].onClipId)
        assertEquals("angle_off", edited[0].offClipId)
        assertEquals(FcModeAudioPreset.MODE_ONLY, edited[1].alertStyle)
        assertEquals("horizon_mode", edited[1].onClipId)
        assertEquals(ModeVoiceCatalog.NO_CLIP, edited[1].offClipId)
    }

    @Test
    fun resetRangesRestoresFcOriginalsOnly() {
        val original = rule(name = "ANGLE").copy(
            startStep = 10, endStep = 30, fcStartStep = 8, fcEndStep = 32
        )
        val dragged = original.copy(startStep = 12, endStep = 40, enabled = false)
        assertFalse(dragged.isRangeDefault)
        val reset = FcModeRule.resetRangesToFc(listOf(dragged, original))
        assertEquals(8, reset[0].startStep)
        assertEquals(32, reset[0].endStep)
        assertTrue(reset[0].isRangeDefault)
        assertFalse(reset[0].enabled)
        assertEquals(original.copy(startStep = 8, endStep = 32, enabled = false), reset[0])
        assertTrue(reset[1].isRangeDefault)
    }
}
