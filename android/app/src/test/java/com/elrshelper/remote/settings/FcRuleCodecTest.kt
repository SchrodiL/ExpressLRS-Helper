package com.elrshelper.remote.settings

import com.elrshelper.remote.alert.FcAlertKind
import com.elrshelper.remote.alert.FcAlertTiming
import com.elrshelper.remote.alert.FcModeAudioPreset
import com.elrshelper.remote.alert.FcModeRule
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FcRuleCodecTest {

    private fun sample(): FcModeRule = FcModeRule(
        index = 2,
        permanentId = 33,
        name = "POS HOLD",
        auxIndex = 4,
        startStep = 9,
        endStep = 41,
        enabled = true,
        onClipId = "poshold_on",
        offClipId = "poshold_off",
        audioRepeat = 2,
        audioSeconds = 5,
        vibrateRepeat = 3,
        vibrateSeconds = 2,
        alertKind = FcAlertKind.VIBRATE,
        alertTiming = FcAlertTiming.S3
    )

    @Test
    fun rulesRoundTrip() {
        val rules = listOf(
            sample(),
            sample().copy(
                index = 5,
                permanentId = 77,
                name = "MY|MODE 中文",
                auxIndex = 0,
                startStep = 0,
                endStep = 48,
                enabled = false,
                onClipId = "none",
                offClipId = "generic_off",
                audioRepeat = 10,
                audioSeconds = 10,
                vibrateRepeat = 1,
                vibrateSeconds = 10
            )
        )
        val encoded = FcRuleCodec.encodeRules(rules)
        assertTrue(encoded.startsWith("v3\n"))
        assertTrue(encoded.contains("|VIBRATE|S3|9|41|ON_OFF"))
        val decoded = FcRuleCodec.decodeRules(encoded)
        assertEquals(rules, decoded)
        assertEquals(FcAlertKind.VIBRATE, decoded[0].alertKind)
        assertEquals(FcAlertTiming.S3, decoded[0].alertTiming)
        assertEquals(FcModeAudioPreset.ON_OFF, decoded[0].alertStyle)
    }

    @Test
    fun legacyV1RulesMigrateToDefaultSelectors() {
        val text = buildString {
            append("v1\n")
            append("0|1|0|0|20|ANGLE|1|angle_on|angle_off|3|6|2|4\n")
        }
        val rules = FcRuleCodec.decodeRules(text)
        assertEquals(1, rules.size)
        assertEquals("ANGLE", rules[0].name)
        assertTrue(rules[0].enabled)
        assertEquals("angle_on", rules[0].onClipId)
        assertEquals(3, rules[0].audioRepeat)
        assertEquals(6, rules[0].audioSeconds)
        assertEquals(2, rules[0].vibrateRepeat)
        assertEquals(4, rules[0].vibrateSeconds)
        assertEquals(FcAlertKind.VOICE, rules[0].alertKind)
        assertEquals(FcAlertTiming.X3, rules[0].alertTiming) // legacy audioRepeat=3 maps to 3x
    }

    @Test
    fun legacyV1TimingFallsBackToSecondsWhenRepeatIsDefault() {
        val text = "v1\n0|1|0|0|20|ANGLE|1|angle_on|angle_off|1|2|1|1\n"
        val rules = FcRuleCodec.decodeRules(text)
        assertEquals(1, rules.size)
        assertEquals(FcAlertKind.VOICE, rules[0].alertKind)
        assertEquals(FcAlertTiming.S2, rules[0].alertTiming)
    }

    @Test
    fun unknownV2SelectorsFallBackToDefaults() {
        val text = "v2\n0|1|0|0|20|ANGLE|1|angle_on|angle_off|1|3|1|1|WHATEVER|99x\n"
        val decoded = FcRuleCodec.decodeRules(text)
        assertEquals(1, decoded.size)
        assertEquals(FcAlertKind.VOICE, decoded[0].alertKind)
        assertEquals(FcAlertTiming.X1, decoded[0].alertTiming)
        assertEquals(FcModeAudioPreset.ON_OFF, decoded[0].alertStyle)
        // Wrong field count in v2 is skipped entirely.
        assertTrue(
            FcRuleCodec.decodeRules("v2\n0|1|0|0|20|ANGLE|1|angle_on|angle_off|1|3|1|1\n").isEmpty()
        )
        // v3 with unknown style falls back to deriving it from clips.
        val v3 = FcRuleCodec.decodeRules(
            "v3\n0|1|0|0|20|ANGLE|1|angle_mode|none|1|3|1|1|VOICE|X1|0|20|WHATEVER\n"
        )
        assertEquals(1, v3.size)
        assertEquals(FcModeAudioPreset.MODE_ONLY, v3[0].alertStyle)
    }

    @Test
    fun modeOnlyAndNoAudioClipsRoundTrip() {
        val rule = sample().copy(
            onClipId = "poshold_mode",
            offClipId = "none",
            fcStartStep = 5,
            fcEndStep = 44,
            alertStyle = FcModeAudioPreset.MODE_ONLY
        )
        val decoded = FcRuleCodec.decodeRules(FcRuleCodec.encodeRules(listOf(rule)))
        assertEquals(listOf(rule), decoded)
        assertEquals(5, decoded[0].fcStartStep)
        assertEquals(44, decoded[0].fcEndStep)
        assertEquals(FcModeAudioPreset.MODE_ONLY, decoded[0].alertStyle)
    }

    @Test
    fun v2RulesMigrateFromClipsAndUseCurrentRangeAsFcDefault() {
        val text = "v2\n" +
            "0|33|4|9|41|POS HOLD|1|poshold_mode|none|1|3|1|1|VOICE|X2\n" +
            "1|34|4|9|41|POS HOLD|1|poshold_on|poshold_off|1|3|1|1|VOICE|X2\n"
        val rules = FcRuleCodec.decodeRules(text)
        assertEquals(2, rules.size)
        assertEquals(FcModeAudioPreset.MODE_ONLY, rules[0].alertStyle)
        assertEquals(FcModeAudioPreset.ON_OFF, rules[1].alertStyle)
        assertEquals(9, rules[0].fcStartStep)
        assertEquals(41, rules[0].fcEndStep)
        assertTrue(rules[0].isRangeDefault)
    }

    @Test
    fun v3InvalidFcRangeFallsBackToEditableRange() {
        val text = "v3\n0|33|4|9|41|POS HOLD|1|poshold_mode|none|1|3|1|1|VOICE|X2|44|5|MODE_ONLY\n"
        val decoded = FcRuleCodec.decodeRules(text)
        assertEquals(1, decoded.size)
        assertEquals(9, decoded[0].fcStartStep)
        assertEquals(41, decoded[0].fcEndStep)
        assertEquals(FcModeAudioPreset.MODE_ONLY, decoded[0].alertStyle)
    }

    @Test
    fun decodeRepairsClampsAndSkipsBadLines() {
        val text = buildString {
            append("v1\n")
            // Valid structure but bad clip IDs, out-of-range timing, start>=end skipped.
            append("0|1|2|5|15|ANGLE|0|bogus_on|bogus_off|99|0|-3|50\n")
            append("1|2|0|20|10|BAD RANGE|1|generic_on|generic_off|1|1|1|1\n")
            append("bad line\n")
            append("2|3|12|1|5|BAD AUX|1|generic_on|generic_off|1|1|1|1\n")
            append("3|4|1|0|48|UNKNOWN MODE|1|generic_on|generic_off|2|3|4|5\n")
        }
        val rules = FcRuleCodec.decodeRules(text)
        assertEquals(2, rules.size)
        assertEquals("ANGLE", rules[0].name)
        assertFalse(rules[0].enabled)
        assertEquals("angle_on", rules[0].onClipId) // repaired to catalog default
        assertEquals("angle_off", rules[0].offClipId)
        assertEquals(10, rules[0].audioRepeat)
        assertEquals(1, rules[0].audioSeconds)
        assertEquals(1, rules[0].vibrateRepeat)
        assertEquals(10, rules[0].vibrateSeconds)
        assertEquals("UNKNOWN MODE", rules[1].name)
        assertEquals("generic_on", rules[1].onClipId)
        assertEquals(2, rules[1].audioRepeat)
        assertEquals(3, rules[1].audioSeconds)
        assertEquals(4, rules[1].vibrateRepeat)
        assertEquals(5, rules[1].vibrateSeconds)
    }

    @Test
    fun invalidTextReturnsEmpty() {
        assertTrue(FcRuleCodec.decodeRules(null).isEmpty())
        assertTrue(FcRuleCodec.decodeRules("").isEmpty())
        assertTrue(FcRuleCodec.decodeRules("v2\n0|1|0|1|2|ARM|1|none|none|1|1|1|1").isEmpty())
        assertTrue(FcRuleCodec.decodeRules("v1\n").isEmpty())
    }

    @Test
    fun metaRoundTripAndValidation() {
        val meta = FcConfigMeta("BTFL", "4.5.5", "1.46", "AETR1234")
        val encoded = FcRuleCodec.encodeMeta(meta)
        assertEquals(meta, FcRuleCodec.decodeMeta(encoded))
        assertNull(FcRuleCodec.decodeMeta(null))
        assertNull(FcRuleCodec.decodeMeta(""))
        assertNull(FcRuleCodec.decodeMeta("a|b|c"))
        assertNull(FcRuleCodec.decodeMeta("a|b|c|d|e"))
    }
}
