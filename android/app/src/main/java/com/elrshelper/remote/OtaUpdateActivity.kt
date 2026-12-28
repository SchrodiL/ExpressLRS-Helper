package com.elrshelper.remote

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import android.view.View
import android.widget.Button
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import com.elrshelper.remote.ui.AppTheme
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.Locale

/**
 * Built-in Wi-Fi OTA workflow for the helper module:
 *   1. download the published elrshelper.bin and verify size/SHA-256/image magic;
 *   2. show instructions to enter OTA on the module and join its ELRS-HELPER AP;
 *   3. POST the binary to http://10.0.0.1/update with live progress.
 */
class OtaUpdateActivity : Activity() {
    companion object {
        const val EXTRA_CURRENT_VERSION = "current_version"
        const val EXTRA_TARGET_VERSION = "target_version"
        const val EXTRA_OTA_URL = "ota_url"
        const val EXTRA_SHA256 = "ota_sha256"
        const val EXTRA_SIZE = "ota_size"

        private const val OTA_UPLOAD_URL = "http://10.0.0.1/update"
        private const val ESP_IMAGE_MAGIC = 0xE9
    }

    private enum class Phase {
        DOWNLOADING, READY, UPLOADING, SUCCESS, DOWNLOAD_ERROR, UPLOAD_ERROR
    }

    private lateinit var btnBack: Button
    private lateinit var tvVersion: TextView
    private lateinit var tvStatus: TextView
    private lateinit var pbProgress: ProgressBar
    private lateinit var tvInstructions: TextView
    private lateinit var btnOpenWifi: Button
    private lateinit var btnAction: Button
    private lateinit var btnClose: Button

    private val handler = Handler(Looper.getMainLooper())
    @Volatile
    private var destroyed = false

    private var phase = Phase.DOWNLOADING
    private var progressPercent = 0
    private var currentVersion = "未知"
    private var targetVersion = ""
    private var otaUrl = ""
    private var expectedSha256: String? = null
    private var expectedSize = -1L
    private var otaFile: File? = null
    private var lastError = ""
    private var lastUploadNeedsRestart = false

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(AppTheme.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_ota_update)
        AppTheme.applySystemBarInsets(this, findViewById<ScrollView>(R.id.otaScrollRoot))
        btnBack = findViewById(R.id.btnOtaBack)
        tvVersion = findViewById(R.id.tvOtaVersion)
        tvStatus = findViewById(R.id.tvOtaStatus)
        pbProgress = findViewById(R.id.pbOta)
        tvInstructions = findViewById(R.id.tvOtaInstructions)
        btnOpenWifi = findViewById(R.id.btnOtaOpenWifi)
        btnAction = findViewById(R.id.btnOtaAction)
        btnClose = findViewById(R.id.btnOtaClose)

        currentVersion = intent.getStringExtra(EXTRA_CURRENT_VERSION)?.takeIf { it.isNotBlank() } ?: "未知"
        targetVersion = intent.getStringExtra(EXTRA_TARGET_VERSION)?.trim().orEmpty()
        otaUrl = intent.getStringExtra(EXTRA_OTA_URL)?.trim().orEmpty()
        expectedSha256 = intent.getStringExtra(EXTRA_SHA256)?.trim()?.lowercase(Locale.US)
        expectedSize = intent.getLongExtra(EXTRA_SIZE, -1L)
        tvVersion.text = "当前版本：$currentVersion\n目标版本：${targetVersion.ifBlank { "未知" }}"

