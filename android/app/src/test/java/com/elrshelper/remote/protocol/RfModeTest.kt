package com.elrshelper.remote.protocol

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class RfModeTest {

    @Test
    fun legacyElrs3Labels() {
        assertEquals("4Hz", RfModeCodec.label(0, 3))
        assertEquals("25Hz", RfModeCodec.label(1, 3))
        assertEquals("100 Full", RfModeCodec.label(4, 3))
        assertEquals("250Hz", RfModeCodec.label(7, 3))
        assertEquals("D250Hz", RfModeCodec.label(10, 3))
        assertEquals("D500Hz", RfModeCodec.label(11, 3))
        assertEquals("F1000Hz", RfModeCodec.label(13, 3))
        assertEquals("D50Hz", RfModeCodec.label(14, 3))
        assertEquals("K1000Full", RfModeCodec.label(19, 3))
        assertNull(RfModeCodec.label(20, 3))
    }

    @Test
    fun modernElrs4Labels() {
        assertEquals("25Hz", RfModeCodec.label(0, 4))
        assertEquals("100 Full", RfModeCodec.label(3, 4))
        assertEquals("250Hz", RfModeCodec.label(7, 4))
        assertEquals("D50Hz", RfModeCodec.label(10, 4))
        assertEquals("K1000Full", RfModeCodec.label(11, 4))
        assertEquals("50Hz", RfModeCodec.label(21, 4))
        assertEquals("500Hz", RfModeCodec.label(29, 4))
        assertEquals("D250Hz", RfModeCodec.label(30, 4))
        assertEquals("F1000Hz", RfModeCodec.label(33, 4))
        assertEquals("DK500Hz", RfModeCodec.label(35, 4))
        assertEquals("K1000Hz", RfModeCodec.label(36, 4))
        assertEquals("X100Full", RfModeCodec.label(100, 4))
        assertEquals("X150Hz", RfModeCodec.label(101, 4))
        assertNull(RfModeCodec.label(12, 4))
    }

    @Test
    fun moduleMajorSelectsTableWhenNumberingsCollide() {
        assertEquals("4Hz", RfModeCodec.label(0, 3))
        assertEquals("25Hz", RfModeCodec.label(0, 4))
        assertEquals("D250Hz", RfModeCodec.label(10, 3))
        assertEquals("D50Hz", RfModeCodec.label(10, 4))
        // Future major versions keep the ELRS 4.x numbering.
        assertEquals("500Hz", RfModeCodec.label(9, 5))
    }

    @Test
    fun unknownMajorOnlyParsesUnambiguousIndices() {
        // Both tables agree on these.
        assertEquals("250Hz", RfModeCodec.label(7, 0))
        assertEquals("333 Full", RfModeCodec.label(8, 0))
        assertEquals("500Hz", RfModeCodec.label(9, 0))
        // These collide with different labels, so wait for STATUS.
        assertNull(RfModeCodec.label(0, 0))
        assertNull(RfModeCodec.label(4, 0))
        assertNull(RfModeCodec.label(10, 0))
        assertNull(RfModeCodec.label(11, 0))
        // Indices that exist in only one table still resolve.
        assertEquals("F500Hz", RfModeCodec.label(12, 0))
        assertEquals("D50Hz", RfModeCodec.label(14, 0))
        assertEquals("25Hz", RfModeCodec.label(20, 0))
        assertEquals("D250Hz", RfModeCodec.label(30, 0))
        assertEquals("X150Hz", RfModeCodec.label(101, 0))
    }

    @Test
    fun unknownIndexFallsBackToRawNumber() {
        assertEquals("250Hz", RfModeCodec.display(7, 4))
        assertEquals("37", RfModeCodec.display(37, 4))
        assertEquals("99", RfModeCodec.display(99, 3))
        assertEquals("10", RfModeCodec.display(10, 0))
    }
}
