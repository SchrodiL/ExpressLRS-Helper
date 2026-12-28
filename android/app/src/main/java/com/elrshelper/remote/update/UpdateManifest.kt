package com.elrshelper.remote.update

/** APP release metadata published in update.json. */
data class AppRelease(
    val versionName: String,
    val versionCode: Long?,
    val url: String
)

/** Module firmware release metadata published in update.json. */
data class ModuleRelease(
    val version: String,
    val url: String,
    val sha256: String?,
    val size: Long?
)

/** Parsed update.json describing the latest APP and module firmware releases. */
data class UpdateManifest(
    val schema: Int,
    val app: AppRelease,
    val module: ModuleRelease
) {
    companion object {
        const val SUPPORTED_SCHEMA = 1
        private val SHA256_RE = Regex("^[0-9a-fA-F]{64}$")

        fun parse(text: String): UpdateManifest? {
            val root = try {
                MiniJson.parse(text)
            } catch (_: Exception) {
                return null
            }
            val map = root as? Map<*, *> ?: return null
            val schema = (map["schema"] as? Long)?.toInt() ?: return null
            if (schema != SUPPORTED_SCHEMA) return null
            val appMap = map["app"] as? Map<*, *> ?: return null
            val moduleMap = map["module"] as? Map<*, *> ?: return null
            val appVersion = (appMap["versionName"] as? String)?.trim().orEmpty()
            if (!UpdateVersions.isValid(appVersion)) return null
            val appUrl = (appMap["url"] as? String)?.trim().orEmpty()
            if (!isHttpUrl(appUrl)) return null
            val appCode = appMap["versionCode"]
            val versionCode = when (appCode) {
                null -> null
                is Long -> if (appCode >= 0L) appCode else return null
                else -> return null
            }
            val moduleVersion = (moduleMap["version"] as? String)?.trim().orEmpty()
            if (!UpdateVersions.isValid(moduleVersion)) return null
            val moduleUrl = (moduleMap["url"] as? String)?.trim().orEmpty()
            if (!isHttpUrl(moduleUrl)) return null
            val shaRaw = moduleMap["sha256"]
            val sha256 = when (shaRaw) {
                null -> null
                is String -> {
                    val value = shaRaw.trim()
                    if (!SHA256_RE.matches(value)) return null
                    value.lowercase()
                }
                else -> return null
            }
            val sizeRaw = moduleMap["size"]
            val size = when (sizeRaw) {
                null -> null
                is Long -> sizeRaw.takeIf { it > 0L } ?: return null
                else -> return null
            }
            return UpdateManifest(
                schema = schema,
                app = AppRelease(appVersion, versionCode, appUrl),
                module = ModuleRelease(moduleVersion, moduleUrl, sha256, size)
            )
        }

        private fun isHttpUrl(value: String): Boolean =
            value.startsWith("https://") || value.startsWith("http://")
    }
}

/** Dotted numeric version ordering used by the APP and helper firmware. */
object UpdateVersions {
    private val PART_RE = Regex("^(?:0|[1-9][0-9]{0,5})$")

    fun parse(value: String): List<Int>? {
        val trimmed = value.trim().let {
            if (it.startsWith("v") || it.startsWith("V")) it.substring(1) else it
        }
        if (trimmed.isEmpty()) return null
        val parts = trimmed.split('.')
        if (parts.isEmpty() || parts.size > 4) return null
        val numbers = ArrayList<Int>(parts.size)
        for (part in parts) {
            if (!PART_RE.matches(part)) return null
            numbers.add(part.toInt())
        }
        return numbers
    }

    fun isValid(value: String): Boolean = parse(value) != null

    /** Returns -1, 0 or 1 comparing [a] with [b], or null when either is invalid. */
    fun compare(a: String, b: String): Int? {
        val left = parse(a) ?: return null
        val right = parse(b) ?: return null
        val count = maxOf(left.size, right.size)
        for (i in 0 until count) {
            val lv = left.getOrElse(i) { 0 }
            val rv = right.getOrElse(i) { 0 }
            if (lv != rv) return if (lv < rv) -1 else 1
        }
        return 0
    }

    fun isNewer(latest: String, current: String): Boolean = compare(latest, current) == 1
}
