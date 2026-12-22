package com.elrshelper.remote.protocol

/**
 * Decode the CRSF link-statistics `rf_mode` byte into the ExpressLRS packet
 * rate label shown on the module screen.
 *
 * ELRS 3.x and 4.x use different `expresslrs_RFrates_e` numberings, so the
 * STATUS-reported module firmware major selects the table. When the major is
 * not known yet, only indices that map to the same label in both tables are
 * parsed; callers fall back to the raw index otherwise.
 */
object RfModeCodec {

    /** ELRS 3.x enum order (RATE_LORA_4HZ ... RATE_FSK_900_1000HZ_8CH). */
    private val legacyLabels: Map<Int, String> = mapOf(
        0 to "4Hz",
        1 to "25Hz",
        2 to "50Hz",
        3 to "100Hz",
        4 to "100 Full",
        5 to "150Hz",
        6 to "200Hz",
        7 to "250Hz",
        8 to "333 Full",
        9 to "500Hz",
        10 to "D250Hz",
        11 to "D500Hz",
        12 to "F500Hz",
        13 to "F1000Hz",
        14 to "D50Hz",
        15 to "200 Full",
        16 to "DK500Hz",
        17 to "K1000Hz",
        18 to "K1000Hz",
        19 to "K1000Full"
    )

    /** ELRS 4.x enum order: 900 MHz 0..11, 2.4 GHz 20..36, dual-band 100..101. */
    private val modernLabels: Map<Int, String> = mapOf(
        // 900 MHz
        0 to "25Hz",
        1 to "50Hz",
        2 to "100Hz",
        3 to "100 Full",
        4 to "150Hz",
        5 to "200Hz",
        6 to "200 Full",
        7 to "250Hz",
        8 to "333 Full",
        9 to "500Hz",
        10 to "D50Hz",
        11 to "K1000Full",
        // 2.4 GHz
        20 to "25Hz",
        21 to "50Hz",
        22 to "100Hz",
        23 to "100 Full",
        24 to "150Hz",
        25 to "200Hz",
        26 to "200 Full",
        27 to "250Hz",
        28 to "333 Full",
        29 to "500Hz",
        30 to "D250Hz",
        31 to "D500Hz",
        32 to "F500Hz",
        33 to "F1000Hz",
        34 to "DK250Hz",
        35 to "DK500Hz",
        36 to "K1000Hz",
        // Dual-band
        100 to "X100Full",
        101 to "X150Hz"
    )

    /**
     * Human-readable packet rate for [index], or null when the index is not
     * known for the given (or still unknown) ELRS module version.
     * [moduleFwMajor] is the module firmware major reported by STATUS
     * (0 = unknown/not received yet).
     */
    fun label(index: Int, moduleFwMajor: Int): String? {
        return when {
            moduleFwMajor >= 4 -> modernLabels[index]
            moduleFwMajor in 1..3 -> legacyLabels[index]
            else -> {
                val legacy = legacyLabels[index]
                val modern = modernLabels[index]
                when {
                    legacy != null && modern != null && legacy != modern -> null
                    modern != null -> modern
                    else -> legacy
                }
            }
        }
    }

    /** Display text for the telemetry metric: parsed rate label or raw index. */
    fun display(index: Int, moduleFwMajor: Int): String =
        label(index, moduleFwMajor) ?: index.toString()
}
