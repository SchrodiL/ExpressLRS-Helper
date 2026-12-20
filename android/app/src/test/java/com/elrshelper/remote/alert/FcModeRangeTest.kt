package com.elrshelper.remote.alert

import org.junit.Assert.assertEquals
import org.junit.Test

class FcModeRangeTest {

    @Test
    fun snapsTo25usGridAndClampsToChannelLimits() {
        assertEquals(900, FcModeRange.snapUs(900f))
        assertEquals(900, FcModeRange.snapUs(912f))
        assertEquals(925, FcModeRange.snapUs(913f))
        assertEquals(2100, FcModeRange.snapUs(2500f))
        assertEquals(900, FcModeRange.snapUs(100f))
    }

    @Test
    fun startHandleDragClampsToBoundsAndKeepsMinimumGap() {
        assertEquals(1025 to 1700, FcModeRange.drag(FcModeRange.Handle.START, 1000, 1700, 25f))
        assertEquals(1675 to 1700, FcModeRange.drag(FcModeRange.Handle.START, 1000, 1700, 5000f))
        assertEquals(900 to 1700, FcModeRange.drag(FcModeRange.Handle.START, 1000, 1700, -5000f))
    }

    @Test
    fun endHandleDragClampsToBoundsAndKeepsMinimumGap() {
        assertEquals(1000 to 1725, FcModeRange.drag(FcModeRange.Handle.END, 1000, 1700, 25f))
        assertEquals(1000 to 1025, FcModeRange.drag(FcModeRange.Handle.END, 1000, 1700, -5000f))
        assertEquals(1000 to 2100, FcModeRange.drag(FcModeRange.Handle.END, 1000, 1700, 5000f))
    }

    @Test
    fun wholeRangeDragPreservesWidthAndClampsAtLimits() {
        assertEquals(1325 to 1725, FcModeRange.drag(FcModeRange.Handle.WHOLE, 1300, 1700, 25f))
        assertEquals(900 to 1300, FcModeRange.drag(FcModeRange.Handle.WHOLE, 1000, 1400, -5000f))
        assertEquals(1700 to 2100, FcModeRange.drag(FcModeRange.Handle.WHOLE, 1000, 1400, 5000f))
    }

    @Test
    fun normalizeRepairsInvertedOrTooNarrowRanges() {
        assertEquals(1300 to 1325, FcModeRange.normalize(1300, 1300))
        assertEquals(2075 to 2100, FcModeRange.normalize(2100, 2080))
        assertEquals(1300 to 1700, FcModeRange.normalize(1290, 1710))
    }

    @Test
    fun stepConversionMatchesFirmwareMspGrid() {
        assertEquals(0, FcModeRange.toStep(900))
        assertEquals(1, FcModeRange.toStep(925))
        assertEquals(48, FcModeRange.toStep(2100))
        assertEquals(48, FcModeRange.toStep(2500))
    }
}
