package com.elrshelper.remote

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.graphics.Paint
import android.net.Uri
import android.os.Bundle
import android.view.View
import android.widget.Button
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import com.elrshelper.remote.settings.AppPrefs
import com.elrshelper.remote.ui.AppTheme
import com.elrshelper.remote.ui.Ui
import com.elrshelper.remote.ui.UpdateDialogs
import com.elrshelper.remote.update.AppVersion
import com.elrshelper.remote.update.UpdateFetchResult
import com.elrshelper.remote.update.UpdateRepository
import com.elrshelper.remote.update.UpdateVersions

/** Standalone software settings page: theme, voice volume, updates and about links. */
class AppSettingsActivity : Activity() {
    companion object {
        const val EXTRA_MODULE_VERSION = "module_version"
        const val EXTRA_MODULE_CONNECTED = "module_connected"
        const val PROJECT_URL = "https://github.com/SchrodiL/ExpressLRS-Helper"
        const val QQ_GROUP_URL = "https://qm.qq.com/q/LIcQjd0Ec"
    }

    private lateinit var appPrefs: AppPrefs
    private lateinit var btnThemeDark: Button
    private lateinit var btnThemeLight: Button
    private lateinit var tvVolumeValue: TextView
    private lateinit var seekVolume: SeekBar
    private lateinit var tvAppVersion: TextView
    private lateinit var tvModuleVersion: TextView
    private lateinit var btnCheckUpdates: Button
    private lateinit var pbUpdate: ProgressBar
    private lateinit var tvUpdateStatus: TextView
    private lateinit var switchAutoApp: Switch
    private lateinit var switchAutoModule: Switch
    private lateinit var tvAboutGithub: TextView
    private lateinit var tvAboutQq: TextView

    private var moduleConnected = false
    private var moduleVersion: String? = null
    private var checkingUpdates = false

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(AppTheme.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_app_settings)
        AppTheme.applySystemBarInsets(this, findViewById<ScrollView>(R.id.settingsScrollRoot))
        appPrefs = AppPrefs(this)

        btnThemeDark = findViewById(R.id.btnThemeDark)
        btnThemeLight = findViewById(R.id.btnThemeLight)
        tvVolumeValue = findViewById(R.id.tvVolumeValue)
        seekVolume = findViewById(R.id.seekVolume)
        tvAppVersion = findViewById(R.id.tvAppVersion)
        tvModuleVersion = findViewById(R.id.tvModuleVersion)
        btnCheckUpdates = findViewById(R.id.btnCheckUpdates)
        pbUpdate = findViewById(R.id.pbSettingsUpdate)
        tvUpdateStatus = findViewById(R.id.tvUpdateStatus)
        switchAutoApp = findViewById(R.id.switchAutoApp)
        switchAutoModule = findViewById(R.id.switchAutoModule)
        tvAboutGithub = findViewById(R.id.tvAboutGithub)
        tvAboutQq = findViewById(R.id.tvAboutQq)

        findViewById<Button>(R.id.btnAppSettingsBack).setOnClickListener { finish() }

        btnThemeDark.setOnClickListener { selectTheme(AppPrefs.THEME_DARK) }
        btnThemeLight.setOnClickListener { selectTheme(AppPrefs.THEME_LIGHT) }
        updateThemeButtons()

