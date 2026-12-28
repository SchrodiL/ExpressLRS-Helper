package com.elrshelper.remote.protocol

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class TxPowerTest {

    @Test
    fun crsfAndElrsPowerIndices() {
        assertEquals(0, TxPowerCodec.milliwatts(0))
        assertEquals(10, TxPowerCodec.milliwatts(1))
        assertEquals(25, TxPowerCodec.milliwatts(2))
        assertEquals(100, TxPowerCodec.milliwatts(3))
        assertEquals(500, TxPowerCodec.milliwatts(4))
        assertEquals(1000, TxPowerCodec.milliwatts(5))
        assertEquals(2000, TxPowerCodec.milliwatts(6))
        assertEquals(250, TxPowerCodec.milliwatts(7))
        assertEquals(50, TxPowerCodec.milliwatts(8))
    }

    @Test
    fun displayUsesMilliwattsAndFallsBackForUnknown() {
        assertEquals("0mW", TxPowerCodec.display(0))
        assertEquals("10mW", TxPowerCodec.display(1))
        assertEquals("25mW", TxPowerCodec.display(2))
        assertEquals("100mW", TxPowerCodec.display(3))
        assertEquals("500mW", TxPowerCodec.display(4))
        assertEquals("1000mW", TxPowerCodec.display(5))
        assertEquals("2000mW", TxPowerCodec.display(6))
        assertEquals("250mW", TxPowerCodec.display(7))
        assertEquals("50mW", TxPowerCodec.display(8))
        assertEquals("--", TxPowerCodec.display(9))
        assertEquals("--", TxPowerCodec.display(255))
        assertNull(TxPowerCodec.milliwatts(9))
    }
}
