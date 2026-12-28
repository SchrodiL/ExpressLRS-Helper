package com.elrshelper.remote

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.OpenableColumns
import android.util.Base64
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowManager
import android.webkit.JavascriptInterface
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.Toast
import com.elrshelper.remote.ui.AppTheme
import java.io.ByteArrayInputStream
import java.io.IOException
import java.util.Locale

/**
 * Full-screen offline host for tools/simulator (the web theme editor).
 *
 * The editor files are copied into the APK assets/theme_editor at build time
 * and served from an intercepted virtual HTTPS origin, so ES modules and the
 * RV32 preview fetch() work without file:// restrictions and without using
 * the network. The WebView exposes one JS bridge method, exportAssets, which
 * hands the packed assets.bin to Android's document picker. Flashing stays in
 * the web/PWA editor over WebSerial and is intentionally unavailable here.
 */
class ThemeEditorActivity : Activity() {
    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(AppTheme.wrapDark(newBase))
    }

    companion object {
        private const val ASSET_ROOT = "theme_editor"
        private const val APP_HOST = "appassets.androidplatform.net"
        private const val START_URL = "https://$APP_HOST/$ASSET_ROOT/index.html"
        private const val ASSET_PREFIX = "/$ASSET_ROOT/"
        private const val REQ_PICK_FILES = 4101
        private const val REQ_EXPORT_ASSETS = 4102
        private const val MAX_ASSETS_BYTES = 0xA0000
        private val ALLOWED_PICK_EXTENSIONS = setOf("png", "jpg", "jpeg", "gif", "ttf", "otf")
        private val ALLOWED_PICK_MIMES = setOf(
            "image/png", "image/jpeg", "image/jpg", "image/gif",
            "font/ttf", "font/otf", "font/sfnt",
            "application/x-font-ttf", "application/x-font-otf",
            "application/font-sfnt"
        )
    }

    private lateinit var webView: WebView
    private var fileChooserCallback: ValueCallback<Array<Uri>>? = null
    @Volatile private var pendingExportBytes: ByteArray? = null
    private var pendingExportName: String = "assets.bin"

    private inner class AndroidBridge {
        @JavascriptInterface
        fun exportAssets(base64: String?, filename: String?): Boolean {
            val encoded = base64 ?: return false
            // Reject oversized input before allocating the decoded array.
            if (encoded.length > MAX_ASSETS_BYTES / 3 * 4 + 4) {
                return false
            }
            val bytes = try {
                Base64.decode(encoded, Base64.DEFAULT)
            } catch (_: IllegalArgumentException) {
                return false
            }
            if (bytes.isEmpty() || bytes.size > MAX_ASSETS_BYTES) {
                return false
            }
            if (pendingExportBytes != null) {
                return false
            }
            pendingExportBytes = bytes
            pendingExportName = sanitizeFilename(filename)
            runOnUiThread {
                if (isFinishing || isDestroyed) {
                    pendingExportBytes = null
                    return@runOnUiThread
                }
                try {
                    val intent = Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
                        addCategory(Intent.CATEGORY_OPENABLE)
                        type = "application/octet-stream"
                        putExtra(Intent.EXTRA_TITLE, pendingExportName)
                    }
                    startActivityForResult(intent, REQ_EXPORT_ASSETS)
                } catch (error: Exception) {
                    pendingExportBytes = null
                    Toast.makeText(
                        this@ThemeEditorActivity,
                        "无法打开保存位置：${error.message ?: "未知错误"}",
                        Toast.LENGTH_LONG
                    ).show()
                }
            }
            return true
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.setBackgroundDrawable(ColorDrawable(Color.BLACK))
        setContentView(R.layout.activity_theme_editor)
        webView = findViewById(R.id.themeEditorWebView)
        applySystemBarInsets()
        setupWebView()
        webView.loadUrl(START_URL)
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun setupWebView() {
        webView.setBackgroundColor(Color.BLACK)
        webView.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            allowFileAccess = false
            allowContentAccess = true
            javaScriptCanOpenWindowsAutomatically = false
            setSupportMultipleWindows(false)
            cacheMode = WebSettings.LOAD_NO_CACHE
        }
        webView.addJavascriptInterface(AndroidBridge(), "AndroidThemeEditor")
        webView.webViewClient = object : WebViewClient() {
            override fun shouldInterceptRequest(
                view: WebView?,
                request: WebResourceRequest?
            ): WebResourceResponse? {
                val uri = request?.url ?: return null
                // Only the virtual asset origin is ours. content:// URIs from
                // the file picker, blob: previews and other schemes must be
                // handled by WebView itself instead of getting a 403 here.
                if (uri.host != APP_HOST ||
                    (uri.scheme != "https" && uri.scheme != "http")
                ) {
                    return null
                }
                return serveAsset(uri)
            }

            override fun shouldOverrideUrlLoading(
                view: WebView?,
                request: WebResourceRequest?
            ): Boolean {
                val uri = request?.url ?: return true
                return uri.host != APP_HOST || !uri.path.orEmpty().startsWith(ASSET_PREFIX)
            }
        }
        webView.webChromeClient = object : WebChromeClient() {
            override fun onShowFileChooser(
                view: WebView?,
                filePathCallback: ValueCallback<Array<Uri>>?,
                fileChooserParams: FileChooserParams?
            ): Boolean {
                fileChooserCallback?.onReceiveValue(null)
                fileChooserCallback = filePathCallback
                val multiple =
                    fileChooserParams?.mode == FileChooserParams.MODE_OPEN_MULTIPLE
                val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                    addCategory(Intent.CATEGORY_OPENABLE)
                    // The editor validates the extension itself; */* keeps
                    // .ttf/.otf files visible on pickers with incomplete MIME maps.
                    type = "*/*"
                    putExtra(Intent.EXTRA_ALLOW_MULTIPLE, multiple)
                }
                return try {
                    startActivityForResult(intent, REQ_PICK_FILES)
                    true
                } catch (error: Exception) {
                    fileChooserCallback = null
                    filePathCallback?.onReceiveValue(null)
                    Toast.makeText(
                        this@ThemeEditorActivity,
                        "无法打开文件选择器：${error.message ?: "未知错误"}",
                        Toast.LENGTH_LONG
                    ).show()
                    false
                }
            }
        }
    }

    private fun applySystemBarInsets() {
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS)
        window.clearFlags(WindowManager.LayoutParams.FLAG_TRANSLUCENT_STATUS)
        window.statusBarColor = Color.BLACK
        window.navigationBarColor = Color.BLACK
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            window.setStatusBarContrastEnforced(false)
            window.setNavigationBarContrastEnforced(false)
        }
        // Apply insets to the FrameLayout wrapper, not the WebView itself:
        // Chromium WebView does not reliably inset its rendered page by the
        // View padding, which left the editor top bar under the status bar.
        val root = findViewById<View>(R.id.themeEditorRoot)
        root.setBackgroundColor(Color.BLACK)
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        window.setDecorFitsSystemWindows(false)
        root.setOnApplyWindowInsetsListener { view, insets ->
            val bars = insets.getInsets(
                WindowInsets.Type.systemBars() or
                    WindowInsets.Type.displayCutout() or
                    WindowInsets.Type.ime()
            )
            view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }
        root.requestApplyInsets()
    }

    private fun serveAsset(uri: Uri): WebResourceResponse {
        if (uri.host != APP_HOST) return emptyResponse(403)
        val path = uri.path ?: return emptyResponse(404)
        if (!path.startsWith(ASSET_PREFIX)) return emptyResponse(404)
        var relative = path.substring(ASSET_PREFIX.length)
        if (relative.isEmpty() || relative.endsWith("/")) relative += "index.html"
        if (relative.contains("..") || relative.contains("\\") || relative.startsWith("/")) {
            return emptyResponse(404)
        }
        return try {
            val stream = assets.open("$ASSET_ROOT/$relative")
            val mime = mimeTypeFor(relative)
            val isText = mime.startsWith("text/") ||
                mime == "application/javascript" ||
                mime == "application/json" ||
                mime == "application/manifest+json"
            WebResourceResponse(
                mime,
                if (isText) "utf-8" else null,
                200,
                "OK",
                mapOf("Cache-Control" to "no-cache"),
                stream
            )
        } catch (_: IOException) {
            emptyResponse(404)
        }
    }

    private fun isAllowedPickedFile(uri: Uri): Boolean {
        if (uri.scheme != "content") return false
        val mime = try {
            contentResolver.getType(uri)?.lowercase(Locale.US)
        } catch (_: Exception) {
            null
        }
        if (mime in ALLOWED_PICK_MIMES) return true
        val name = try {
            contentResolver.query(
                uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null
            )?.use { cursor ->
                if (cursor.moveToFirst()) cursor.getString(0) else null
            }
        } catch (_: Exception) {
            null
        } ?: uri.lastPathSegment
        val ext = name?.substringAfterLast('.', "")?.lowercase(Locale.US) ?: ""
        return ext in ALLOWED_PICK_EXTENSIONS
    }

    private fun emptyResponse(status: Int): WebResourceResponse {
        val reason = if (status == 404) "Not Found" else "Forbidden"
        return WebResourceResponse(
            "text/plain",
            "utf-8",
            status,
            reason,
            emptyMap(),
            ByteArrayInputStream(ByteArray(0))
        )
    }

    private fun mimeTypeFor(path: String): String {
        return when (path.substringAfterLast('.', "").lowercase(Locale.US)) {
            "html", "htm" -> "text/html"
            "css" -> "text/css"
            "js", "mjs" -> "application/javascript"
            "json" -> "application/json"
            "webmanifest" -> "application/manifest+json"
            "png" -> "image/png"
            "svg" -> "image/svg+xml"
            "ico" -> "image/x-icon"
            else -> "application/octet-stream"
        }
    }

    private fun sanitizeFilename(name: String?): String {
        val cleaned = (name ?: "")
            .substringAfterLast('/')
            .substringAfterLast('\\')
            .filter { it >= ' ' && it.code != 0x7f }
            .take(64)
        return if (cleaned.isBlank() || cleaned == "." || cleaned == "..") {
            "assets.bin"
        } else {
            cleaned
        }
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        when (requestCode) {
            REQ_PICK_FILES -> {
                val callback = fileChooserCallback ?: return
                fileChooserCallback = null
                if (resultCode != RESULT_OK || data == null) {
                    callback.onReceiveValue(null)
                    return
                }
                val uris = LinkedHashSet<Uri>()
                data.data?.let { uris.add(it) }
                data.clipData?.let { clip ->
                    for (i in 0 until clip.itemCount) {
                        clip.getItemAt(i)?.uri?.let { uris.add(it) }
                    }
                }
                // The picker is */* for devices with incomplete MIME maps, so
                // filter the returned documents to the image/font types the
                // editor actually supports. This keeps HTML/SVG out of WebView.
                val allowed = uris.filter { isAllowedPickedFile(it) }
                if (allowed.size != uris.size) {
                    Toast.makeText(this, "仅支持 PNG/JPG/GIF/TTF/OTF 文件", Toast.LENGTH_LONG).show()
                }
                callback.onReceiveValue(if (allowed.isEmpty()) null else allowed.toTypedArray())
            }
            REQ_EXPORT_ASSETS -> {
                val bytes = pendingExportBytes
                val name = pendingExportName
                pendingExportBytes = null
                if (resultCode != RESULT_OK || bytes == null) return
                val uri = data?.data ?: return
                try {
                    val stream = contentResolver.openOutputStream(uri, "wt")
                        ?: throw IOException("无法打开输出文件")
                    stream.use { it.write(bytes) }
                    Toast.makeText(
                        this,
                        "已导出 $name",
                        Toast.LENGTH_LONG
                    ).show()
                } catch (error: Exception) {
                    Toast.makeText(
                        this,
                        "导出失败：${error.message ?: "写入错误"}",
                        Toast.LENGTH_LONG
                    ).show()
                }
            }
        }
    }

    override fun onDestroy() {
        fileChooserCallback?.onReceiveValue(null)
        fileChooserCallback = null
        pendingExportBytes = null
        if (::webView.isInitialized) {
            webView.removeJavascriptInterface("AndroidThemeEditor")
            webView.stopLoading()
            (webView.parent as? ViewGroup)?.removeView(webView)
            webView.destroy()
        }
        super.onDestroy()
    }
}
