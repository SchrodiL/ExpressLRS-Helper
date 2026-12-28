package com.elrshelper.remote.settings

import android.content.Context
import android.content.SharedPreferences

/** Persists the standalone app settings page preferences. */
class AppPrefs(context: Context) {
    private val prefs: SharedPreferences =
        context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    var themeMode: String
        get() = normalizeTheme(prefs.getString(KEY_THEME, THEME_DARK))
        set(value) = prefs.edit().putString(KEY_THEME, normalizeTheme(value)).apply()

    var voiceVolumePercent: Int
        get() = prefs.getInt(KEY_VOLUME_PERCENT, DEFAULT_VOLUME_PERCENT).coerceIn(0, 100)
        set(value) = prefs.edit().putInt(KEY_VOLUME_PERCENT, value.coerceIn(0, 100)).apply()

    var autoCheckApp: Boolean
        get() = prefs.getBoolean(KEY_AUTO_APP, true)
        set(value) = prefs.edit().putBoolean(KEY_AUTO_APP, value).apply()

    var autoCheckModule: Boolean
        get() = prefs.getBoolean(KEY_AUTO_MODULE, true)
        set(value) = prefs.edit().putBoolean(KEY_AUTO_MODULE, value).apply()

    companion object {
        const val PREFS_NAME = "elrs_helper_app_prefs"
        const val THEME_DARK = "dark"
        const val THEME_LIGHT = "light"
        const val DEFAULT_VOLUME_PERCENT = 100

        private const val KEY_THEME = "theme_mode"
        private const val KEY_VOLUME_PERCENT = "voice_volume_percent"
        private const val KEY_AUTO_APP = "auto_check_app_update"
        private const val KEY_AUTO_MODULE = "auto_check_module_update"

        fun normalizeTheme(value: String?): String =
            if (value == THEME_LIGHT) THEME_LIGHT else THEME_DARK

        fun readTheme(context: Context): String {
            val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            return normalizeTheme(prefs.getString(KEY_THEME, THEME_DARK))
        }
    }
}
