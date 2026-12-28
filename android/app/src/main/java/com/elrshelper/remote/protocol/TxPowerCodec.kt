package com.elrshelper.remote.protocol

/**
 * Decode the CRSF link-statistics `uplink_TX_Power` byte into the nominal
 * ExpressLRS TX power shown on the module screen.
 *
 * Indices 0..5 follow the CRSF enum; ELRS adds 2000 mW at 6, then 250 mW at
 * 7 and 50 mW at 8 (ExpressLRS `powerToCrsfPower()` / EdgeTX power table).
 */
object TxPowerCodec {

    private val milliwattsByIndex: Map<Int, Int> = mapOf(
        0 to 0,
        1 to 10,
        2 to 25,
        3 to 100,
        4 to 500,
        5 to 1000,
        6 to 2000,
        7 to 250,
        8 to 50
    )

    /** Nominal TX power in mW for [index], or null when unknown. */
    fun milliwatts(index: Int): Int? = milliwattsByIndex[index]

    /** Display text for the telemetry metric: parsed mW value or "--". */
    fun display(index: Int): String =
        milliwatts(index)?.let { "${it}mW" } ?: "--"
}