        btnBack.setOnClickListener { finish() }
        btnClose.setOnClickListener { finish() }
        btnOpenWifi.setOnClickListener { openWifiSettings() }
        btnAction.setOnClickListener {
            when (phase) {
                Phase.DOWNLOAD_ERROR -> startDownload()
                Phase.READY, Phase.UPLOAD_ERROR -> startUpload()
                Phase.SUCCESS -> finish()
                else -> {}
            }
        }
        updateUi()
        startDownload()
    }

    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        if (phase == Phase.UPLOADING) return
        @Suppress("DEPRECATION")
        super.onBackPressed()
    }

    override fun onDestroy() {
        destroyed = true
        handler.removeCallbacksAndMessages(null)
        super.onDestroy()
    }

    private fun openWifiSettings() {
        // Connecting to the module hotspot cuts off the update download, so
        // the WiFi entry is only actionable once the firmware is fully saved.
        if (phase != Phase.READY && phase != Phase.UPLOAD_ERROR) return
        try {
            startActivity(Intent(Settings.ACTION_WIFI_SETTINGS))
        } catch (_: Exception) {
            Toast.makeText(this, "无法打开系统 WiFi 设置", Toast.LENGTH_SHORT).show()
        }
    }

    private fun updateUi() {
        btnBack.isEnabled = phase != Phase.UPLOADING
        when (phase) {
            Phase.DOWNLOADING -> {
                pbProgress.visibility = View.VISIBLE
                pbProgress.isIndeterminate = progressPercent < 0
                if (progressPercent >= 0) pbProgress.progress = progressPercent
                tvStatus.text = if (progressPercent >= 0) {
                    "正在下载固件 $progressPercent%…"
                } else {
                    "正在下载固件…"
                }
                tvInstructions.text =
                    "正在从更新服务器下载模块固件，请保持当前网络连接。\n\n" +
                        "下载完成前请勿连接模块 WiFi 热点（ELRS-HELPER），以免下载中断。"
                btnOpenWifi.visibility = View.GONE
                btnOpenWifi.isEnabled = false
                btnAction.visibility = View.VISIBLE
                btnAction.isEnabled = false
                btnAction.text = "下载中…"
                btnClose.visibility = View.VISIBLE
                btnClose.isEnabled = true
            }
            Phase.READY -> {
                pbProgress.visibility = View.VISIBLE
                pbProgress.isIndeterminate = false
                pbProgress.progress = 100
                tvStatus.text = "固件下载完成，可以连接模块 WiFi"
                tvInstructions.text =
                    "固件已下载并校验完成，请按以下步骤操作：\n\n" +
                        "1. 在模块上长按 DOWN 5 秒并确认进入 OTA 更新，开启热点 ELRS-HELPER。\n" +
                        "2. 打开手机 WiFi 设置，连接热点 ELRS-HELPER（密码 elrshelper）。\n" +
                        "3. 若系统提示此 WiFi 无互联网，请选择保持连接。\n" +
                        "4. 返回此页面，点击「上传更新」。"
                btnOpenWifi.visibility = View.VISIBLE
                btnOpenWifi.isEnabled = true
                btnAction.visibility = View.VISIBLE
                btnAction.isEnabled = true
                btnAction.text = "上传更新"
                btnClose.visibility = View.VISIBLE
                btnClose.isEnabled = true
            }
            Phase.UPLOADING -> {
                pbProgress.visibility = View.VISIBLE
                pbProgress.isIndeterminate = false
                pbProgress.progress = progressPercent
                tvStatus.text = "正在上传更新 $progressPercent%…"
                tvInstructions.text = "正在写入模块，请勿关闭页面或断开 WiFi 连接。"
                btnOpenWifi.visibility = View.GONE
                btnOpenWifi.isEnabled = false
                btnAction.visibility = View.VISIBLE
                btnAction.isEnabled = false
                btnAction.text = "上传中…"
                btnClose.visibility = View.VISIBLE
                btnClose.isEnabled = false
            }
            Phase.SUCCESS -> {
                pbProgress.visibility = View.VISIBLE
                pbProgress.isIndeterminate = false
                pbProgress.progress = 100
                tvStatus.text = "更新完成"
                tvInstructions.text =
                    "固件已上传成功，模块将在几秒内自动重启。\n重启后请重新连接模块并确认版本。"
                btnOpenWifi.visibility = View.GONE
                btnOpenWifi.isEnabled = false
                btnAction.visibility = View.VISIBLE
                btnAction.isEnabled = true
                btnAction.text = "完成"
                btnClose.visibility = View.GONE
            }
            Phase.DOWNLOAD_ERROR -> {
                pbProgress.visibility = View.GONE
                tvStatus.text = "下载失败"
                tvInstructions.text =
                    "原因：$lastError\n\n" +
                        "请检查网络连接后点击「重新下载」。下载需要可上网的网络，" +
                        "请勿在下载完成前连接模块 ELRS-HELPER 热点。"
                btnOpenWifi.visibility = View.GONE
                btnOpenWifi.isEnabled = false
                btnAction.visibility = View.VISIBLE
                btnAction.isEnabled = true
                btnAction.text = "重新下载"
                btnClose.visibility = View.VISIBLE
                btnClose.isEnabled = true
            }
            Phase.UPLOAD_ERROR -> {
                pbProgress.visibility = View.GONE
                tvStatus.text = if (lastUploadNeedsRestart) {
                    "上传失败，请重启模块后重试"
                } else {
                    "上传失败"
                }
                tvInstructions.text = if (lastUploadNeedsRestart) {
                    "原因：$lastError\n\n" +
                        "请重启模块后重试：\n" +
                        "1. 将模块断电后重新上电，在模块上重新进入 OTA 更新页面并开启热点 ELRS-HELPER。\n" +
                        "2. 手机连接 WiFi ELRS-HELPER（密码 elrshelper）；系统提示无互联网时选择保持连接。\n" +
                        "3. 返回此页面，点击「重新上传」。"
                } else {
                    "原因：$lastError\n\n请确认：\n" +
                        "1. 模块已进入 OTA 页面并开启热点 ELRS-HELPER。\n" +
                        "2. 手机已连接 WiFi ELRS-HELPER（密码 elrshelper）。\n" +
                        "3. 系统提示无互联网时选择保持连接。\n" +
                        "连接后点击「重新上传」。"
                }
                btnOpenWifi.visibility = View.VISIBLE
                btnOpenWifi.isEnabled = true
                btnAction.visibility = View.VISIBLE
                btnAction.isEnabled = true
                btnAction.text = "重新上传"
                btnClose.visibility = View.VISIBLE
                btnClose.isEnabled = true
            }
        }
    }

    private fun startDownload() {
        if (otaUrl.isBlank()) {
            showDownloadError("固件下载地址无效")
            return
        }
        phase = Phase.DOWNLOADING
        progressPercent = 0
        updateUi()
        val urlText = otaUrl
        val expectSha = expectedSha256
        val expectSize = expectedSize
        Thread({
            var temp: File? = null
            try {
                val connection = URL(urlText).openConnection() as HttpURLConnection
                try {
                    connection.connectTimeout = 10_000
                    connection.readTimeout = 20_000
                    connection.instanceFollowRedirects = true
                    connection.setRequestProperty("Accept", "application/octet-stream")
                    val code = connection.responseCode
                    if (code != HttpURLConnection.HTTP_OK) throw IOException("HTTP $code")
                    val total = connection.contentLengthLong.takeIf { it > 0L }
                        ?: expectSize.takeIf { it > 0L } ?: -1L
                    val dir = File(cacheDir, "ota")
                    if (!dir.exists() && !dir.mkdirs()) throw IOException("无法创建缓存目录")
                    val base = "elrshelper-${sanitizeVersion(targetVersion)}"
                    val target = File(dir, "$base.bin")
                    temp = File(dir, "$base.part")
                    val digest = if (!expectSha.isNullOrBlank()) {
                        MessageDigest.getInstance("SHA-256")
                    } else {
                        null
                    }
                    var written = 0L
                    var lastPost = 0L
                    FileOutputStream(temp).use { output ->
                        connection.inputStream.use { input ->
                            val buffer = ByteArray(16 * 1024)
                            while (true) {
                                val read = input.read(buffer)
                                if (read < 0) break
                                output.write(buffer, 0, read)
                                digest?.update(buffer, 0, read)
                                written += read
                                val now = SystemClock.elapsedRealtime()
                                if (now - lastPost >= 80L) {
                                    lastPost = now
                                    postDownloadProgress(written, total)
                                }
                            }
                        }
                    }
                    if (written <= 0L) throw IOException("下载文件为空")
                    if (expectSize > 0L && written != expectSize) {
                        throw IOException("文件大小不匹配（$written != $expectSize）")
                    }
                    if (digest != null) {
                        val actual = digest.digest().joinToString("") {
                            String.format(Locale.US, "%02x", it.toInt() and 0xFF)
                        }
                        if (!actual.equals(expectSha, ignoreCase = true)) {
                            throw IOException("SHA-256 校验失败")
                        }
                    }
                    val magic = FileInputStream(temp).use { it.read() }
                    if (magic != ESP_IMAGE_MAGIC) throw IOException("不是有效的 ESP 固件文件")
                    if (target.exists() && !target.delete()) throw IOException("无法覆盖旧固件文件")
                    if (!temp.renameTo(target)) throw IOException("无法保存固件文件")
                    temp = null
                    handler.post {
                        if (destroyed) {
                            target.delete()
                            return@post
                        }
                        otaFile = target
                        phase = Phase.READY
                        progressPercent = 100
                        updateUi()
                    }
                } finally {
                    connection.disconnect()
                }
            } catch (error: Exception) {
                temp?.delete()
                val message = error.message ?: "网络错误"
                handler.post {
                    if (!destroyed) showDownloadError(message)
                }
            }
        }, "ota-download").apply {
            isDaemon = true
            start()
        }
    }

    private fun startUpload() {
        val file = otaFile
        if (file == null || !file.exists()) {
            startDownload()
            return
        }
        if (phase == Phase.UPLOADING) return
        phase = Phase.UPLOADING
        progressPercent = 0
        lastUploadNeedsRestart = false
        updateUi()
        Thread({
            var connection: HttpURLConnection? = null
            var wifiMissing = false
            try {
                val wifi = findWifiNetwork()
                if (wifi == null) {
                    wifiMissing = true
                    throw IOException("未检测到已连接的 WiFi，请先连接 ELRS-HELPER 热点")
                }
                val url = URL(OTA_UPLOAD_URL)
                val conn = wifi.openConnection(url) as HttpURLConnection
                connection = conn
                conn.requestMethod = "POST"
                conn.doOutput = true
                conn.connectTimeout = 8_000
                conn.readTimeout = 30_000
                conn.useCaches = false
                conn.instanceFollowRedirects = false
                val total = file.length()
                conn.setFixedLengthStreamingMode(total)
                conn.setRequestProperty("Content-Type", "application/octet-stream")
                conn.setRequestProperty("Connection", "close")
                var written = 0L
                var lastPost = 0L
                conn.outputStream.use { rawOut ->
                    val output = BufferedOutputStream(rawOut, 16 * 1024)
                    FileInputStream(file).use { input ->
                        val buffer = ByteArray(16 * 1024)
                        while (true) {
                            val read = input.read(buffer)
                            if (read < 0) break
                            output.write(buffer, 0, read)
                            written += read
                            val now = SystemClock.elapsedRealtime()
                            if (now - lastPost >= 80L) {
                                lastPost = now
                                postUploadProgress(written, total, false)
                            }
                        }
                    }
                    output.flush()
                }
                postUploadProgress(total, total, true)
                val code = conn.responseCode
                val stream = if (code in 200..299) conn.inputStream else conn.errorStream
                val body = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() }.orEmpty()
                if (code != HttpURLConnection.HTTP_OK || !body.trim().equals("OK", ignoreCase = true)) {
                    val detail = if (body.isNotBlank()) "：${body.trim().take(80)}" else ""
                    throw IOException("模块返回 HTTP $code$detail")
                }
                handler.post {
                    if (destroyed) return@post
                    phase = Phase.SUCCESS
                    progressPercent = 100
                    otaFile = null
                    file.delete()
                    updateUi()
                }
            } catch (error: Exception) {
                val message = error.message ?: "连接失败"
                val needsRestart = !wifiMissing
                handler.post {
                    if (!destroyed) showUploadError(message, needsRestart)
                }
            } finally {
                connection?.disconnect()
            }
        }, "ota-upload").apply {
            isDaemon = true
            start()
        }
    }

    @Suppress("DEPRECATION")
    private fun findWifiNetwork(): Network? {
        val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return null
        return cm.allNetworks.firstOrNull { network ->
            val caps = cm.getNetworkCapabilities(network) ?: return@firstOrNull false
            caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
        }
    }

    private fun postDownloadProgress(written: Long, total: Long) {
        val percent = if (total > 0L) {
            ((written * 100L) / total).toInt().coerceIn(0, 100)
        } else {
            -1
        }
        handler.post {
            if (destroyed || phase != Phase.DOWNLOADING) return@post
            progressPercent = percent
            pbProgress.visibility = View.VISIBLE
            pbProgress.isIndeterminate = percent < 0
            if (percent >= 0) pbProgress.progress = percent
            tvStatus.text = if (percent >= 0) "正在下载固件 $percent%…" else "正在下载固件…"
        }
    }

    private fun postUploadProgress(written: Long, total: Long, waiting: Boolean) {
        val percent = if (total > 0L) {
            ((written * 100L) / total).toInt().coerceIn(0, 99)
        } else {
            0
        }
        handler.post {
            if (destroyed || phase != Phase.UPLOADING) return@post
            progressPercent = if (waiting) 100 else percent
            pbProgress.visibility = View.VISIBLE
            pbProgress.isIndeterminate = false
            pbProgress.progress = progressPercent
            tvStatus.text = if (waiting) "正在等待模块完成写入…" else "正在上传更新 $progressPercent%…"
        }
    }

    private fun showDownloadError(message: String) {
        phase = Phase.DOWNLOAD_ERROR
        lastError = message
        updateUi()
    }

    private fun showUploadError(message: String, promptRestart: Boolean = true) {
        phase = Phase.UPLOAD_ERROR
        lastError = message
        lastUploadNeedsRestart = promptRestart
        updateUi()
    }

    private fun sanitizeVersion(version: String): String {
        val cleaned = version.trim().replace(Regex("[^A-Za-z0-9._-]"), "_").take(32)
        return cleaned.ifEmpty { "ota" }
    }
}
