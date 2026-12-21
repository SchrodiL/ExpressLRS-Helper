package com.elrshelper.remote.voice

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ModeVoiceCatalogTest {

    @Test
    fun catalogHasBothLanguagesForEveryChoice() {
        assertEquals(84, ModeVoiceCatalog.choices.size)
        assertEquals(84, ModeVoiceCatalog.clipIds.size)
        assertTrue(ModeVoiceCatalog.isNoClip(ModeVoiceCatalog.NO_CLIP))
        assertNotNull(ModeVoiceCatalog.rawResources(VoiceLanguage.ZH))
        val zh = ModeVoiceCatalog.rawResources(VoiceLanguage.ZH)
        val en = ModeVoiceCatalog.rawResources(VoiceLanguage.EN)
        assertEquals(83, zh.size)
        assertEquals(83, en.size)
        assertTrue(zh.all { it != 0 })
        assertTrue(en.all { it != 0 })
        assertEquals(83, zh.toSet().size)
        assertEquals(83, en.toSet().size)
        // Every non-silent choice resolves in both languages and is a distinct WAV.
        val all = HashSet<Int>()
        for (choice in ModeVoiceCatalog.choices) {
            if (choice.id == ModeVoiceCatalog.NO_CLIP) {
                assertNull(ModeVoiceCatalog.rawRes(choice.id, VoiceLanguage.ZH))
                assertNull(ModeVoiceCatalog.rawRes(choice.id, VoiceLanguage.EN))
                continue
            }
            val rZh = ModeVoiceCatalog.rawRes(choice.id, VoiceLanguage.ZH)
            val rEn = ModeVoiceCatalog.rawRes(choice.id, VoiceLanguage.EN)
            assertNotNull("missing zh for ${choice.id}", rZh)
            assertNotNull("missing en for ${choice.id}", rEn)
            assertTrue(all.add(rZh!!))
            assertTrue(all.add(rEn!!))
            assertFalse(choice.label.isEmpty())
        }
        assertEquals(166, all.size)
    }

    @Test
    fun modeNamesMapToCatalogKeys() {
        assertEquals("arm", ModeVoiceCatalog.modeKeyForName("ARM"))
        assertEquals("poshold", ModeVoiceCatalog.modeKeyForName("  pos   hold "))
        assertEquals("turtle", ModeVoiceCatalog.modeKeyForName("FLIP OVER AFTER CRASH"))
        assertEquals("nav_wp", ModeVoiceCatalog.modeKeyForName("NAV WP"))
        assertEquals("nav_rth", ModeVoiceCatalog.modeKeyForName("NAV RETURN TO HOME"))
        assertEquals("launch", ModeVoiceCatalog.modeKeyForName("NAV LAUNCH"))
        assertNull(ModeVoiceCatalog.modeKeyForName("BEEPER"))
        assertNull(ModeVoiceCatalog.modeKeyForName(""))
        assertEquals("poshold_on", ModeVoiceCatalog.defaultOnClipId("POS HOLD"))
        assertEquals("poshold_off", ModeVoiceCatalog.defaultOffClipId("POS HOLD"))
        assertEquals(ModeVoiceCatalog.GENERIC_ON, ModeVoiceCatalog.defaultOnClipId("UNKNOWN"))
        assertEquals(ModeVoiceCatalog.GENERIC_OFF, ModeVoiceCatalog.defaultOffClipId("UNKNOWN"))
    }

    @Test
    fun inavBoxNamesMapToCatalogKeys() {
        // Names emitted by the firmware's INAV permanent-ID table (fc_msp.c).
        val expected = mapOf(
            "ARM" to "arm",
            "ANGLE" to "angle",
            "HORIZON" to "horizon",
            "NAV ALTHOLD" to "nav_althold",
            "HEADING HOLD" to "heading_hold",
            "NAV RTH" to "nav_rth",
            "NAV POSHOLD" to "nav_poshold",
            "MANUAL" to "manual",
            "NAV WP" to "nav_wp",
            "AIR MODE" to "airmode",
            "NAV LAUNCH" to "launch",
            "TURTLE" to "turtle",
            "NAV CRUISE" to "nav_cruise",
            "NAV COURSE HOLD" to "nav_course_hold",
            "PREARM" to "prearm"
        )
        for ((name, key) in expected) {
            assertEquals(name, key, ModeVoiceCatalog.modeKeyForName(name))
            assertEquals("${key}_mode", ModeVoiceCatalog.modeOnlyClipId(name))
            assertEquals("${key}_on", ModeVoiceCatalog.defaultOnClipId(name))
            assertEquals("${key}_off", ModeVoiceCatalog.defaultOffClipId(name))
        }
        // INAV-only modes without a dedicated EdgeTX mode clip fall back to generic.
        assertEquals(null, ModeVoiceCatalog.modeOnlyClipId("AUTO TUNE"))
        assertEquals(ModeVoiceCatalog.GENERIC_ON, ModeVoiceCatalog.defaultOnClipId("AUTO TUNE"))
        assertEquals(ModeVoiceCatalog.GENERIC_OFF, ModeVoiceCatalog.defaultOffClipId("AUTO TUNE"))
        // PREARM has dedicated clips (EdgeTX preact.wav for mode/on, off.wav for off).
        assertEquals("prearm_mode", ModeVoiceCatalog.modeOnlyClipId("PREARM"))
        assertEquals("prearm_on", ModeVoiceCatalog.defaultOnClipId("PREARM"))
        assertEquals("prearm_off", ModeVoiceCatalog.defaultOffClipId("PREARM"))
    }

    @Test
    fun everyModeChoiceHasModeOnlyVariantWithBundledAudio() {
        val onChoices = ModeVoiceCatalog.choices.filter { it.kind == ModeClipKind.MODE && it.id.endsWith("_on") }
        assertEquals(27, onChoices.size)
        for (on in onChoices) {
            val base = on.id.removeSuffix("_on")
            val modeId = "${base}_mode"
            assertTrue("missing choice $modeId", modeId in ModeVoiceCatalog.clipIds)
            assertNotNull(ModeVoiceCatalog.rawRes(modeId, VoiceLanguage.ZH))
            assertNotNull(ModeVoiceCatalog.rawRes(modeId, VoiceLanguage.EN))
            val modeChoice = ModeVoiceCatalog.choices.first { it.id == modeId }
            assertTrue(modeChoice.label.endsWith("仅模式"))
            assertTrue(ModeVoiceCatalog.exists(modeId))
        }
        // Unknown modes have no mode-only clip.
        assertNull(ModeVoiceCatalog.modeOnlyClipId("UNKNOWN"))
    }

    @Test
    fun modeOnlyClipIdCanBeSelectedAndRepaired() {
        assertEquals("turtle_mode", ModeVoiceCatalog.repairClipId("turtle_mode", "TURTLE", on = true))
        assertEquals("none", ModeVoiceCatalog.repairClipId("none", "TURTLE", on = false))
        assertEquals("arm_mode", ModeVoiceCatalog.modeOnlyClipId("ARM"))
    }

    @Test
    fun repairClipIdFallsBackOnlyWhenUnknown() {
        assertEquals("acro_on", ModeVoiceCatalog.repairClipId("acro_on", "ANGLE", on = true))
        assertEquals("angle_on", ModeVoiceCatalog.repairClipId("bogus", "ANGLE", on = true))
        assertEquals("angle_off", ModeVoiceCatalog.repairClipId("bogus", "ANGLE", on = false))
        assertEquals(ModeVoiceCatalog.NO_CLIP, ModeVoiceCatalog.repairClipId(ModeVoiceCatalog.NO_CLIP, "ANGLE", on = false))
        assertEquals(ModeVoiceCatalog.GENERIC_OFF, ModeVoiceCatalog.repairClipId("bogus", "UNKNOWN", on = false))
    }

    @Test
    fun languageIdsRoundTrip() {
        assertEquals(VoiceLanguage.ZH, VoiceLanguage.fromId("zh"))
        assertEquals(VoiceLanguage.EN, VoiceLanguage.fromId("en"))
        assertEquals(VoiceLanguage.ZH, VoiceLanguage.fromId(null))
        assertEquals(VoiceLanguage.ZH, VoiceLanguage.fromId("fr"))
        assertEquals(2, VoiceLanguage.entries.size)
    }
}
