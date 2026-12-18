package com.elrshelper.remote.voice

import com.elrshelper.remote.alert.AlertIds
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class VoiceClipTest {

    @Test
    fun tenFixedClipsWithSpecIds() {
        assertEquals(10, VoiceClip.entries.size)
        val ids = VoiceClip.entries.map { it.id }.toSet()
        assertEquals(
            setOf(
                "config_enter", "config_exit", "module_lost", "link_lost", "low_lq", "low_rssi",
                "low_battery", "critical_battery", "gps_lost", "telemetry_lost"
            ),
            ids
        )
        // All 10 raw resources resolve to distinct non-zero IDs.
        val rawIds = VoiceClip.entries.map { it.rawRes }
        assertTrue(rawIds.all { it != 0 })
        assertEquals(10, rawIds.toSet().size)
    }

    @Test
    fun everyEngineAlertMapsToAnAlertClip() {
        assertEquals(8, AlertIds.PRIORITY_ORDER.size)
        for (alertId in AlertIds.PRIORITY_ORDER) {
            val clip = VoiceClip.forAlertId(alertId)
            assertNotNull("missing clip for $alertId", clip)
            assertTrue(clip!!.isAlert)
            assertEquals(alertId, clip.id)
        }
        assertNull(VoiceClip.forAlertId("config_enter"))
        assertNull(VoiceClip.forAlertId("config_exit"))
        assertNull(VoiceClip.forAlertId("unknown"))
    }

    @Test
    fun alertClipPrioritiesFollowEnginePriorityOrder() {
        val order = AlertIds.PRIORITY_ORDER
        for (i in 0 until order.size - 1) {
            val a = VoiceClip.forAlertId(order[i])!!
            val b = VoiceClip.forAlertId(order[i + 1])!!
            assertTrue("${a.name} should be played before ${b.name}", a.priority < b.priority)
        }
        // Config clips are not alerts and sit between alerts by priority.
        assertTrue(VoiceClip.CONFIG_EXIT.priority < VoiceClip.CONFIG_ENTER.priority)
        assertTrue(VoiceClip.entries.all { it.priority in 0..20 })
    }
}
