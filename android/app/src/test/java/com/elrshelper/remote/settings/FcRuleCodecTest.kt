package com.elrshelper.remote.settings

import com.elrshelper.remote.alert.FcAlertKind
import com.elrshelper.remote.alert.FcAlertTiming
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
        assertTrue(encoded.startsWith("v2\n"))
        assertTrue(encoded.contains("|VIBRATE|S3"))
        val decoded = FcRuleCodec.decodeRules(encoded)
        assertEquals(rules, decoded)
        assertEquals(FcAlertKind.VIBRATE, decoded[0].alertKind)
        assertEquals(FcAlertTiming.S3, decoded[0].alertTiming)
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
        // Wrong field count in v2 is skipped entirely.
        assertTrue(
            FcRuleCodec.decodeRules("v2\n0|1|0|0|20|ANGLE|1|angle_on|angle_off|1|3|1|1\n").isEmpty()
        )
    }

    @Test
    fun modeOnlyAndNoAudioClipsRoundTrip() {
        val rule = sample().copy(onClipId = "poshold_mode", offClipId = "none")
        assertEquals(listOf(rule), FcRuleCodec.decodeRules(FcRuleCodec.encodeRules(listOf(rule))))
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
