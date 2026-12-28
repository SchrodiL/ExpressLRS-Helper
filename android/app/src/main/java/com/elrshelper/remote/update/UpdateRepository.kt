package com.elrshelper.remote.update

import android.os.Handler
import android.os.Looper
import java.io.IOException
import java.net.ConnectException
import java.net.HttpURLConnection
import java.net.SocketTimeoutException
import java.net.URL
import java.net.UnknownHostException

sealed class UpdateFetchResult {
    data class Success(val manifest: UpdateManifest) : UpdateFetchResult()
    data class Failure(val message: String) : UpdateFetchResult()
}

/**
 * Fetches update.json from GitHub Pages on a background thread and delivers
 * results on the main thread. Automatic checks reuse a short-lived in-memory
 * cache so a launch check and a module-connect check do not duplicate requests.
 */
object UpdateRepository {
    const val MANIFEST_URL = "https://schrodil.github.io/ExpressLRS-Helper/update.json"
    private const val CACHE_TTL_MS = 5 * 60 * 1000L
    private const val CONNECT_TIMEOUT_MS = 6_000
    private const val READ_TIMEOUT_MS = 8_000
    private const val MAX_RESPONSE_BYTES = 64 * 1024

    private val mainHandler = Handler(Looper.getMainLooper())
    private var cached: UpdateManifest? = null
    private var cachedAt = 0L

    fun fetch(force: Boolean, callback: (UpdateFetchResult) -> Unit) {
        if (!force) {
            val cachedNow = synchronized(this) {
                cached?.takeIf { System.currentTimeMillis() - cachedAt < CACHE_TTL_MS }
            }
            if (cachedNow != null) {
                mainHandler.post { callback(UpdateFetchResult.Success(cachedNow)) }
                return
            }
        }
        Thread({
            val result = try {
                val text = readUrl(MANIFEST_URL)
                val manifest = UpdateManifest.parse(text)
                    ?: throw IOException("更新清单格式无效")
                synchronized(this) {
                    cached = manifest
                    cachedAt = System.currentTimeMillis()
                }
                UpdateFetchResult.Success(manifest)
            } catch (error: Exception) {
                UpdateFetchResult.Failure(failureMessage(error))
            }
            mainHandler.post { callback(result) }
        }, "update-check").apply {
            isDaemon = true
            start()
        }
    }

    private fun failureMessage(error: Exception): String = when (error) {
        is SocketTimeoutException -> "连接更新服务器超时"
        is UnknownHostException, is ConnectException -> "无法连接更新服务器"
        else -> error.message ?: "网络错误"
    }

    @Throws(IOException::class)
    private fun readUrl(urlText: String): String {
        val connection = URL(urlText).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = CONNECT_TIMEOUT_MS
            connection.readTimeout = READ_TIMEOUT_MS
            connection.instanceFollowRedirects = true
            connection.setRequestProperty("Accept", "application/json")
            connection.setRequestProperty("Cache-Control", "no-cache")
            val code = connection.responseCode
            if (code != HttpURLConnection.HTTP_OK) {
                throw IOException("HTTP $code")
            }
            val input = connection.inputStream
            val out = java.io.ByteArrayOutputStream()
            val buffer = ByteArray(4096)
            input.use { stream ->
                while (true) {
                    val read = stream.read(buffer)
                    if (read < 0) break
                    if (out.size() + read > MAX_RESPONSE_BYTES) {
                        throw IOException("更新清单响应过大")
                    }
                    out.write(buffer, 0, read)
                }
            }
            return out.toString("UTF-8")
        } finally {
            connection.disconnect()
        }
    }
}

object AppVersion {
    fun name(context: android.content.Context): String =
        try {
            context.packageManager.getPackageInfo(context.packageName, 0).versionName
                ?.takeIf { it.isNotBlank() } ?: "0.0.0"
        } catch (_: Exception) {
            "0.0.0"
        }
}