        seekVolume.max = 100
        seekVolume.progress = appPrefs.voiceVolumePercent
        tvVolumeValue.text = "${seekVolume.progress}%"
        seekVolume.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, progress: Int, fromUser: Boolean) {
                val value = progress.coerceIn(0, 100)
                tvVolumeValue.text = "$value%"
                if (fromUser) appPrefs.voiceVolumePercent = value
            }

            override fun onStartTrackingTouch(bar: SeekBar?) {}
            override fun onStopTrackingTouch(bar: SeekBar?) {}
        })

        tvAppVersion.text = "APP 版本：${AppVersion.name(this)}"
        moduleConnected = intent.getBooleanExtra(EXTRA_MODULE_CONNECTED, false)
        moduleVersion = if (moduleConnected) {
            intent.getStringExtra(EXTRA_MODULE_VERSION)?.trim()?.takeIf { it.isNotEmpty() }
        } else {
            null
        }
        tvModuleVersion.text = when {
            moduleVersion != null -> "模块版本：$moduleVersion"
            moduleConnected -> "模块版本：尚未读取"
            else -> "模块版本：未连接"
        }

        btnCheckUpdates.setOnClickListener { checkUpdates() }

        switchAutoApp.isChecked = appPrefs.autoCheckApp
        switchAutoApp.setOnCheckedChangeListener { _, checked -> appPrefs.autoCheckApp = checked }
        switchAutoModule.isChecked = appPrefs.autoCheckModule
        switchAutoModule.setOnCheckedChangeListener { _, checked -> appPrefs.autoCheckModule = checked }

        tvAboutGithub.text = PROJECT_URL
        tvAboutGithub.paintFlags = tvAboutGithub.paintFlags or Paint.UNDERLINE_TEXT_FLAG
        tvAboutGithub.setOnClickListener { openUrl(PROJECT_URL) }
        tvAboutQq.text = QQ_GROUP_URL
        tvAboutQq.paintFlags = tvAboutQq.paintFlags or Paint.UNDERLINE_TEXT_FLAG
        tvAboutQq.setOnClickListener { openUrl(QQ_GROUP_URL) }
    }

    private fun selectTheme(mode: String) {
        if (appPrefs.themeMode == mode) return
        appPrefs.themeMode = mode
        recreate()
    }

    private fun updateThemeButtons() {
        val light = appPrefs.themeMode == AppPrefs.THEME_LIGHT
        styleThemeButton(btnThemeDark, selected = !light)
        styleThemeButton(btnThemeLight, selected = light)
    }

    private fun styleThemeButton(button: Button, selected: Boolean) {
        if (selected) {
            button.setBackgroundResource(R.drawable.bg_button_primary)
            button.setTextColor(getColorStateList(R.color.btn_primary_text))
        } else {
            button.setBackgroundResource(R.drawable.bg_button_ghost)
            button.setTextColor(getColorStateList(R.color.btn_ghost_text))
        }
    }

    private fun checkUpdates() {
        if (checkingUpdates) return
        checkingUpdates = true
        btnCheckUpdates.isEnabled = false
        pbUpdate.visibility = View.VISIBLE
        tvUpdateStatus.setTextColor(getColor(R.color.text_secondary))
        tvUpdateStatus.text = "正在检查更新…"
        val currentApp = AppVersion.name(this)
        val currentModule = moduleVersion
        UpdateRepository.fetch(force = true) { result ->
            if (isFinishing || isDestroyed) return@fetch
            checkingUpdates = false
            btnCheckUpdates.isEnabled = true
            pbUpdate.visibility = View.GONE
            when (result) {
                is UpdateFetchResult.Failure -> {
                    tvUpdateStatus.setTextColor(getColor(R.color.danger))
                    val detail = result.message
                    tvUpdateStatus.text = when {
                        detail == "HTTP 404" ->
                            "检查更新失败：更新清单尚未发布（HTTP 404），请稍后重试"
                        detail.startsWith("HTTP ") ->
                            "检查更新失败：更新服务异常（$detail）"
                        else ->
                            "检查更新失败：$detail\n请检查网络连接后重试"
                    }
                    Toast.makeText(this, "检查更新失败", Toast.LENGTH_SHORT).show()
                }
                is UpdateFetchResult.Success -> {
                    val manifest = result.manifest
                    val appUpdate = if (UpdateVersions.isNewer(manifest.app.versionName, currentApp)) {
                        UpdateDialogs.AppUpdate(currentApp, manifest.app)
                    } else {
                        null
                    }
                    val moduleUpdate = if (currentModule != null &&
                        UpdateVersions.isNewer(manifest.module.version, currentModule)
                    ) {
                        UpdateDialogs.ModuleUpdate(currentModule, manifest.module)
                    } else {
                        null
                    }
                    val hasUpdate = appUpdate != null || moduleUpdate != null
                    tvUpdateStatus.setTextColor(getColor(if (hasUpdate) R.color.accent else R.color.ok))
                    tvUpdateStatus.text = when {
                        appUpdate != null && moduleUpdate != null ->
                            "发现 APP ${manifest.app.versionName} 与模块固件 ${manifest.module.version} 更新"
                        appUpdate != null -> "发现 APP ${manifest.app.versionName} 更新"
                        moduleUpdate != null -> "发现模块固件 ${manifest.module.version} 更新"
                        currentModule == null ->
                            "已是最新版本（模块未连接，未检查模块更新）"
                        else -> "已是最新版本"
                    }
                    if (hasUpdate) {
                        val dialog = UpdateDialogs.create(this, appUpdate, moduleUpdate)
                        dialog?.show()
                        dialog?.let { Ui.styleDialogButtons(it) }
                    }
                }
            }
        }
    }

    private fun openUrl(url: String) {
        try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
        } catch (_: Exception) {
            Toast.makeText(this, "无法打开浏览器", Toast.LENGTH_SHORT).show()
        }
    }
}
