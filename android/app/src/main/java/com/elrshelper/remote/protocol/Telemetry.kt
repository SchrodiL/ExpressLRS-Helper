package com.elrshelper.remote.protocol

import kotlin.math.PI

/**
 * Decoded telemetry event (opcode 0xE0, 128-byte payload).
 * Numeric fields keep their raw wire values; computed helpers convert units.
 */
data class Telemetry(
    val flags: Int,
    val mode: Int,
    val elrsFlags: Int,
    val uptimeMs: Long,

    val uplinkRssi1: Int,
    val uplinkRssi2: Int,
    val uplinkLq: Int,
    val uplinkSnr: Int,
    val activeAntenna: Int,
    val rfMode: Int,
    val txPower: Int,

    val downlinkRssi: Int,
    val downlinkLq: Int,
    val downlinkSnr: Int,
    val pktsGood: Int,
    val pktsBad: Int,
    val statusMessage: String,

    val batteryVoltageDv: Int,
    val batteryCurrentDa: Int,
    val batteryCapacityMah: Long,
    val batteryRemainingPct: Int,
    val batteryCellCount: Int,

    val gpsLatitudeE7: Int,
    val gpsLongitudeE7: Int,
    val gpsGroundspeed: Int,
    val gpsHeading: Int,
    val gpsAltitude: Int,
    val gpsSatellites: Int,

    val pitchRaw: Int,
    val rollRaw: Int,
    val yawRaw: Int,
    val flightMode: String,

    val channels: List<Int>,

    /** Byte 126: 0..254 = RX Model ID, 0xFE = Off, 0xFF = unknown/unfetched. */
    val rxModelIdRaw: Int = RX_MODEL_ID_UNKNOWN
) {
    // flags byte (offset 0)
    val linkValid: Boolean get() = (flags and 0x01) != 0
    val elrsValid: Boolean get() = (flags and 0x02) != 0
    val batteryValid: Boolean get() = (flags and 0x04) != 0
    val gpsValid: Boolean get() = (flags and 0x08) != 0
    val attitudeValid: Boolean get() = (flags and 0x10) != 0
    val flightModeValid: Boolean get() = (flags and 0x20) != 0
    val channelsValid: Boolean get() = (flags and 0x40) != 0
    val moduleConnected: Boolean get() = (flags and 0x80) != 0

    // ELRS status bits (offset 2)
    val elrsConnected: Boolean get() = (elrsFlags and 0x01) != 0
    val elrsArmed: Boolean get() = (elrsFlags and 0x02) != 0
    val elrsModelMismatch: Boolean get() = (elrsFlags and 0x04) != 0

    val isConfigMode: Boolean get() = mode == 1

    /** RX Model ID text for the mismatch warning; null when not read yet. */
    val rxModelIdText: String?
        get() = when (rxModelIdRaw) {
            RX_MODEL_ID_UNKNOWN -> null
            RX_MODEL_ID_OFF -> "Off"
            else -> rxModelIdRaw.toString()
        }

    /** Active antenna 0 -> RSSI1, 1 -> RSSI2. */
    val activeRssi: Int get() = if (activeAntenna == 0) uplinkRssi1 else uplinkRssi2

    val batteryVoltageV: Double get() = batteryVoltageDv / 10.0
    val batteryCurrentA: Double get() = batteryCurrentDa / 10.0

    /** Per-cell voltage in volts, or null when cell count is unknown (0). */
    val batteryPerCellV: Double?
        get() = if (batteryCellCount > 0) batteryVoltageDv / 10.0 / batteryCellCount else null

    val gpsLatitudeDeg: Double get() = gpsLatitudeE7 / 1e7
    val gpsLongitudeDeg: Double get() = gpsLongitudeE7 / 1e7
    val gpsGroundspeedKmh: Double get() = gpsGroundspeed / 10.0
    val gpsHeadingDeg: Double get() = gpsHeading / 100.0
    val gpsAltitudeM: Double get() = (gpsAltitude - 1000).toDouble()

    val pitchDeg: Double get() = pitchRaw * 180.0 / (10000.0 * PI)
    val rollDeg: Double get() = rollRaw * 180.0 / (10000.0 * PI)
    val yawDeg: Double get() = yawRaw * 180.0 / (10000.0 * PI)

    companion object {
        const val RX_MODEL_ID_UNKNOWN = 0xFF
        const val RX_MODEL_ID_OFF = 0xFE
    }
}

object TelemetryCodec {
    /**
     * ELRS link stats carry RSSI as a signed negative int8 on the wire (e.g.
     * -48 dBm -> 0xD0 = 208); older helper builds forwarded that raw byte.
     * Normalise both encodings to the positive dBm magnitude used everywhere
     * in the app (alerts compare magnitude, UI adds the minus sign).
     */
    fun rssiMagnitude(raw: Int): Int = when {
        raw == 0 -> 0
        raw >= 128 -> 256 - raw
        else -> raw
    }

    /**
     * Decode a 128-byte telemetry event payload. Returns null when the payload
     * length is not exactly 128 bytes.
     */
    fun decode(payload: ByteArray): Telemetry? {
        if (payload.size != ProtocolConstants.TELEMETRY_PAYLOAD_SIZE) return null
        val channels = ArrayList<Int>(16)
        for (i in 0 until 16) {
            channels.add(Le.u16(payload, 94 + i * 2))
        }
        return Telemetry(
            flags = Le.u8(payload, 0),
            mode = Le.u8(payload, 1),
            elrsFlags = Le.u8(payload, 2),
            uptimeMs = Le.u32(payload, 4),
            uplinkRssi1 = rssiMagnitude(Le.u8(payload, 8)),
            uplinkRssi2 = rssiMagnitude(Le.u8(payload, 9)),
            uplinkLq = Le.u8(payload, 10),
            uplinkSnr = Le.i8(payload, 11),
            activeAntenna = Le.u8(payload, 12),
            rfMode = Le.u8(payload, 13),
            txPower = Le.u8(payload, 14),
            downlinkRssi = rssiMagnitude(Le.u8(payload, 15)),
            downlinkLq = Le.u8(payload, 16),
            downlinkSnr = Le.i8(payload, 17),
            pktsGood = Le.u16(payload, 18),
            pktsBad = Le.u8(payload, 20),
            statusMessage = Le.paddedUtf8(payload, 22, 24),
            batteryVoltageDv = Le.i16(payload, 46),
            batteryCurrentDa = Le.i16(payload, 48),
            batteryCapacityMah = Le.u32(payload, 50),
            batteryRemainingPct = Le.u8(payload, 54),
            batteryCellCount = Le.u8(payload, 55),
            gpsLatitudeE7 = Le.i32(payload, 56),
            gpsLongitudeE7 = Le.i32(payload, 60),
            gpsGroundspeed = Le.u16(payload, 64),
            gpsHeading = Le.u16(payload, 66),
            gpsAltitude = Le.u16(payload, 68),
            gpsSatellites = Le.u8(payload, 70),
            pitchRaw = Le.i16(payload, 72),
            rollRaw = Le.i16(payload, 74),
            yawRaw = Le.i16(payload, 76),
            flightMode = Le.paddedUtf8(payload, 78, 16),
            channels = channels,
            rxModelIdRaw = Le.u8(payload, 126)
        )
    }
}
