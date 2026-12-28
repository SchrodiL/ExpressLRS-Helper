package com.elrshelper.remote.update

/**
 * Minimal strict JSON parser for the small update manifest fetched over HTTPS.
 * Avoids external dependencies and keeps manifest decoding unit-testable on
 * the JVM without Android's org.json stubs.
 */
internal object MiniJson {
    class ParseException(message: String) : Exception(message)

    fun parse(text: String): Any? = Parser(text).parseDocument()

    private class Parser(private val source: String) {
        private var index = 0

        fun parseDocument(): Any? {
            skipWhitespace()
            val value = parseValue(0)
            skipWhitespace()
            if (index != source.length) fail("trailing data at $index")
            return value
        }

        private fun parseValue(depth: Int): Any? {
            if (depth > 32) fail("nesting too deep")
            skipWhitespace()
            if (index >= source.length) fail("unexpected end of input")
            return when (val c = source[index]) {
                '{' -> parseObject(depth + 1)
                '[' -> parseArray(depth + 1)
                '"' -> parseString()
                't' -> parseLiteral("true", true)
                'f' -> parseLiteral("false", false)
                'n' -> parseLiteral("null", null)
                '-', in '0'..'9' -> parseNumber()
                else -> fail("unexpected character '$c' at $index")
            }
        }

        private fun parseObject(depth: Int): Map<String, Any?> {
            expect('{')
            val result = LinkedHashMap<String, Any?>()
            skipWhitespace()
            if (peek() == '}') {
                index++
                return result
            }
            while (true) {
                skipWhitespace()
                if (peek() != '"') fail("object key must be a string at $index")
                val key = parseString()
                skipWhitespace()
                expect(':')
                val value = parseValue(depth)
                result[key] = value
                skipWhitespace()
                when (val c = peek()) {
                    ',' -> index++
                    '}' -> {
                        index++
                        return result
                    }
                    else -> fail("expected ',' or '}' at $index")
                }
            }
        }

        private fun parseArray(depth: Int): List<Any?> {
            expect('[')
            val result = ArrayList<Any?>()
            skipWhitespace()
            if (peek() == ']') {
                index++
                return result
            }
            while (true) {
                result.add(parseValue(depth))
                skipWhitespace()
                when (val c = peek()) {
                    ',' -> index++
                    ']' -> {
                        index++
                        return result
                    }
                    else -> fail("expected ',' or ']' at $index")
                }
            }
        }

        private fun parseString(): String {
            expect('"')
            val out = StringBuilder()
            while (index < source.length) {
                val c = source[index++]
                when (c) {
                    '"' -> return out.toString()
                    '\\' -> {
                        if (index >= source.length) fail("unterminated escape")
                        when (val esc = source[index++]) {
                            '"' -> out.append('"')
                            '\\' -> out.append('\\')
                            '/' -> out.append('/')
                            'b' -> out.append('\b')
                            'f' -> out.append('\u000C')
                            'n' -> out.append('\n')
                            'r' -> out.append('\r')
                            't' -> out.append('\t')
                            'u' -> {
                                if (index + 4 > source.length) fail("short unicode escape")
                                val hex = source.substring(index, index + 4)
                                val code = hex.toIntOrNull(16) ?: fail("bad unicode escape")
                                out.append(code.toChar())
                                index += 4
                            }
                            else -> fail("bad escape '\\$esc'")
                        }
                    }
                    else -> {
                        if (c < ' ') fail("control character in string")
                        out.append(c)
                    }
                }
            }
            fail("unterminated string")
        }

        private fun parseNumber(): Any {
            val start = index
            if (peek() == '-') index++
            if (index >= source.length || source[index] !in '0'..'9') fail("bad number")
            if (source[index] == '0') {
                index++
            } else {
                while (index < source.length && source[index] in '0'..'9') index++
            }
            var fractional = false
            if (index < source.length && source[index] == '.') {
                fractional = true
                index++
                if (index >= source.length || source[index] !in '0'..'9') fail("bad fraction")
                while (index < source.length && source[index] in '0'..'9') index++
            }
            if (index < source.length && (source[index] == 'e' || source[index] == 'E')) {
                fractional = true
                index++
                if (index < source.length && (source[index] == '+' || source[index] == '-')) index++
                if (index >= source.length || source[index] !in '0'..'9') fail("bad exponent")
                while (index < source.length && source[index] in '0'..'9') index++
            }
            val token = source.substring(start, index)
            return if (fractional) {
                token.toDoubleOrNull() ?: fail("bad number")
            } else {
                token.toLongOrNull() ?: fail("number out of range")
            }
        }

        private fun parseLiteral(text: String, value: Any?): Any? {
            if (!source.startsWith(text, index)) fail("bad literal at $index")
            index += text.length
            return value
        }

        private fun skipWhitespace() {
            while (index < source.length) {
                when (source[index]) {
                    ' ', '\t', '\r', '\n' -> index++
                    else -> return
                }
            }
        }

        private fun peek(): Char? = if (index < source.length) source[index] else null

        private fun expect(expected: Char) {
            if (peek() != expected) fail("expected '$expected' at $index")
            index++
        }

        private fun fail(message: String): Nothing = throw ParseException(message)
    }
}
