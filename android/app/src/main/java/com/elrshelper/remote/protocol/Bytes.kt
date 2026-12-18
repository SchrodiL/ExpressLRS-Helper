package com.elrshelper.remote.protocol

/** Small little-endian byte helpers used by the protocol codecs. */
internal object Le {
    fun u8(src: ByteArray, offset: Int): Int = src[offset].toInt() and 0xFF

    fun i8(src: ByteArray, offset: Int): Int = src[offset].toInt()

    fun u16(src: ByteArray, offset: Int): Int =
        (src[offset].toInt() and 0xFF) or ((src[offset + 1].toInt() and 0xFF) shl 8)

    fun i16(src: ByteArray, offset: Int): Int = u16(src, offset).toShort().toInt()

    fun u32(src: ByteArray, offset: Int): Long =
        (src[offset].toLong() and 0xFF) or
            ((src[offset + 1].toLong() and 0xFF) shl 8) or
            ((src[offset + 2].toLong() and 0xFF) shl 16) or
            ((src[offset + 3].toLong() and 0xFF) shl 24)

    fun i32(src: ByteArray, offset: Int): Int = u32(src, offset).toInt()

    fun f32(src: ByteArray, offset: Int): Float = Float.fromBits(i32(src, offset))

    fun putU16(dst: ByteArray, offset: Int, value: Int) {
        dst[offset] = (value and 0xFF).toByte()
        dst[offset + 1] = ((value ushr 8) and 0xFF).toByte()
    }

    fun putU32(dst: ByteArray, offset: Int, value: Long) {
        dst[offset] = (value and 0xFF).toByte()
        dst[offset + 1] = ((value ushr 8) and 0xFF).toByte()
        dst[offset + 2] = ((value ushr 16) and 0xFF).toByte()
        dst[offset + 3] = ((value ushr 24) and 0xFF).toByte()
    }

    /** Decode a NUL-padded UTF-8 field: bytes up to the first NUL (or the full field). */
    fun paddedUtf8(src: ByteArray, offset: Int, maxLength: Int): String {
        var end = offset
        val limit = offset + maxLength
        while (end < limit && src[end].toInt() != 0) end++
        return String(src, offset, end - offset, Charsets.UTF_8)
    }
}

/** Lower-case hex string, useful for logs and test failure messages. */
fun ByteArray.toHex(): String {
    val sb = StringBuilder(size * 2)
    for (b in this) {
        val v = b.toInt() and 0xFF
        sb.append("0123456789abcdef"[v ushr 4])
        sb.append("0123456789abcdef"[v and 0x0F])
    }
    return sb.toString()
}
