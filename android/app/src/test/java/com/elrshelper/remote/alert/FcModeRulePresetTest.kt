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
        assertEquals(original.copy(onClipId = "poshold_mode", offClipId = ModeVoiceCatalog.NO_CLIP), updated)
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

        val onOff = unknown.withAudioPreset(FcModeAudioPreset.ON_OFF)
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
    }
}
