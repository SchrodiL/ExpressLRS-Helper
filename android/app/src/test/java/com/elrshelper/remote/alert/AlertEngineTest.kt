package com.elrshelper.remote.alert

import com.elrshelper.remote.protocol.StatusInfo
import com.elrshelper.remote.protocol.Telemetry
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AlertEngineTest {

    // --- helpers ---

    private fun telemetry(
        linkValid: Boolean = true,
        elrsValid: Boolean = true,
        batteryValid: Boolean = true,
        gpsValid: Boolean = true,
        attitudeValid: Boolean = true,
        flightModeValid: Boolean = true,
        channelsValid: Boolean = true,
        moduleConnected: Boolean = true,
        lq: Int = 95,
        rssi1: Int = 60,
        rssi2: Int = 65,
        activeAntenna: Int = 0,
        elrsConnected: Boolean = true,
        elrsArmed: Boolean = false,
        modelMismatch: Boolean = false,
        remainingPct: Int = 80,
        voltageDv: Int = 168,
        cellCount: Int = 4,
        currentDa: Int = 100,
        mode: Int = 0
    ): Telemetry {
        var flags = 0
        if (linkValid) flags = flags or 0x01
        if (elrsValid) flags = flags or 0x02
        if (batteryValid) flags = flags or 0x04
        if (gpsValid) flags = flags or 0x08
        if (attitudeValid) flags = flags or 0x10
        if (flightModeValid) flags = flags or 0x20
        if (channelsValid) flags = flags or 0x40
        if (moduleConnected) flags = flags or 0x80
        var ef = 0
        if (elrsConnected) ef = ef or 0x01
        if (elrsArmed) ef = ef or 0x02
        if (modelMismatch) ef = ef or 0x04
        return Telemetry(
            flags = flags, mode = mode, elrsFlags = ef, uptimeMs = 1000L,
            uplinkRssi1 = rssi1, uplinkRssi2 = rssi2, uplinkLq = lq, uplinkSnr = 8,
            activeAntenna = activeAntenna, rfMode = 1, txPower = 2,
            downlinkRssi = 50, downlinkLq = 90, downlinkSnr = 5, pktsGood = 100, pktsBad = 0,
            statusMessage = "OK",
            batteryVoltageDv = voltageDv, batteryCurrentDa = currentDa, batteryCapacityMah = 500L,
            batteryRemainingPct = remainingPct, batteryCellCount = cellCount,
            gpsLatitudeE7 = 0, gpsLongitudeE7 = 0, gpsGroundspeed = 0, gpsHeading = 0,
            gpsAltitude = 1000, gpsSatellites = 10,
            pitchRaw = 0, rollRaw = 0, yawRaw = 0, flightMode = "ANGLE",
            channels = List(16) { 992 }
        )
    }

    private fun continuousThresholds() = AlertThresholds(alertRepeatMode = AlertRepeatMode.CONTINUOUS)

    private fun connectedEngine(
        t: AlertThresholds = continuousThresholds(),
        nowMs: Long = 0L
    ): AlertEngine {
        val engine = AlertEngine(t)
        engine.setBleConnected(nowMs, true)
        return engine
    }

    private fun status(mode: Int = 1, flags: Int = 0x01, name: String = "M", msg: String = ""): StatusInfo {
        val p = ByteArray(17 + name.toByteArray().size + msg.toByteArray().size)
        p[0] = mode.toByte(); p[1] = flags.toByte(); p[2] = 1; p[3] = 0xEE.toByte()
        val n = name.toByteArray()
        p[15] = n.size.toByte(); n.copyInto(p, 16)
        p[16 + n.size] = msg.toByteArray().size.toByte(); msg.toByteArray().copyInto(p, 17 + n.size)
        return com.elrshelper.remote.protocol.StatusCodec.decode(p)!!
    }

    // --- defaults ---

    @Test
    fun defaultThresholdsMatchSpec() {
        val d = AlertThresholds()
        assertEquals(70, d.lowLq)
        assertEquals(90, d.lowRssi)
        assertEquals(3700, d.lowBatteryCellMv)
        assertEquals(3500, d.criticalBatteryCellMv)
        assertEquals(AlertRepeatMode.SINGLE, d.alertRepeatMode)
        assertEquals(10_000L, d.cooldownMs)
        assertEquals(1, d.alertRepeatCount)
        assertEquals(2_000L, d.telemetryLostMs)
        assertEquals(3_000L, d.telemetryStartupGraceMs)
        assertEquals(2_000L, d.gpsLostMs)
        assertEquals(
            listOf("module_lost", "telemetry_lost", "critical_battery", "link_lost", "gps_lost", "low_battery", "low_rssi", "low_lq"),
            AlertIds.PRIORITY_ORDER
        )
    }

    @Test
    fun defaultSingleModeFiresOncePerEpisode() {
        val engine = connectedEngine(AlertThresholds())
        assertEquals(1, engine.repeatCountFor("low_lq"))
        assertEquals(1, engine.repeatCountFor("critical_battery"))
        assertEquals(listOf("low_lq"), engine.feed(100, telemetry(lq = 50)))
        assertTrue(engine.feed(20_000, telemetry(lq = 50)).isEmpty())
        assertTrue(engine.feed(120_000, telemetry(lq = 50)).isEmpty())
        assertTrue(engine.feed(121_000, telemetry(lq = 95)).isEmpty())
        assertEquals(listOf("low_lq"), engine.feed(122_000, telemetry(lq = 50)))
    }

    // --- healthy baseline ---

    @Test
    fun healthyTelemetryProducesNoAlerts() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry()).isEmpty())
        assertTrue(engine.feed(300, telemetry()).isEmpty())
        assertTrue(engine.tick(1000).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
    }

    @Test
    fun disconnectedEngineIgnoresEverything() {
        val engine = AlertEngine()
        assertTrue(engine.feed(100, telemetry()).isEmpty())
        assertTrue(engine.feedStatus(100, false).isEmpty())
        assertTrue(engine.tick(10_000).isEmpty())
        engine.setBleConnected(0, true)
        engine.setBleConnected(4_000, false)
        assertTrue(engine.tick(10_000).isEmpty())
        assertTrue(engine.feed(10_001, telemetry(voltageDv = 130, cellCount = 4)).isEmpty())
        assertTrue(engine.feedStatus(10_002, false).isEmpty())
        assertTrue(engine.tick(20_000).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
    }

    // --- config mode ---

    @Test
    fun configModePausesTelemetryAlertsAndResumesOnExit() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry()).isEmpty())

        engine.setConfigMode(500, true)
        // Firmware suppresses telemetry notifications while BLE owns config mode.
        assertTrue(engine.tick(5_000).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
        assertFalse(engine.isTelemetryLost(5_000))
        assertFalse(engine.isConditionActive("telemetry_lost"))
        // Even telemetry-derived conditions stay quiet while paused.
        assertTrue(engine.feed(5_100, telemetry(lq = 0, elrsConnected = false, voltageDv = 130, cellCount = 4)).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())

        // Leaving config re-baselines the timeout; the deliberate quiet window is not telemetry_lost.
        engine.setConfigMode(6_000, false)
        assertTrue(engine.tick(8_000).isEmpty())
        assertEquals(listOf("telemetry_lost"), engine.tick(8_001))

        // Fresh telemetry after exiting restores normal evaluation.
        assertTrue(engine.feed(8_100, telemetry()).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
    }

    @Test
    fun configModeStillReportsModuleLostFromStatus() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(moduleConnected = true)).isEmpty())
        engine.setConfigMode(200, true)
        assertEquals(listOf("module_lost"), engine.feedStatus(300, false))
        assertEquals(listOf("module_lost"), engine.activeAlertIds())
        assertTrue(engine.feedStatus(400, true).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
    }

    @Test
    fun reconnectClearsConfigModePause() {
        val engine = connectedEngine()
        engine.setConfigMode(200, true)
        engine.setBleConnected(300, false)
        engine.setBleConnected(400, true)
        assertTrue(engine.feed(500, telemetry()).isEmpty())
        assertEquals(listOf("critical_battery"), engine.feed(600, telemetry(voltageDv = 130, cellCount = 4)))
    }

    // --- telemetry_lost ---

    @Test
    fun telemetryLostWaitsForStartupGraceThenUsesCooldownAndRecovers() {
        val engine = connectedEngine()
        assertTrue(engine.tick(2_999).isEmpty())
        assertEquals(listOf("telemetry_lost"), engine.tick(3_000))
        assertEquals(listOf("telemetry_lost"), engine.activeAlertIds())

        // Active condition, inside cooldown: no spam.
        assertTrue(engine.tick(5_000).isEmpty())
        assertTrue(engine.tick(12_999).isEmpty())
        // Cooldown (10 s) elapsed while still active: re-announce once.
        assertEquals(listOf("telemetry_lost"), engine.tick(13_000))
        assertTrue(engine.tick(14_000).isEmpty())

        // Telemetry resumes immediately after the repeated clip: condition clears.
        assertTrue(engine.feed(14_100, telemetry()).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
        assertTrue(engine.tick(15_000).isEmpty())

        // After the resumed notification, stale for > 2 s triggers again once cooldown allows.
        assertTrue(engine.feed(16_000, telemetry()).isEmpty())
        assertTrue(engine.feed(18_000, telemetry()).isEmpty()) // 2.0 s exactly -> not yet
        // 18_001 would be > 2 s; advance with a tick slightly later
        assertTrue(engine.tick(20_001).isEmpty()) // telemetry_lost re-activated, but within 10 s of 13_000
        assertTrue(engine.isConditionActive("telemetry_lost"))
        assertEquals(20_001 - 13_000L, 7_001L)
        // Still within cooldown until 23_000
        assertTrue(engine.tick(22_999).isEmpty())
        assertEquals(listOf("telemetry_lost"), engine.tick(23_000))
    }

    @Test
    fun telemetryLostUsesTwoSecondTimeoutAfterLastNotification() {
        val engine = connectedEngine()
        assertTrue(engine.feed(500, telemetry()).isEmpty())
        assertTrue(engine.tick(2_500).isEmpty()) // exactly 2.0 s: strict "> 2 s" not reached
        assertEquals(listOf("telemetry_lost"), engine.tick(2_501))
        assertTrue(engine.isTelemetryLost(2_501))
    }

    @Test
    fun telemetryLostDoesNotFireWhenTelemetryKeepsArriving() {
        val engine = connectedEngine()
        var t = 250L
        while (t <= 12_000L) {
            assertTrue(engine.feed(t, telemetry()).isEmpty())
            t += 250L
        }
        assertTrue(engine.tick(12_100).isEmpty())
    }

    // --- module_lost ---

    @Test
    fun moduleLostWhenTelemetryFlagClearsAfterBeingTrue() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(moduleConnected = true)).isEmpty())
        assertEquals(listOf("module_lost"), engine.feed(300, telemetry(moduleConnected = false)))
        assertTrue(engine.isConditionActive("module_lost"))

        // Still active, inside cooldown.
        assertTrue(engine.feed(600, telemetry(moduleConnected = false)).isEmpty())

        // Recovery clears the active condition.
        assertTrue(engine.feed(900, telemetry(moduleConnected = true)).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())

        // Re-trigger inside cooldown is suppressed but marked active again.
        assertTrue(engine.feed(1_200, telemetry(moduleConnected = false)).isEmpty())
        assertTrue(engine.isConditionActive("module_lost"))

        // Keep telemetry fresh while waiting for the 10 s cooldown from 300 ms.
        var t = 2_700L
        while (t < 10_300L) {
            assertTrue("unexpected alert at $t", engine.feed(t, telemetry(moduleConnected = false)).isEmpty())
            t += 1_500L
        }
        assertEquals(listOf("module_lost"), engine.feed(10_300, telemetry(moduleConnected = false)))
    }

    @Test
    fun moduleLostWhenStatusReportsModuleDisconnected() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry()).isEmpty())
        assertEquals(listOf("module_lost"), engine.feedStatus(150, false))
        assertTrue(engine.isConditionActive("module_lost"))
        assertTrue(engine.feedStatus(200, true).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
        assertTrue(engine.feedStatus(300, false).isEmpty()) // within cooldown
        assertTrue(engine.isConditionActive("module_lost"))
        // StatusInfo overload behaves identically.
        val engine2 = connectedEngine()
        assertTrue(engine2.feedStatus(100, status(flags = 0x01)).isEmpty())
        assertEquals(listOf("module_lost"), engine2.feedStatus(150, status(flags = 0x00)))
        assertTrue(engine2.feedStatus(200, status(flags = 0x01)).isEmpty())
        assertTrue(engine2.activeAlertIds().isEmpty())
    }

    @Test
    fun moduleLostRequiresModuleToHaveBeenConnectedBefore() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(moduleConnected = false)).isEmpty())
        assertTrue(engine.feed(200, telemetry(moduleConnected = false)).isEmpty())
        assertFalse(engine.isConditionActive("module_lost"))

        // Status-only connection tracking also needs a previous true.
        val engine2 = connectedEngine()
        assertTrue(engine2.feedStatus(100, false).isEmpty())
        assertTrue(engine2.feedStatus(200, true).isEmpty())
        assertEquals(listOf("module_lost"), engine2.feedStatus(300, false))
    }

    // --- link_lost / low_lq / low_rssi ---

    @Test
    fun linkLostWhenUplinkLqIsZeroAndLinkValid() {
        val engine = connectedEngine()
        assertEquals(listOf("link_lost"), engine.feed(100, telemetry(lq = 0, rssi1 = 10)))
        assertEquals(listOf("link_lost"), engine.activeAlertIds()) // no low_lq / low_rssi alongside link_lost
        assertTrue(engine.feed(300, telemetry(lq = 90, rssi1 = 60)).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
        // Re-trigger inside cooldown suppressed.
        assertTrue(engine.feed(500, telemetry(lq = 0)).isEmpty())
        assertTrue(engine.isConditionActive("link_lost"))
    }

    @Test
    fun linkLostWhenElrsNotConnectedAndElrsValid() {
        val engine = connectedEngine()
        assertEquals(listOf("link_lost"), engine.feed(100, telemetry(elrsConnected = false)))
        assertTrue(engine.feed(200, telemetry(elrsConnected = false)).isEmpty())
        assertTrue(engine.feed(300, telemetry(elrsConnected = true)).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
    }

    @Test
    fun linkLostRequiresLinkValidFlag() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(linkValid = false, lq = 0)).isEmpty())
        assertTrue(engine.feed(200, telemetry(linkValid = false, lq = 0, elrsConnected = false)).isEmpty())
        assertTrue(engine.feed(300, telemetry(linkValid = false, rssi1 = 1, lq = 10)).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
        // Once link valid returns with bad values, the rules apply.
        assertEquals(listOf("link_lost"), engine.feed(400, telemetry(linkValid = true, lq = 0)))
    }

    @Test
    fun lowLqThresholdBoundaryAndGating() {
        val a = connectedEngine()
        assertEquals(listOf("low_lq"), a.feed(100, telemetry(lq = 69)))
        assertTrue(a.feed(200, telemetry(lq = 70)).isEmpty()) // recovered at threshold
        assertTrue(a.activeAlertIds().isEmpty())

        val b = connectedEngine()
        assertTrue(b.feed(100, telemetry(lq = 70)).isEmpty())
        assertTrue(b.feed(200, telemetry(lq = 71)).isEmpty())
        assertEquals(listOf("low_lq"), b.feed(300, telemetry(lq = 50)))
        assertTrue(b.feed(400, telemetry(lq = 60)).isEmpty()) // still active, within cooldown
        assertTrue(b.isConditionActive("low_lq"))

        val c = connectedEngine()
        assertTrue(c.feed(100, telemetry(lq = 50, linkValid = false)).isEmpty())

        val d = connectedEngine()
        assertEquals(listOf("link_lost"), d.feed(100, telemetry(lq = 0)))
        assertFalse(d.isConditionActive("low_lq"))
    }

    @Test
    fun lowRssiUsesActiveAntennaMagnitudeAndThreshold() {
        // RSSI is a positive dBm magnitude: larger means weaker. active antenna 0 -> RSSI1 above 90
        val a = connectedEngine()
        assertEquals(listOf("low_rssi"), a.feed(100, telemetry(activeAntenna = 0, rssi1 = 91, rssi2 = 10)))
        assertTrue(a.feed(200, telemetry(activeAntenna = 0, rssi1 = 90, rssi2 = 10)).isEmpty())
        assertTrue(a.activeAlertIds().isEmpty())
        assertTrue(a.feed(300, telemetry(activeAntenna = 0, rssi1 = 89, rssi2 = 200)).isEmpty())

        // active antenna 1 -> RSSI2 is used
        val b = connectedEngine()
        assertTrue(b.feed(100, telemetry(activeAntenna = 1, rssi1 = 200, rssi2 = 50)).isEmpty())
        assertEquals(listOf("low_rssi"), b.feed(200, telemetry(activeAntenna = 1, rssi1 = 5, rssi2 = 91)))
        assertTrue(b.feed(300, telemetry(activeAntenna = 1, rssi1 = 5, rssi2 = 90)).isEmpty())
        assertTrue(b.activeAlertIds().isEmpty())

        // invalid link flag gates low_rssi
        val c = connectedEngine()
        assertTrue(c.feed(100, telemetry(linkValid = false, rssi1 = 95, rssi2 = 95)).isEmpty())
    }

    // --- battery ---

    @Test
    fun batteryPercentAloneDoesNotTriggerAlerts() {
        // Thresholds now use per-cell voltage only; remaining percentage is ignored.
        val a = connectedEngine()
        assertTrue(a.feed(100, telemetry(remainingPct = 1, voltageDv = 168, cellCount = 4)).isEmpty())
        assertTrue(a.activeAlertIds().isEmpty())
        val b = connectedEngine()
        assertTrue(b.feed(100, telemetry(remainingPct = 5, voltageDv = 168, cellCount = 0)).isEmpty())
        assertTrue(b.activeAlertIds().isEmpty())
    }

    @Test
    fun lowBatteryByPerCellVoltageBoundary() {
        // 14.8 V / 4 cells = 3.70 V/cell -> low
        val a = connectedEngine()
        assertEquals(listOf("low_battery"), a.feed(100, telemetry(remainingPct = 80, voltageDv = 148, cellCount = 4)))
        // 14.9 V / 4 cells = 3.725 V/cell -> ok
        assertTrue(a.feed(200, telemetry(remainingPct = 80, voltageDv = 149, cellCount = 4)).isEmpty())
        assertTrue(a.activeAlertIds().isEmpty())

        // Unknown cell count (0): voltage cannot be used
        val b = connectedEngine()
        assertTrue(b.feed(100, telemetry(remainingPct = 80, voltageDv = 100, cellCount = 0)).isEmpty())

        // 3 cells: 11.1 V -> 3.7 V/cell -> low; 11.2 V -> 3.733 -> ok
        val c = connectedEngine()
        assertEquals(listOf("low_battery"), c.feed(100, telemetry(remainingPct = 80, voltageDv = 111, cellCount = 3)))
        assertTrue(c.feed(200, telemetry(remainingPct = 80, voltageDv = 112, cellCount = 3)).isEmpty())
        assertTrue(c.activeAlertIds().isEmpty())

        // batteryValid flag clear: never fires
        val d = connectedEngine()
        assertTrue(d.feed(100, telemetry(batteryValid = false, voltageDv = 99, cellCount = 3)).isEmpty())
        assertTrue(d.activeAlertIds().isEmpty())
    }

    @Test
    fun criticalBatteryTriggersAndSuppressesLowBattery() {
        // 4 cells at 3.50 V/cell (14.0 V) -> critical
        val a = connectedEngine()
        assertEquals(listOf("critical_battery"), a.feed(100, telemetry(voltageDv = 140, cellCount = 4)))
        assertEquals(listOf("critical_battery"), a.activeAlertIds())
        assertFalse(a.isConditionActive("low_battery"))

        val b = connectedEngine()
        assertEquals(listOf("critical_battery"), b.feed(100, telemetry(voltageDv = 139, cellCount = 4)))

        // per-cell 3.5 V/cell with 3 cells -> 10.5 V -> critical
        val c = connectedEngine()
        assertEquals(listOf("critical_battery"), c.feed(100, telemetry(voltageDv = 105, cellCount = 3)))
        assertFalse(c.isConditionActive("low_battery"))

        // 3 cells at 3.6 V/cell (10.8 V) -> low but not critical
        val d = connectedEngine()
        assertEquals(listOf("low_battery"), d.feed(100, telemetry(voltageDv = 108, cellCount = 3)))
        assertEquals(listOf("low_battery"), d.activeAlertIds())

        // boundary: 3.70 V/cell -> low_battery but not critical
        val e = connectedEngine()
        assertEquals(listOf("low_battery"), e.feed(100, telemetry(voltageDv = 148, cellCount = 4)))
        assertFalse(e.isConditionActive("critical_battery"))

        // 3.71 V/cell -> healthy
        val e1 = connectedEngine()
        assertTrue(e1.feed(100, telemetry(voltageDv = 149, cellCount = 4)).isEmpty())

        // healthy: 4.2 V/cell -> nothing, even with a low remaining percentage
        val e2 = connectedEngine()
        assertTrue(e2.feed(100, telemetry(remainingPct = 1, voltageDv = 168, cellCount = 4)).isEmpty())

        // critical not triggered with batteryValid false
        val f = connectedEngine()
        assertTrue(f.feed(100, telemetry(batteryValid = false, voltageDv = 90, cellCount = 3)).isEmpty())
    }

    @Test
    fun allAlertsShareTheSameCooldownInterval() {
        // critical_battery uses the merged default 10 s cooldown
        val critical = connectedEngine()
        assertEquals(listOf("critical_battery"), critical.feed(100, telemetry(voltageDv = 132, cellCount = 4)))
        var t = 1_600L
        while (t < 10_100L) {
            assertTrue("unexpected alert at $t", critical.feed(t, telemetry(voltageDv = 132, cellCount = 4)).isEmpty())
            t += 1_500L
        }
        assertEquals(listOf("critical_battery"), critical.feed(10_100, telemetry(voltageDv = 132, cellCount = 4)))

        // low_battery uses the same default 10 s cooldown
        val low = connectedEngine()
        assertEquals(listOf("low_battery"), low.feed(100, telemetry(voltageDv = 144, cellCount = 4)))
        t = 1_600L
        while (t < 10_100L) {
            assertTrue("unexpected alert at $t", low.feed(t, telemetry(voltageDv = 144, cellCount = 4)).isEmpty())
            t += 1_500L
        }
        assertEquals(listOf("low_battery"), low.feed(10_100, telemetry(voltageDv = 144, cellCount = 4)))
    }

    @Test
    fun singleModeFiresConfiguredCountOncePerEpisode() {
        val engine = connectedEngine(
            AlertThresholds(alertRepeatMode = AlertRepeatMode.SINGLE, alertRepeatCount = 3)
        )
        assertEquals(listOf("low_lq"), engine.feed(100, telemetry(lq = 50)))
        assertEquals(3, engine.repeatCountFor("low_lq"))
        assertEquals(3, engine.repeatCountFor("critical_battery"))
        // Still active: SINGLE mode must not re-fire even long after the interval.
        assertTrue(engine.feed(20_000, telemetry(lq = 50)).isEmpty())
        assertTrue(engine.feed(120_000, telemetry(lq = 50)).isEmpty())
        // Recovery re-arms the next trigger.
        assertTrue(engine.feed(121_000, telemetry(lq = 95)).isEmpty())
        assertEquals(listOf("low_lq"), engine.feed(122_000, telemetry(lq = 50)))
    }

    @Test
    fun mergedSingleModeAppliesToCriticalBattery() {
        val engine = connectedEngine(
            AlertThresholds(
                alertRepeatMode = AlertRepeatMode.SINGLE,
                alertRepeatCount = 2
            )
        )
        assertEquals(2, engine.repeatCountFor("low_lq"))
        assertEquals(2, engine.repeatCountFor("critical_battery"))
        val criticalT = telemetry(voltageDv = 132, cellCount = 4)
        assertEquals(listOf("critical_battery"), engine.feed(100, criticalT))
        assertTrue(engine.feed(20_000, criticalT).isEmpty())
        assertTrue(engine.feed(200_000, criticalT).isEmpty())
        // Recovery re-arms the next trigger.
        assertTrue(engine.feed(200_100, telemetry()).isEmpty())
        assertEquals(listOf("critical_battery"), engine.feed(200_200, criticalT))
    }

    // --- gps_lost ---

    @Test
    fun gpsLostFiresAfterTwoSecondsStaleAndClearsOnRecovery() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(gpsValid = true)).isEmpty())
        assertTrue(engine.feed(300, telemetry(gpsValid = false)).isEmpty()) // just became stale
        assertTrue(engine.feed(1_000, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.feed(2_100, telemetry(gpsValid = false)).isEmpty()) // exactly 2.0 s after last valid
        assertEquals(listOf("gps_lost"), engine.feed(2_101, telemetry(gpsValid = false)))
        assertTrue(engine.isConditionActive("gps_lost"))

        // Still stale, inside cooldown.
        assertTrue(engine.feed(3_000, telemetry(gpsValid = false)).isEmpty())

        // GPS returns: condition clears.
        assertTrue(engine.feed(3_100, telemetry(gpsValid = true)).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())

        // Lost again: timer restarts from the last valid sample (3_100).
        assertTrue(engine.feed(3_300, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.feed(5_100, telemetry(gpsValid = false)).isEmpty()) // exactly 2.0 s
        // 5_101: condition active again, but 10 s cooldown from 2_101 has not elapsed.
        assertTrue(engine.feed(5_101, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.isConditionActive("gps_lost"))
    }

    @Test
    fun gpsLostUsesTickWhenOnlyInvalidTelemetryArrives() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(gpsValid = true)).isEmpty())
        assertTrue(engine.feed(200, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.tick(2_100).isEmpty()) // 2_100 - 100 = 2000 -> not > 2000
        assertEquals(listOf("gps_lost"), engine.tick(2_101))
    }

    @Test
    fun gpsLostDoesNotFireIfGpsWasNeverValid() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.feed(300, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.feed(600, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.feed(900, telemetry(gpsValid = false)).isEmpty())
        assertTrue(engine.tick(1_000).isEmpty())
        assertFalse(engine.isConditionActive("gps_lost"))
    }

    @Test
    fun gpsLostIsSuppressedWhenTelemetryItselfIsStale() {
        val engine = connectedEngine()
        assertTrue(engine.feed(100, telemetry(gpsValid = true)).isEmpty())
        assertTrue(engine.feed(200, telemetry(gpsValid = false)).isEmpty())
        // No telemetry until 2_400: stale > 2 s -> telemetry_lost, not gps_lost.
        assertEquals(listOf("telemetry_lost"), engine.tick(2_400))
        assertEquals(listOf("telemetry_lost"), engine.activeAlertIds())
        assertFalse(engine.isConditionActive("gps_lost"))
    }

    // --- stale telemetry and priority ---

    @Test
    fun staleTelemetryClearsDerivedAlertsAndOnlyTelemetryLostFires() {
        val engine = connectedEngine()
        val bad = telemetry(lq = 50, rssi1 = 95, voltageDv = 144, cellCount = 4)
        assertEquals(listOf("low_battery", "low_rssi", "low_lq"), engine.feed(100, bad))
        assertEquals(listOf("low_battery", "low_rssi", "low_lq"), engine.activeAlertIds())

        // 2.001 s with no telemetry notification -> telemetry_lost replaces derived conditions.
        assertEquals(listOf("telemetry_lost"), engine.tick(2_101))
        assertEquals(listOf("telemetry_lost"), engine.activeAlertIds())
        assertFalse(engine.isConditionActive("low_battery"))
        assertFalse(engine.isConditionActive("low_rssi"))
        assertFalse(engine.isConditionActive("low_lq"))

        // Telemetry returns healthy: telemetry_lost clears, nothing else fires.
        assertTrue(engine.feed(2_200, telemetry()).isEmpty())
        assertTrue(engine.activeAlertIds().isEmpty())
    }

    @Test
    fun priorityOrderingModuleCriticalLinkAndSuppressionRules() {
        val engine = connectedEngine()
        assertTrue(engine.feed(50, telemetry()).isEmpty()) // module has been seen connected
        val bad = telemetry(
            moduleConnected = false,
            elrsConnected = false,
            lq = 0,
            rssi1 = 5,
            voltageDv = 130,
            cellCount = 4
        )
        val fired = engine.feed(100, bad)
        assertEquals(listOf("module_lost", "critical_battery", "link_lost"), fired)
        assertEquals(listOf("module_lost", "critical_battery", "link_lost"), engine.activeAlertIds())
        assertFalse(engine.isConditionActive("low_battery"))
        assertFalse(engine.isConditionActive("low_rssi"))
        assertFalse(engine.isConditionActive("low_lq"))
    }

    @Test
    fun priorityOrderingCriticalThenLowRssiThenLowLq() {
        val engine = connectedEngine()
        val fired = engine.feed(100, telemetry(lq = 50, rssi1 = 95, voltageDv = 130, cellCount = 4))
        assertEquals(listOf("critical_battery", "low_rssi", "low_lq"), fired)
        assertFalse(engine.isConditionActive("low_battery"))
    }

    // --- thresholds update ---

    @Test
    fun updateThresholdsChangesRulesImmediately() {
        val engine = connectedEngine()
        engine.updateThresholds(
            AlertThresholds(
                lowLq = 90,
                lowRssi = 40,
                lowBatteryCellMv = 3600,
                criticalBatteryCellMv = 3400,
                alertRepeatMode = AlertRepeatMode.CONTINUOUS,
                cooldownMs = 1_000L
            )
        )
        val t = telemetry(lq = 85, rssi1 = 45, voltageDv = 144, cellCount = 4)
        assertEquals(listOf("low_battery", "low_rssi", "low_lq"), engine.feed(100, t))
        // custom cooldown 1_000 ms
        assertTrue(engine.feed(600, t).isEmpty())
        assertEquals(listOf("low_battery", "low_rssi", "low_lq"), engine.feed(1_100, t))

        // Raising the critical cell threshold makes 3.6 V/cell critical and suppresses low_battery.
        engine.updateThresholds(
            AlertThresholds(
                lowLq = 90, lowRssi = 40,
                lowBatteryCellMv = 3600, criticalBatteryCellMv = 4300,
                alertRepeatMode = AlertRepeatMode.CONTINUOUS,
                cooldownMs = 1_000L
            )
        )
        val fired = engine.feed(1_200, t)
        assertEquals(listOf("critical_battery"), fired)
        assertFalse(engine.isConditionActive("low_battery"))
    }

    // --- reconnect ---

    @Test
    fun reconnectResetsStateAndCooldownMemory() {
        val engine = connectedEngine()
        assertEquals(listOf("low_battery"), engine.feed(100, telemetry(voltageDv = 144, cellCount = 4)))
        engine.setBleConnected(200, false)
        assertTrue(engine.activeAlertIds().isEmpty())
        assertTrue(engine.tick(300).isEmpty())

        engine.setBleConnected(400, true)
        assertEquals(listOf("low_battery"), engine.feed(500, telemetry(voltageDv = 144, cellCount = 4)))
        // Calling setBleConnected(true) again while connected must not reset cooldown state.
        engine.setBleConnected(600, true)
        assertTrue(engine.feed(700, telemetry(voltageDv = 144, cellCount = 4)).isEmpty())
    }
}
