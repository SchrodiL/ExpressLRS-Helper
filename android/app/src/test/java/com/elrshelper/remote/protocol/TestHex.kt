package com.elrshelper.remote.protocol

/** Test-only hex helpers. */
fun hexToBytes(hex: String): ByteArray {
    val clean = hex.filterNot { it.isWhitespace() }
    require(clean.length % 2 == 0) { "Hex string must have even length" }
    val out = ByteArray(clean.length / 2)
    for (i in out.indices) {
        out[i] = ((Character.digit(clean[i * 2], 16) shl 4) or Character.digit(clean[i * 2 + 1], 16)).toByte()
    }
    return out
}

fun bytesToHex(bytes: ByteArray): String = bytes.toHex()
