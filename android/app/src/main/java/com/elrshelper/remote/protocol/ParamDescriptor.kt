package com.elrshelper.remote.protocol

import java.util.Locale
import kotlin.math.abs

/** CRSF parameter type enum (bits 0..6 of the descriptor type byte). */
enum class ParamType(val code: Int, val label: String) {
    UINT8(0, "UINT8"),
    INT8(1, "INT8"),
    UINT16(2, "UINT16"),
    INT16(3, "INT16"),
    UINT32(4, "UINT32"),
    INT32(5, "INT32"),
    UINT64(6, "UINT64"),
    INT64(7, "INT64"),
    FLOAT(8, "FLOAT"),
    SELECT(9, "SELECT"),
    STRING(10, "STRING"),
    FOLDER(11, "FOLDER"),
    INFO(12, "INFO"),
    COMMAND(13, "COMMAND"),
    BACK(14, "BACK"),
    DEVICE(15, "DEVICE"),
    DEVICE_FOLDER(16, "DEVICE_FOLDER");

    val isNumeric: Boolean
        get() = this == UINT8 || this == INT8 || this == UINT16 || this == INT16 ||
            this == UINT32 || this == INT32

    val isEditable: Boolean
        get() = isNumeric || this == FLOAT || this == SELECT || this == STRING || this == COMMAND

    companion object {
        fun fromCode(code: Int): ParamType? = entries.firstOrNull { it.code == code }
    }
}

/** Decoded field descriptor (PARAM_RESP with status == 0). */
data class ParamDescriptor(
    val deviceId: Int,
    val fieldId: Int,
    val parentId: Int,
    val typeCode: Int,
    val type: ParamType?,
    val hidden: Boolean,
    val decimals: Int,
    val stringMaxLen: Int,
    val step: Int,
    /** value union, unsigned 32-bit raw stored in a Long (0..0xFFFFFFFF). */
    val value: Long,
    val min: Int,
    val max: Int,
    val defaultValue: Int,
    val floatValue: Float,
    val floatMin: Float,
    val floatMax: Float,
    val floatDefault: Float,
    val name: String,
    val unit: String,
    /** Select options separated by ';', info/command text, or the current string value. */
    val text: String
) {
    val isEditable: Boolean get() = !hidden && type != null && type.isEditable

    fun selectOptions(): List<String> {
        if (type != ParamType.SELECT) return emptyList()
        if (text.isEmpty()) return emptyList()
        return text.split(';')
    }

    /** SELECT option index: low byte of the value union. */
    fun selectIndex(): Int = (value and 0xFF).toInt()

    /** COMMAND status: low byte of the value union (0 idle/ready). */
    fun commandStatus(): Int = (value and 0xFF).toInt()

    /** Signed value for INT8/INT16/INT32, unsigned value for UINT8/UINT16/UINT32, raw otherwise. */
    fun intValue(): Long = when (type) {
        ParamType.UINT8 -> value and 0xFFL
        ParamType.INT8 -> (value and 0xFFL).toInt().toByte().toLong()
        ParamType.UINT16 -> value and 0xFFFFL
        ParamType.INT16 -> (value and 0xFFFFL).toInt().toShort().toLong()
        ParamType.UINT32 -> value and 0xFFFFFFFFL
        ParamType.INT32 -> (value and 0xFFFFFFFFL).toInt().toLong()
        else -> value
    }

    /** Text shown in the parameter list for the current value (without unit). */
    fun displayValue(): String = when (type) {
        ParamType.SELECT -> selectOptions().getOrNull(selectIndex()) ?: "#${selectIndex()}"
        ParamType.STRING -> text
        ParamType.FLOAT -> ParamCodec.formatFloat(floatValue, decimals)
        ParamType.UINT8, ParamType.INT8, ParamType.UINT16, ParamType.INT16,
        ParamType.UINT32, ParamType.INT32 -> intValue().toString()
        ParamType.COMMAND -> commandStatus().toString()
        ParamType.INFO -> text
        ParamType.UINT64, ParamType.INT64 -> "0x${java.lang.Long.toHexString(value)}"
        ParamType.FOLDER, ParamType.BACK, ParamType.DEVICE, ParamType.DEVICE_FOLDER -> ""
        null -> "0x${java.lang.Long.toHexString(value)}"
    }
}

sealed class ParamResponse {
    data class Ok(val descriptor: ParamDescriptor) : ParamResponse()
    data class Error(val status: Int) : ParamResponse()
}

object ParamResponseCodec {
    private const val FIXED_HEADER = 49 // bytes including status + string length prefix before name

