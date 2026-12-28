package com.elrshelper.remote.update

import com.elrshelper.remote.settings.AppPrefs
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class UpdateTest {

    private val sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

    private fun manifestJson(
        schema: Int = 1,
        appVersion: String = "1.2.0",
        appCode: String = "12",
        appUrl: String = "https://github.com/SchrodiL/ExpressLRS-Helper",
        moduleVersion: String = "1.1.0",
        moduleUrl: String = "https://schrodil.github.io/ExpressLRS-Helper/firmware/elrshelper.bin",
        moduleSha: String = sha,
        moduleSize: String = "1205648"
    ): String = """
        {
          "schema": $schema,
          "app": {
            "versionName": "$appVersion",
            "versionCode": $appCode,
            "url": "$appUrl"
          },
          "module": {
            "version": "$moduleVersion",
            "url": "$moduleUrl",
            "sha256": "$moduleSha",
            "size": $moduleSize
          }
        }
    """.trimIndent()

    @Test
    fun miniJsonParsesObjectsArraysAndEscapes() {
        val value = MiniJson.parse(
            """{"a": [1, -2, 3.5, true, false, null], "s": "x\n\u0041\"\\/", "e": {}}"""
        )
        val map = value as Map<*, *>
        val list = map["a"] as List<*>
        assertEquals(1L, list[0])
        assertEquals(-2L, list[1])
        assertEquals(3.5, list[2] as Double, 0.0)
        assertEquals(true, list[3])
        assertEquals(false, list[4])
        assertNull(list[5])
        assertEquals("x\nA\"\\/", map["s"])
        assertTrue((map["e"] as Map<*, *>).isEmpty())
    }

    @Test
    fun miniJsonRejectsMalformedInput() {
        assertThrows(MiniJson.ParseException::class.java) { MiniJson.parse("") }
        assertThrows(MiniJson.ParseException::class.java) { MiniJson.parse("{} x") }
        assertThrows(MiniJson.ParseException::class.java) { MiniJson.parse("[1,]") }
        assertThrows(MiniJson.ParseException::class.java) { MiniJson.parse("01") }
        assertThrows(MiniJson.ParseException::class.java) { MiniJson.parse("\"a\nb\"") }
        assertThrows(MiniJson.ParseException::class.java) { MiniJson.parse("\"\\q\"") }
        assertThrows(MiniJson.ParseException::class.java) { MiniJson.parse("{1: 2}") }
        assertThrows(MiniJson.ParseException::class.java) {
            MiniJson.parse("[".repeat(40) + "]".repeat(40))
        }
    }

    @Test
    fun manifestParsesValidUpdateJson() {
        val parsed = UpdateManifest.parse(manifestJson())
        assertNotNull(parsed)
        parsed!!
        assertEquals(1, parsed.schema)
        assertEquals("1.2.0", parsed.app.versionName)
        assertEquals(12L, parsed.app.versionCode)
        assertEquals("https://github.com/SchrodiL/ExpressLRS-Helper", parsed.app.url)
        assertEquals("1.1.0", parsed.module.version)
        assertEquals(
            "https://schrodil.github.io/ExpressLRS-Helper/firmware/elrshelper.bin",
            parsed.module.url
        )
        assertEquals(sha, parsed.module.sha256)
        assertEquals(1205648L, parsed.module.size)
    }

    @Test
    fun manifestAcceptsOptionalFieldsAndNormalizesSha() {
        val upper = sha.uppercase()
        val json = """
            {
              "schema": 1,
              "app": {"versionName": "v1.2.0", "url": "http://example.test/app"},
              "module": {"version": "1.1", "url": "https://example.test/fw.bin", "sha256": "$upper"}
            }
        """.trimIndent()
        val parsed = UpdateManifest.parse(json)!!
        assertNull(parsed.app.versionCode)
        assertEquals("v1.2.0", parsed.app.versionName)
        assertEquals(sha, parsed.module.sha256)
        assertNull(parsed.module.size)
    }

    @Test
    fun manifestRejectsInvalidPayloads() {
        assertNull(UpdateManifest.parse("not json"))
        assertNull(UpdateManifest.parse(manifestJson(schema = 2)))
        assertNull(UpdateManifest.parse(manifestJson(appVersion = "1.2.x")))
        assertNull(UpdateManifest.parse(manifestJson(appUrl = "ftp://example.test/app")))
        assertNull(UpdateManifest.parse(manifestJson(moduleVersion = "")))
        assertNull(UpdateManifest.parse(manifestJson(moduleUrl = "file:///fw.bin")))
        assertNull(UpdateManifest.parse(manifestJson(moduleSha = "abcd")))
        assertNull(UpdateManifest.parse(manifestJson(moduleSize = "0")))
        assertNull(UpdateManifest.parse(manifestJson(moduleSize = "-5")))
        assertNull(UpdateManifest.parse(manifestJson(appCode = "-1")))
        assertNull(UpdateManifest.parse(manifestJson(appCode = "1.5")))
        assertNull(UpdateManifest.parse(manifestJson().replace("\"size\": 1205648", "\"size\": \"1205648\"")))
    }

    @Test
    fun versionsCompareNumericallyWithPadding() {
        assertEquals(0, UpdateVersions.compare("1.0.0", "1.0.0"))
        assertEquals(0, UpdateVersions.compare("1.0", "1.0.0"))
        assertEquals(0, UpdateVersions.compare("v1.0.0", "1.0.0.0"))
        assertEquals(1, UpdateVersions.compare("1.0.1", "1.0.0"))
        assertEquals(-1, UpdateVersions.compare("1.0.0", "1.0.1"))
        assertEquals(1, UpdateVersions.compare("1.10.0", "1.9.9"))
        assertEquals(1, UpdateVersions.compare("2", "1.99.99"))
        assertEquals(1, UpdateVersions.compare("1.0.0.1", "1.0.0"))
        assertTrue(UpdateVersions.isNewer("1.0.1", "1.0.0"))
        assertFalse(UpdateVersions.isNewer("1.0.0", "1.0.0"))
        assertFalse(UpdateVersions.isNewer("0.9.9", "1.0.0"))
    }

    @Test
    fun invalidVersionsAreNotUpdates() {
        assertNull(UpdateVersions.parse(""))
        assertNull(UpdateVersions.parse("1..0"))
        assertNull(UpdateVersions.parse("1.2.3.4.5"))
        assertNull(UpdateVersions.parse("1.2-rc1"))
        assertNull(UpdateVersions.parse("1.02"))
        assertNull(UpdateVersions.compare("bad", "1.0.0"))
        assertNull(UpdateVersions.compare("1.0.0", ""))
        assertFalse(UpdateVersions.isNewer("bad", "1.0.0"))
        assertFalse(UpdateVersions.isNewer("2.0.0", "bad"))
    }

    @Test
    fun themeModeNormalizesToKnownValues() {
        assertEquals(AppPrefs.THEME_LIGHT, AppPrefs.normalizeTheme("light"))
        assertEquals(AppPrefs.THEME_DARK, AppPrefs.normalizeTheme("dark"))
        assertEquals(AppPrefs.THEME_DARK, AppPrefs.normalizeTheme(null))
        assertEquals(AppPrefs.THEME_DARK, AppPrefs.normalizeTheme("light "))
    }
}
