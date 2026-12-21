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
        assertEquals(150, ModeVoiceCatalog.choices.size)
        assertEquals(150, ModeVoiceCatalog.clipIds.size)
        assertTrue(ModeVoiceCatalog.isNoClip(ModeVoiceCatalog.NO_CLIP))
        assertNotNull(ModeVoiceCatalog.rawResources(VoiceLanguage.ZH))
        val zh = ModeVoiceCatalog.rawResources(VoiceLanguage.ZH)
        val en = ModeVoiceCatalog.rawResources(VoiceLanguage.EN)
        assertEquals(149, zh.size)
        assertEquals(149, en.size)
        assertTrue(zh.all { it != 0 })
        assertTrue(en.all { it != 0 })
        assertEquals(149, zh.toSet().size)
        assertEquals(149, en.toSet().size)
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
        assertEquals(298, all.size)
    }

    @Test
    fun modeNamesMapToCatalogKeys() {
        assertEquals("arm", ModeVoiceCatalog.modeKeyForName("ARM"))
        assertEquals("poshold", ModeVoiceCatalog.modeKeyForName("  pos   hold "))
        assertEquals("turtle", ModeVoiceCatalog.modeKeyForName("FLIP OVER AFTER CRASH"))
        assertEquals("nav_wp", ModeVoiceCatalog.modeKeyForName("NAV WP"))
        assertEquals("nav_rth", ModeVoiceCatalog.modeKeyForName("NAV RETURN TO HOME"))
        assertEquals("launch", ModeVoiceCatalog.modeKeyForName("NAV LAUNCH"))
        assertEquals("beeper", ModeVoiceCatalog.modeKeyForName("BEEPER"))
        assertEquals("auto_tune", ModeVoiceCatalog.modeKeyForName("AUTO TUNE"))
        assertEquals("osd_off", ModeVoiceCatalog.modeKeyForName("OSD DISABLE"))
        assertNull(ModeVoiceCatalog.modeKeyForName("UNKNOWN MODE"))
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
            "PREARM" to "prearm",
            "BEEPER" to "beeper",
            "OSD OFF" to "osd_off",
            "TELEMETRY" to "telemetry",
            "AUTO TUNE" to "auto_tune",
            "BLACKBOX" to "blackbox",
            "FAILSAFE" to "failsafe",
            "HEADFREE" to "headfree",
            "HEADADJ" to "headadj",
            "HOME RESET" to "home_reset",
            "FPV ANGLE MIX" to "fpv_angle_mix",
            "LEDS OFF" to "leds_off",
            "LIGHTS" to "lights",
            "SERVO AUTOTRIM" to "servo_autotrim",
            "MC BRAKING" to "brake",
            "LOITER CHANGE" to "loiter",
            "AUTO LEVEL TRIM" to "auto_level_trim",
            "SOARING" to "soaring",
            "MISSION CHANGE" to "mission"
        )
        for ((name, key) in expected) {
            assertEquals(name, key, ModeVoiceCatalog.modeKeyForName(name))
            assertEquals("${key}_mode", ModeVoiceCatalog.modeOnlyClipId(name))
            assertEquals("${key}_on", ModeVoiceCatalog.defaultOnClipId(name))
            assertEquals("${key}_off", ModeVoiceCatalog.defaultOffClipId(name))
        }
        // INAV modes without a usable EdgeTX clip still fall back to generic audio.
        assertEquals(null, ModeVoiceCatalog.modeOnlyClipId("CAMSTAB"))
        assertEquals(ModeVoiceCatalog.GENERIC_ON, ModeVoiceCatalog.defaultOnClipId("CAMSTAB"))
        assertEquals(ModeVoiceCatalog.GENERIC_OFF, ModeVoiceCatalog.defaultOffClipId("CAMSTAB"))
        // Newly covered modes have dedicated mode/on/off clips.
        assertEquals("auto_tune_mode", ModeVoiceCatalog.modeOnlyClipId("AUTO TUNE"))
        assertEquals("osd_off_on", ModeVoiceCatalog.defaultOnClipId("OSD DISABLE"))
        assertEquals("osd_off_off", ModeVoiceCatalog.defaultOffClipId("OSD OFF"))
        // PREARM has dedicated clips (EdgeTX preact.wav for mode/on, off.wav for off).
        assertEquals("prearm_mode", ModeVoiceCatalog.modeOnlyClipId("PREARM"))
        assertEquals("prearm_on", ModeVoiceCatalog.defaultOnClipId("PREARM"))
        assertEquals("prearm_off", ModeVoiceCatalog.defaultOffClipId("PREARM"))
    }

    @Test
    fun everyModeChoiceHasModeOnlyVariantWithBundledAudio() {
        val onChoices = ModeVoiceCatalog.choices.filter { it.kind == ModeClipKind.MODE && it.id.endsWith("_on") }
        assertEquals(49, onChoices.size)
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