    /**
     * Parse a PARAM_RESP payload (status byte + descriptor when status == 0).
     * Returns null when the payload is truncated or violates the v1 layout limits.
     */
    fun parse(payload: ByteArray): ParamResponse? {
        if (payload.isEmpty()) return null
        val status = Le.u8(payload, 0)
        if (status != 0) return ParamResponse.Error(status)
        if (payload.size < FIXED_HEADER) return null

        val ln = Le.u8(payload, 45)
        if (ln > 31) return null
        var pos = 46 + ln
        if (payload.size < pos + 1) return null
        val lu = Le.u8(payload, pos)
        if (lu > 16) return null
        pos += 1 + lu
        if (payload.size < pos + 2) return null
        val lt = Le.u16(payload, pos)
        if (lt > 320) return null
        pos += 2
        if (payload.size != pos + lt) return null

        val typeByte = Le.u8(payload, 4)
        val typeCode = typeByte and 0x7F
        val hidden = (typeByte and 0x80) != 0
        return ParamResponse.Ok(
            ParamDescriptor(
                deviceId = Le.u8(payload, 1),
                fieldId = Le.u8(payload, 2),
                parentId = Le.u8(payload, 3),
                typeCode = typeCode,
                type = ParamType.fromCode(typeCode),
                hidden = hidden,
                decimals = Le.u8(payload, 5),
                stringMaxLen = Le.u8(payload, 6),
                step = Le.i32(payload, 9),
                value = Le.u32(payload, 13),
                min = Le.i32(payload, 17),
                max = Le.i32(payload, 21),
                defaultValue = Le.i32(payload, 25),
                floatValue = Le.f32(payload, 29),
                floatMin = Le.f32(payload, 33),
                floatMax = Le.f32(payload, 37),
                floatDefault = Le.f32(payload, 41),
                name = String(payload, 46, ln, Charsets.UTF_8),
                unit = String(payload, 47 + ln, lu, Charsets.UTF_8),
                text = String(payload, 49 + ln + lu, lt, Charsets.UTF_8)
            )
        )
    }
}

/**
 * Encodes CRSF wire values for WRITE_PARAM and builds GET_PARAM / WRITE_PARAM
 * payloads (docs/ble-protocol.md, 0x20/0x21).
 */
object ParamCodec {
    fun getParamPayload(deviceId: Int, fieldId: Int): ByteArray {
        require(deviceId in 0..255 && fieldId in 0..255) { "Invalid device/field id" }
        return byteArrayOf(deviceId.toByte(), fieldId.toByte())
    }

    fun writeParamPayload(deviceId: Int, fieldId: Int, valueBytes: ByteArray): ByteArray {
        require(deviceId in 0..255 && fieldId in 0..255) { "Invalid device/field id" }
        require(valueBytes.size in 1..ProtocolConstants.MAX_STRING_WIRE_BYTES) {
            "Value length ${valueBytes.size} outside 1..57"
        }
        val out = ByteArray(4 + valueBytes.size)
        out[0] = deviceId.toByte()
        out[1] = fieldId.toByte()
        Le.putU16(out, 2, valueBytes.size)
        valueBytes.copyInto(out, 4)
        return out
    }

    /** SELECT value: option index as a single byte. */
    fun encodeSelect(descriptor: ParamDescriptor, index: Int): ByteArray {
        require(descriptor.type == ParamType.SELECT) { "字段不是 SELECT 类型" }
        val optionCount = descriptor.selectOptions().size
        require(index in 0 until optionCount) { "选项序号超出范围 (0..${maxOf(0, optionCount - 1)})" }
        return byteArrayOf(index.toByte())
    }

    /** COMMAND value: single confirm byte 0x04. */
    fun encodeCommand(): ByteArray = byteArrayOf(ProtocolConstants.COMMAND_CONFIRM_BYTE.toByte())

    private fun typeIntRange(type: ParamType): LongRange? = when (type) {
        ParamType.UINT8 -> 0L..255L
        ParamType.INT8 -> -128L..127L
        ParamType.UINT16 -> 0L..65535L
        ParamType.INT16 -> -32768L..32767L
        ParamType.UINT32 -> 0L..0xFFFFFFFFL
        ParamType.INT32 -> Int.MIN_VALUE.toLong()..Int.MAX_VALUE.toLong()
        else -> null
    }

    /**
     * Effective allowed integer range: the CRSF type range intersected with the
     * descriptor min/max when those are provided. A descriptor with min == max == 0
     * is treated as "range not provided" and falls back to the type range.
     */
    fun intRange(descriptor: ParamDescriptor): LongRange? {
        val type = descriptor.type ?: return null
        if (!type.isNumeric) return null
        val typeRange = typeIntRange(type) ?: return null
        if (descriptor.min == 0 && descriptor.max == 0) return typeRange
        // A 0..0 range means "not provided", so min == max == 0 falls back to the type range.
        // Unsigned 32-bit bounds use the two's-complement bit pattern (e.g. max = -1 -> 0xFFFFFFFF).
        val convert: (Int) -> Long = if (type == ParamType.UINT32) {
            { v -> v.toLong() and 0xFFFFFFFFL }
        } else {
            { v -> v.toLong() }
        }
        val dLo = convert(descriptor.min)
        val dHi = convert(descriptor.max)
        if (dLo > dHi) return typeRange
        val lo = maxOf(typeRange.first, dLo)
        val hi = minOf(typeRange.last, dHi)
        return if (lo <= hi) lo..hi else typeRange
    }

