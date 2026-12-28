package com.elrshelper.remote.ui

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.net.Uri
import android.widget.Toast
import com.elrshelper.remote.OtaUpdateActivity
import com.elrshelper.remote.update.AppRelease
import com.elrshelper.remote.update.ModuleRelease

/**
 * Shared update dialogs for automatic checks and the manual check button.
 * A single dialog shows APP and/or module updates; actions follow the
 * requested labels: APP update offers 更新/取消, module update offers 关闭/去更新,
 * and a combined dialog exposes both actions plus 关闭.
 */
object UpdateDialogs {
    data class AppUpdate(val current: String, val latest: AppRelease)
    data class ModuleUpdate(val current: String, val latest: ModuleRelease)

    /**
     * Invoked right before the WiFi OTA screen starts. MainActivity uses it to
     * leave BLE config mode, which would otherwise block the module's local
     * DOWN-hold OTA entry.
     */
    @Volatile
    var beforeStartOta: (() -> Unit)? = null

    fun create(activity: Activity, app: AppUpdate?, module: ModuleUpdate?): AlertDialog? {
        if (app == null && module == null) return null
        val lines = ArrayList<String>()
        if (app != null) {
            lines.add("APP：${app.current} → ${app.latest.versionName}")
        }
        if (module != null) {
            lines.add("模块固件：${module.current} → ${module.latest.version}")
        }
        val message = "检测到以下更新：\n\n${lines.joinToString("\n")}\n\n请选择操作。"
        val builder = AlertDialog.Builder(activity)
            .setTitle("发现更新")
            .setMessage(message)
        when {
            app != null && module == null -> {
                builder.setPositiveButton("更新") { _, _ -> openUrl(activity, app.latest.url) }
                builder.setNegativeButton("取消", null)
            }
            app == null && module != null -> {
                builder.setPositiveButton("去更新") { _, _ -> startOta(activity, module) }
                builder.setNegativeButton("关闭", null)
            }
            else -> {
                builder.setPositiveButton("更新") { _, _ -> openUrl(activity, app!!.latest.url) }
                builder.setNeutralButton("去更新") { _, _ -> startOta(activity, module!!) }
                builder.setNegativeButton("关闭", null)
            }
        }
        return builder.create()
    }

    private fun openUrl(activity: Activity, url: String) {
        try {
            activity.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
        } catch (_: Exception) {
            Toast.makeText(activity, "无法打开浏览器", Toast.LENGTH_SHORT).show()
        }
    }

    private fun startOta(activity: Activity, module: ModuleUpdate) {
        runCatching { beforeStartOta?.invoke() }
        val latest = module.latest
        val intent = Intent(activity, OtaUpdateActivity::class.java).apply {
            putExtra(OtaUpdateActivity.EXTRA_CURRENT_VERSION, module.current)
            putExtra(OtaUpdateActivity.EXTRA_TARGET_VERSION, latest.version)
            putExtra(OtaUpdateActivity.EXTRA_OTA_URL, latest.url)
            latest.sha256?.let { putExtra(OtaUpdateActivity.EXTRA_SHA256, it) }
            latest.size?.let { putExtra(OtaUpdateActivity.EXTRA_SIZE, it) }
        }
        try {
            activity.startActivity(intent)
        } catch (_: Exception) {
            Toast.makeText(activity, "无法打开 OTA 更新页面", Toast.LENGTH_SHORT).show()
        }
    }
}