    /**
     * Encode an integer parameter value as CRSF wire bytes:
     * 1 byte for UINT8/INT8, 2 bytes big-endian for UINT16/INT16, 4 bytes
     * big-endian for UINT32/INT32. Throws IllegalArgumentException when out of range.
     */
    fun encodeInt(descriptor: ParamDescriptor, value: Long): ByteArray {
        val type = descriptor.type ?: throw IllegalArgumentException("字段不是整数类型")
        require(type.isNumeric) { "字段不是整数类型" }
        val range = intRange(descriptor) ?: throw IllegalArgumentException("无法确定数值范围")
        require(value in range) { "数值超出范围 (${range.first} ~ ${range.last})" }
        return when (type) {
            ParamType.UINT8, ParamType.INT8 -> byteArrayOf(value.toByte())
            ParamType.UINT16, ParamType.INT16 -> byteArrayOf(
                ((value ushr 8) and 0xFF).toByte(),
                (value and 0xFF).toByte()
            )
            ParamType.UINT32, ParamType.INT32 -> byteArrayOf(
                ((value ushr 24) and 0xFF).toByte(),
                ((value ushr 16) and 0xFF).toByte(),
                ((value ushr 8) and 0xFF).toByte(),
                (value and 0xFF).toByte()
            )
            else -> throw IllegalArgumentException("字段不是整数类型")
        }
    }

    /**
     * Effective float range from the descriptor, or null when the descriptor
     * carries no usable range (min == max == 0, NaN, or min > max).
     */
    fun floatRange(descriptor: ParamDescriptor): ClosedFloatingPointRange<Float>? {
        val lo = descriptor.floatMin
        val hi = descriptor.floatMax
        if (lo.isNaN() || hi.isNaN() || lo.isInfinite() || hi.isInfinite()) return null
        if (lo == 0f && hi == 0f) return null
        if (lo > hi) return null
        return lo..hi
    }

    /**
     * Encode a FLOAT value in CRSF wire format: a big-endian signed int32
     * fixed-point integer scaled by 10^decimals (the module divides it back
     * by the same scale). Throws IllegalArgumentException when out of range.
     */
    fun encodeFloat(descriptor: ParamDescriptor, value: Float): ByteArray {
        require(descriptor.type == ParamType.FLOAT) { "字段不是 FLOAT 类型" }
        require(!value.isNaN() && !value.isInfinite()) { "数值无效" }
        val range = floatRange(descriptor)
        if (range != null) {
            require(value >= range.start && value <= range.endInclusive) {
                "数值超出范围 (${formatFloat(range.start, descriptor.decimals)} ~ ${formatFloat(range.endInclusive, descriptor.decimals)})"
            }
        }
        val decimals = descriptor.decimals.coerceIn(0, 9)
        var scale = 1L
        repeat(decimals) { scale *= 10L }
        val scaled = Math.round(value.toDouble() * scale.toDouble())
        require(scaled in Int.MIN_VALUE.toLong()..Int.MAX_VALUE.toLong()) { "数值超出可编码范围" }
        return byteArrayOf(
            ((scaled ushr 24) and 0xFF).toByte(),
            ((scaled ushr 16) and 0xFF).toByte(),
            ((scaled ushr 8) and 0xFF).toByte(),
            (scaled and 0xFF).toByte()
        )
    }

    /** Maximum wire length in bytes including the trailing NUL: min(stringMaxLen, 57), default 57. */
    fun stringWireLimit(stringMaxLen: Int): Int =
        if (stringMaxLen in 1..ProtocolConstants.MAX_STRING_WIRE_BYTES) stringMaxLen
        else ProtocolConstants.MAX_STRING_WIRE_BYTES

    /**
     * Encode a STRING value as UTF-8 bytes + trailing NUL (total <= min(stringMaxLen, 57)).
     * Throws IllegalArgumentException when the UTF-8 encoding does not fit.
     */
    fun encodeString(text: String, stringMaxLen: Int): ByteArray {
        require('\u0000' !in text) { "字符串不能包含 NUL 字符" }
        val limit = stringWireLimit(stringMaxLen)
        val maxContent = limit - 1
        val utf8 = text.toByteArray(Charsets.UTF_8)
        require(utf8.size <= maxContent) {
            "字符串过长：最多 $maxContent 字节 (UTF-8)，当前 ${utf8.size} 字节"
        }
        val out = ByteArray(utf8.size + 1)
        utf8.copyInto(out)
        out[utf8.size] = 0
        return out
    }

    fun formatFloat(value: Float, decimals: Int): String {
        val d = decimals.coerceIn(0, 9)
        if (value.isNaN() || value.isInfinite()) return value.toString()
        val s = String.format(Locale.US, "%.${d}f", value)
        // Avoid "-0.0" style output for negative zero.
        return if (s.startsWith("-") && abs(value) == 0f) s.substring(1) else s
    }
}
