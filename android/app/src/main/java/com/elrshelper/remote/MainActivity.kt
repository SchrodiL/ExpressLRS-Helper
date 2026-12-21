package com.elrshelper.remote

import android.Manifest
import android.annotation.SuppressLint
import android.app.AlertDialog
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.InputFilter
import android.text.InputType
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.TextUtils
import android.text.style.ForegroundColorSpan
import android.text.style.StyleSpan
import android.view.Gravity
import android.view.View
import android.view.WindowInsets
import android.view.WindowManager
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import com.elrshelper.remote.alert.AlertEngine
import com.elrshelper.remote.alert.AlertIds
import com.elrshelper.remote.alert.FcAlertKind
import com.elrshelper.remote.alert.FcAlertTiming
import com.elrshelper.remote.alert.FcModeRange
import com.elrshelper.remote.alert.FcModeAlertEngine
import com.elrshelper.remote.alert.FcModeAudioPreset
import com.elrshelper.remote.alert.FcModeRule
import com.elrshelper.remote.ble.BleClient
import com.elrshelper.remote.ble.BleState
import com.elrshelper.remote.ble.ScanEntry
import com.elrshelper.remote.protocol.AuthStatus
import com.elrshelper.remote.protocol.BindingCodec
import com.elrshelper.remote.protocol.BindingStatus
import com.elrshelper.remote.protocol.Cancellable
import com.elrshelper.remote.protocol.EnterConfigStatus
import com.elrshelper.remote.protocol.ExitConfigStatus
import com.elrshelper.remote.protocol.FcFetchError
import com.elrshelper.remote.protocol.FcFetchInfo
import com.elrshelper.remote.protocol.FcFetchState
import com.elrshelper.remote.protocol.FcFetchStatusCodec
import com.elrshelper.remote.protocol.FcModeCodec
import com.elrshelper.remote.protocol.FcModeInfo
import com.elrshelper.remote.protocol.FcRequests
import com.elrshelper.remote.protocol.FcStatus
import com.elrshelper.remote.protocol.FrameCodec
import com.elrshelper.remote.protocol.FrameTransport
import com.elrshelper.remote.protocol.ModelIdCodec
import com.elrshelper.remote.protocol.ModelIdStatus
import com.elrshelper.remote.protocol.Opcodes
import com.elrshelper.remote.protocol.ParamCodec
import com.elrshelper.remote.protocol.ParamDescriptor
import com.elrshelper.remote.protocol.ParamResponse
import com.elrshelper.remote.protocol.ParamResponseCodec
import com.elrshelper.remote.protocol.ParamStatus
import com.elrshelper.remote.protocol.ParamType
import com.elrshelper.remote.protocol.Pong
import com.elrshelper.remote.protocol.PongCodec
import com.elrshelper.remote.protocol.ProtocolConstants
import com.elrshelper.remote.protocol.ProtocolController
import com.elrshelper.remote.protocol.ProtocolScheduler
import com.elrshelper.remote.protocol.ReloadStatus
import com.elrshelper.remote.protocol.RequestOutcome
import com.elrshelper.remote.protocol.RequestPayloads
import com.elrshelper.remote.protocol.StatusByteCodec
import com.elrshelper.remote.protocol.StatusCodec
import com.elrshelper.remote.protocol.StatusInfo
import com.elrshelper.remote.protocol.Telemetry
import com.elrshelper.remote.protocol.TelemetryCodec
import com.elrshelper.remote.protocol.WriteStatus
import com.elrshelper.remote.settings.AlertPrefs
import com.elrshelper.remote.settings.FcConfigMeta
import com.elrshelper.remote.settings.FcModePrefs
import com.elrshelper.remote.ui.ChannelBarsView
import com.elrshelper.remote.ui.ModeRangeBarView
import com.elrshelper.remote.ui.SettingsDialog
import com.elrshelper.remote.ui.Ui
import com.elrshelper.remote.vibration.VibrationPlayer
import com.elrshelper.remote.voice.VoiceClip
import com.elrshelper.remote.voice.VoiceLanguage
import com.elrshelper.remote.voice.VoicePlayer
import java.util.Locale
import java.util.TreeMap

/**
 * Single-activity, foreground-only BLE remote for ELRS Helper (protocol v1).
 * Uses only Android framework widgets (no AndroidX, no Compose, no network, no TTS).
 */
class MainActivity : android.app.Activity(), BleClient.Listener {

    private enum class ParamsState { NOT_LOADED, LOADING, LOADED, ERROR }

    private class ParamRowHolder(
        var descriptor: ParamDescriptor,
        val row: LinearLayout,
        val title: TextView,
        val meta: TextView,
        val valueText: TextView?,
        val spinner: Spinner?,
        val adapter: ArrayAdapter<String>?,
        val actionButton: Button?,
        val switchView: Switch?
    ) {
        var spinnerShownIndex: Int = -1
        /** Displayed spinner position -> original CRSF option index. */
        var optionWireIndices: List<Int> = emptyList()
        var updatingSwitch: Boolean = false
    }

    private class FcModeRowHolder(
        var rule: FcModeRule,
        val info: LinearLayout,
        val name: TextView,
        val state: TextView,
        val kindSpinner: Spinner,
        val timingSpinner: Spinner,
        val styleSpinner: Spinner,
        val rangeBar: ModeRangeBarView,
        val minView: TextView,
        val maxView: TextView
    ) {
        var lastLive: Boolean = false
        var lastActive: Boolean? = null
        var lastEnabled: Boolean? = null
    }

    // ---- views: header ----
    private lateinit var btnMute: Button
    private lateinit var btnSettings: Button
    private lateinit var btnThemeEditor: Button

    // ---- views: connection ----
    private lateinit var tvBleState: TextView
    private lateinit var tvDeviceName: TextView
    private lateinit var tvModuleInfo: TextView
    private lateinit var tvHelperFw: TextView
    private lateinit var tvModeChip: TextView
    private lateinit var tvAuthChip: TextView
    private lateinit var tvOwnChip: TextView
    private lateinit var tvCapabilities: TextView
    private lateinit var spinnerDevices: Spinner
    private lateinit var btnScan: Button
    private lateinit var btnConnect: Button
    private lateinit var etPin: EditText
    private lateinit var btnAuth: Button
    private lateinit var tvConnMessage: TextView

    // ---- views: telemetry ----
    private lateinit var tvTelemetryChip: TextView
    private lateinit var tvAlertLine: TextView
    private lateinit var tvLinkState: TextView
    private lateinit var tvRssi1: TextView
    private lateinit var tvRssi2: TextView
    private lateinit var tvLq: TextView
    private lateinit var tvSnr: TextView
    private lateinit var tvAntenna: TextView
    private lateinit var tvRfMode: TextView
    private lateinit var tvTxPower: TextView
    private lateinit var tvPackets: TextView
    private lateinit var tvDownlink: TextView
    private lateinit var tvBatteryState: TextView
    private lateinit var tvBatteryVoltage: TextView
    private lateinit var tvBatteryCurrent: TextView
    private lateinit var tvBatteryRemaining: TextView
    private lateinit var tvBatteryCells: TextView
    private lateinit var tvBatteryPerCell: TextView
    private lateinit var tvGpsState: TextView
    private lateinit var tvGpsLat: TextView
    private lateinit var tvGpsLon: TextView
    private lateinit var tvGpsSats: TextView
    private lateinit var tvGpsAlt: TextView
    private lateinit var tvGpsSpeed: TextView
    private lateinit var tvGpsHeading: TextView
    private lateinit var tvAttitudeState: TextView
    private lateinit var tvPitch: TextView
    private lateinit var tvRoll: TextView
    private lateinit var tvYaw: TextView
    private lateinit var tvFlightMode: TextView
    private lateinit var tvElrsState: TextView
    private lateinit var tvElrsLine: TextView
    private lateinit var tvElrsMessage: TextView
    private lateinit var tvChannelsState: TextView
    private lateinit var channelBars: ChannelBarsView

    // ---- views: config ----
    private lateinit var tvConfigModeChip: TextView
    private lateinit var tvConfigHint: TextView
    private lateinit var tvConfigStatus: TextView
    private lateinit var btnEnterConfig: Button
    private lateinit var btnExitConfig: Button
    private lateinit var tvParamsMeta: TextView

    // ---- views: parameters ----
    private lateinit var btnReloadParams: Button
    private lateinit var pbParams: ProgressBar
    private lateinit var tvParamStatus: TextView
    private lateinit var paramsContainer: LinearLayout
    private lateinit var tvParamsEmpty: TextView

    // ---- views: FC channel mode announcements ----
    private lateinit var tvFcChip: TextView
    private lateinit var tvFcHint: TextView
    private lateinit var spinnerFcLang: Spinner
    private lateinit var btnFcFetch: Button
    private lateinit var btnFcModeOnly: Button
    private lateinit var btnFcModeOnOff: Button
    private lateinit var btnFcDefault: Button
    private lateinit var pbFc: ProgressBar
    private lateinit var tvFcStatus: TextView
    private lateinit var tvFcSummary: TextView
    private lateinit var fcModesContainer: LinearLayout
    private lateinit var tvFcEmpty: TextView

    // ---- core ----
    private lateinit var ble: BleClient
    private lateinit var controller: ProtocolController
    private lateinit var voice: VoicePlayer
    private lateinit var vibration: VibrationPlayer
    private lateinit var prefs: AlertPrefs
    private lateinit var fcPrefs: FcModePrefs
    private lateinit var engine: AlertEngine
    private val modeEngine = FcModeAlertEngine()
    private val handler = Handler(Looper.getMainLooper())
    private val scheduler = object : ProtocolScheduler {
        override fun postDelayed(delayMs: Long, task: () -> Unit): Cancellable {
            val runnable = Runnable { task() }
            handler.postDelayed(runnable, delayMs)
            return Cancellable { handler.removeCallbacks(runnable) }
        }
    }

    private var destroyed = false
    private var muted = false

    // ---- BLE / scan state ----
    private var bleState: BleState = BleState.IDLE
    private var bleDetail: String = ""
    private var scanEntries: List<ScanEntry> = emptyList()
    private var selectedAddress: String? = null
    private var deviceAdapter: ArrayAdapter<String>? = null
    private var spinnerSignature: String = ""
    private var autoConnectEntry: ScanEntry? = null
    private var autoConnectArmed = false
    private var autoConnectConsidered = false
    private var pendingPermissionAction: (() -> Unit)? = null
    private var pendingEnableBtAction: (() -> Unit)? = null
    private var pendingReconnectAuth = false
    private var initialScanDone = false
    private var effectiveMtu = ProtocolConstants.DEFAULT_MTU
    private var chunkNegotiated = false
    private var chunkNegotiateRetryCount = 0
    private var chunkNegotiateToken = 0

    // ---- protocol / session state ----
    private var authenticated = false
    private var authInFlight = false
    private var lastAuthError: String? = null
    private var pong: Pong? = null
    private var lastStatus: StatusInfo? = null
    private var currentMode = 0
    private var paramCount = 0
    private var paramsLoadedFlag = false
    private var deviceId = ProtocolConstants.DEFAULT_DEVICE_ID
    private var paramsRevision = -1L
    private var loadedRevision = -1L
    private var awaitingParamsLoaded = false
    private var fastPollUntil = 0L
    private var polling = false
    private var statusFailures = 0

    // ---- config status override ----
    private var configOverride: String? = null
    private var configOverrideIsError = false

    // ---- parameter list state ----
    private var paramsState = ParamsState.NOT_LOADED
    private var paramsError: String? = null
    private var lastLoadFailureAt = 0L
    private var reloadRequested = false
    private var fetchingParams = false
    private var fetchToken = 0
    private var fetchCount = 0
    private var fetchNextField = 1
    private var fetchEndField = 0
    private var fetchDoneCount = 0
    private var fetchInFlight = HashSet<Int>()
    private var fetchRetryCounts = HashMap<Int, Int>()
    private var fetchRetryPending = HashSet<Int>()
    private var fetchDeviceId = ProtocolConstants.DEFAULT_DEVICE_ID
    private var fetchCollected: TreeMap<Int, ParamDescriptor> = TreeMap()
    private val descriptors = TreeMap<Int, ParamDescriptor>()
    private val rowHolders = HashMap<Int, ParamRowHolder>()
    private var refetchRunnable: Runnable? = null
    private var paramOverrideText: String? = null
    private var paramOverrideIsError = false
    private var bindPhraseLast: String = ""

    // ---- synthetic Model ID row + Binding Phrase UID line ----
    private var modelIdOverride: Int? = null
    private var uidValid = false
    private var uidHex = ""
    private var uidInFlight = false
    private var uidRetries = 0
    private var uidTimedOut = false
    private var uidRebootPending = false
    private var uidSessionToken = 0
    private var uidPollRunnable: Runnable? = null

    // ---- telemetry UI state ----
    private var lastTelemetry: Telemetry? = null
    private var lastTelemetryAtMs = 0L
    private var telemetryEverReceived = false
    private var lastRenderedStale = false
    private var everLinkValid = false
    private var everElrsValid = false
    private var everBatteryValid = false
    private var everGpsValid = false
    private var everAttitudeValid = false
    private var everFlightModeValid = false
    private var everChannelsValid = false

    // ---- FC channel mode announcements ----
    private var fcLanguage = VoiceLanguage.ZH
    private var fcMeta: FcConfigMeta? = null
    private var fcRules: List<FcModeRule> = emptyList()
    private var fcFetching = false
    private var fcDownloading = false
    private var fcDownloadIndex = 0
    private var fcDownloadTotal = 0
    private var fcDownloadCollected = ArrayList<FcModeInfo>()
    private var fcSessionInfo: FcFetchInfo? = null
    private var fcErrorText: String? = null
    private var fcFetchToken = 0
    private var fcPolling = false
    private var fcAutoRetriesLeft = 0
    private var fcRequestRetries = 0
    private var fcRetryHint: String? = null
    private var modeBaselineArmed = false
    private val fcModeRows = ArrayList<FcModeRowHolder>()

    private val fcPollRunnable = object : Runnable {
        override fun run() {
            fcPolling = false
            pollFcFetchStatus(fcFetchToken)
        }
    }

    private val pollRunnable = object : Runnable {
        override fun run() {
            polling = false
            pollTick()
        }
    }

    private val autoConnectRunnable = Runnable {
        if (destroyed || bleState != BleState.SCANNING) return@Runnable
        val entry = autoConnectEntry ?: return@Runnable
        if (scanEntries.none { it.address == entry.address }) return@Runnable
        selectedAddress = entry.address
        connectSelected()
    }

    private val uiTick = object : Runnable {
        override fun run() {
            if (destroyed) return
            val now = now()
            handleAlerts(engine.tick(now))
            val stale = lastTelemetry != null && now - lastTelemetryAtMs > TELEMETRY_STALE_MS
            if (stale && modeBaselineArmed) {
                modeEngine.resetBaseline()
                modeBaselineArmed = false
            }
            if (stale) applyFcModeLiveChannels(null)
            if (lastTelemetry != null && stale != lastRenderedStale) {
                renderTelemetryFull(stale, now)
            } else {
                updateTelemetryAgeChip(now, stale)
            }
            updateAlertLine()
            handler.postDelayed(this, UI_TICK_MS)
        }
    }

    // =============================================================================================
    // Lifecycle
    // =============================================================================================

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        applySystemBarInsets()
        bindViews()

        prefs = AlertPrefs(this)
        bindPhraseLast = getSharedPreferences(AlertPrefs.PREFS_NAME, MODE_PRIVATE)
            .getString(KEY_BIND_PHRASE_LAST, "") ?: ""
        engine = AlertEngine(prefs.loadThresholds())
        muted = prefs.muted
        fcPrefs = FcModePrefs(this)
        fcLanguage = fcPrefs.loadLanguage()
        fcMeta = fcPrefs.loadMeta()
        fcRules = fcPrefs.loadRules()

        voice = VoicePlayer(this)
        voice.shouldPlayAlert = { alertId -> engine.isConditionActive(alertId) }
        voice.preloadLanguage(fcLanguage)
        voice.setMuted(muted)
        vibration = VibrationPlayer(this)
        vibration.setEnabled(!muted)

        ble = BleClient(this, this)
        controller = ProtocolController(
            FrameTransport { msgId, chunks, onSent -> ble.sendFrame(msgId, chunks, onSent) },
            scheduler,
            maxInFlight = PARAM_FETCH_WINDOW,
            pipelinedOpcodes = setOf(Opcodes.GET_PARAM)
        )

        setupHeader()
        setupConnectionViews()
        setupConfigViews()
        setupParamsViews()
        setupFcModeViews()

        resetProtocolSession()
        modeEngine.setRules(fcRules, null)
        modeBaselineArmed = false
        renderFcModeRows()
        engine.setBleConnected(now(), false)
        updateMuteUi()
        updateScanResults(emptyList(), false)
        renderTelemetryFull(false, now())
        updateTelemetryAgeChip(now(), false)
        updateAlertLine()
        updateConnectionUi()
        updateConfigUi()
        updateParamsStatusUi()

        handler.postDelayed(uiTick, UI_TICK_MS)

        if (!hasBlePermissions()) {
            tvConnMessage.text = "点击“扫描”授予蓝牙权限并搜索 ELRS-Helper。"
        } else if (!ble.isBluetoothEnabled()) {
            tvConnMessage.text = "蓝牙未开启：点击“扫描”并允许开启蓝牙。"
        } else {
            handler.postDelayed({
                if (!destroyed && !initialScanDone && bleState == BleState.IDLE) {
                    initialScanDone = true
                    beginScanFlow()
                }
            }, 350L)
        }
    }

    /**
     * Draw edge-to-edge behind a transparent status bar on Android 11+, while
     * padding the scroll content clear of system bars, cutouts and the IME.
     * clipToPadding=false lets scrolled content pass behind the transparent bar
     * once the padded top area is scrolled past.
     */
    private fun applySystemBarInsets() {
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS)
        window.clearFlags(WindowManager.LayoutParams.FLAG_TRANSLUCENT_STATUS)
        @Suppress("DEPRECATION")
        window.statusBarColor = Color.TRANSPARENT
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            // Do not let the system draw a contrast scrim behind the transparent bar.
            window.setStatusBarContrastEnforced(false)
        }
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        window.setDecorFitsSystemWindows(false)
        val scroll = findViewById<ScrollView>(R.id.scrollRoot)
        scroll.clipToPadding = false
        scroll.setOnApplyWindowInsetsListener { view, insets ->
            val bars = insets.getInsets(
                WindowInsets.Type.systemBars() or
                    WindowInsets.Type.displayCutout() or
                    WindowInsets.Type.ime()
            )
            view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }
        scroll.requestApplyInsets()
    }

    override fun onResume() {
        super.onResume()
        if (!destroyed && bleState == BleState.BLUETOOTH_OFF && ble.isBluetoothEnabled()) {
            bleState = BleState.IDLE
            tvConnMessage.text = "蓝牙已开启，点击“扫描”搜索 ELRS-Helper。"
            updateConnectionUi()
        }
    }

    override fun onDestroy() {
        destroyed = true
        handler.removeCallbacksAndMessages(null)
        cancelPoll()
        cancelAutoConnect()
        bleState = BleState.DISCONNECTED
        try {
            ble.close()
        } catch (_: Exception) {
        }
        try {
            controller.onDisconnected()
        } catch (_: Exception) {
        }
        try {
            voice.release()
        } catch (_: Exception) {
        }
        try {
            vibration.release()
        } catch (_: Exception) {
        }
        super.onDestroy()
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode != REQ_BLE_PERMISSIONS) return
        val action = pendingPermissionAction
        pendingPermissionAction = null
        if (hasBlePermissions()) {
            action?.invoke()
        } else {
            tvConnMessage.text = "未授予蓝牙权限：无法扫描或连接。请再次点击“扫描”重新授权，或到系统设置中开启“附近设备”权限。"
            updateConnectionUi()
            toast("需要蓝牙权限才能扫描和连接设备")
        }
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != REQ_ENABLE_BLUETOOTH) return
        val action = pendingEnableBtAction
        pendingEnableBtAction = null
        if (ble.isBluetoothEnabled()) {
            action?.invoke()
        } else {
            bleState = BleState.BLUETOOTH_OFF
            tvConnMessage.text = "蓝牙仍未开启。点击“扫描”可再次请求开启。"
            updateConnectionUi()
        }
    }

    // =============================================================================================
    // View binding and static listeners
    // =============================================================================================

    private fun bindViews() {
        btnMute = findViewById(R.id.btnMute)
        btnSettings = findViewById(R.id.btnSettings)
        btnThemeEditor = findViewById(R.id.btnThemeEditor)

        tvBleState = findViewById(R.id.tvBleState)
        tvDeviceName = findViewById(R.id.tvDeviceName)
        tvModuleInfo = findViewById(R.id.tvModuleInfo)
        tvHelperFw = findViewById(R.id.tvHelperFw)
        tvModeChip = findViewById(R.id.tvModeChip)
        tvAuthChip = findViewById(R.id.tvAuthChip)
        tvOwnChip = findViewById(R.id.tvOwnChip)
        tvCapabilities = findViewById(R.id.tvCapabilities)
        spinnerDevices = findViewById(R.id.spinnerDevices)
        btnScan = findViewById(R.id.btnScan)
        btnConnect = findViewById(R.id.btnConnect)
        etPin = findViewById(R.id.etPin)
        btnAuth = findViewById(R.id.btnAuth)
        tvConnMessage = findViewById(R.id.tvConnMessage)

        tvTelemetryChip = findViewById(R.id.tvTelemetryChip)
        tvAlertLine = findViewById(R.id.tvAlertLine)
        tvLinkState = findViewById(R.id.tvLinkState)
        tvRssi1 = findViewById(R.id.tvRssi1)
        tvRssi2 = findViewById(R.id.tvRssi2)
        tvLq = findViewById(R.id.tvLq)
        tvSnr = findViewById(R.id.tvSnr)
        tvAntenna = findViewById(R.id.tvAntenna)
        tvRfMode = findViewById(R.id.tvRfMode)
        tvTxPower = findViewById(R.id.tvTxPower)
        tvPackets = findViewById(R.id.tvPackets)
        tvDownlink = findViewById(R.id.tvDownlink)
        tvBatteryState = findViewById(R.id.tvBatteryState)
        tvBatteryVoltage = findViewById(R.id.tvBatteryVoltage)
        tvBatteryCurrent = findViewById(R.id.tvBatteryCurrent)
        tvBatteryRemaining = findViewById(R.id.tvBatteryRemaining)
        tvBatteryCells = findViewById(R.id.tvBatteryCells)
        tvBatteryPerCell = findViewById(R.id.tvBatteryPerCell)
        tvGpsState = findViewById(R.id.tvGpsState)
        tvGpsLat = findViewById(R.id.tvGpsLat)
        tvGpsLon = findViewById(R.id.tvGpsLon)
        tvGpsSats = findViewById(R.id.tvGpsSats)
        tvGpsAlt = findViewById(R.id.tvGpsAlt)
        tvGpsSpeed = findViewById(R.id.tvGpsSpeed)
        tvGpsHeading = findViewById(R.id.tvGpsHeading)
        tvAttitudeState = findViewById(R.id.tvAttitudeState)
        tvPitch = findViewById(R.id.tvPitch)
        tvRoll = findViewById(R.id.tvRoll)
        tvYaw = findViewById(R.id.tvYaw)
        tvFlightMode = findViewById(R.id.tvFlightMode)
        tvElrsState = findViewById(R.id.tvElrsState)
        tvElrsLine = findViewById(R.id.tvElrsLine)
        tvElrsMessage = findViewById(R.id.tvElrsMessage)
        tvChannelsState = findViewById(R.id.tvChannelsState)
        channelBars = findViewById(R.id.channelBars)

        tvConfigModeChip = findViewById(R.id.tvConfigModeChip)
        tvConfigHint = findViewById(R.id.tvConfigHint)
        tvConfigStatus = findViewById(R.id.tvConfigStatus)
        btnEnterConfig = findViewById(R.id.btnEnterConfig)
        btnExitConfig = findViewById(R.id.btnExitConfig)
        tvParamsMeta = findViewById(R.id.tvParamsMeta)

        btnReloadParams = findViewById(R.id.btnReloadParams)
        pbParams = findViewById(R.id.pbParams)
        tvParamStatus = findViewById(R.id.tvParamStatus)
        paramsContainer = findViewById(R.id.paramsContainer)
        tvParamsEmpty = findViewById(R.id.tvParamsEmpty)

        tvFcChip = findViewById(R.id.tvFcChip)
        tvFcHint = findViewById(R.id.tvFcHint)
        spinnerFcLang = findViewById(R.id.spinnerFcLang)
        btnFcFetch = findViewById(R.id.btnFcFetch)
        btnFcModeOnly = findViewById(R.id.btnFcModeOnly)
        btnFcModeOnOff = findViewById(R.id.btnFcModeOnOff)
        btnFcDefault = findViewById(R.id.btnFcDefault)
        pbFc = findViewById(R.id.pbFc)
        tvFcStatus = findViewById(R.id.tvFcStatus)
        tvFcSummary = findViewById(R.id.tvFcSummary)
        fcModesContainer = findViewById(R.id.fcModesContainer)
        tvFcEmpty = findViewById(R.id.tvFcEmpty)
    }

    private fun setupHeader() {
        btnMute.setOnClickListener {
            muted = !muted
            prefs.muted = muted
            voice.setMuted(muted)
            vibration.setEnabled(!muted)
            updateMuteUi()
            updateAlertLine()
            toast(if (muted) "语音与振动告警已静音" else "语音与振动告警已开启")
        }
        btnSettings.setOnClickListener {
            SettingsDialog.show(this, engine.thresholds) { updated ->
                engine.updateThresholds(updated)
                prefs.saveThresholds(updated)
                updateAlertLine()
                toast("告警阈值已保存")
            }
        }
        btnThemeEditor.setOnClickListener {
            startActivity(Intent(this, ThemeEditorActivity::class.java))
        }
    }

    private fun setupConnectionViews() {
        val initial = listOf("未发现设备，点击“扫描”")
        val adapter = ArrayAdapter(this, R.layout.item_spinner_selected, android.R.id.text1, initial)
        adapter.setDropDownViewResource(R.layout.item_spinner_dropdown)
        spinnerDevices.adapter = adapter
        deviceAdapter = adapter
        spinnerSignature = initial.joinToString("|")
        spinnerDevices.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onNothingSelected(parent: AdapterView<*>?) {}
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                val entry = scanEntries.getOrNull(position) ?: return
                if (entry.address != selectedAddress) {
                    selectedAddress = entry.address
                    cancelAutoConnect()
                    if (bleState == BleState.SCANNING) {
                        tvConnMessage.text = "已选择 ${entry.name} · ${entry.address}，点击“连接”建立连接。"
                    }
                }
            }
        }

        btnScan.setOnClickListener {
            if (bleState == BleState.SCANNING) {
                ble.stopScan()
            } else {
                beginScanFlow()
            }
        }
        btnConnect.setOnClickListener {
            when (bleState) {
                BleState.CONNECTING, BleState.DISCOVERING, BleState.CONFIGURING, BleState.READY, BleState.RETRY_WAIT -> {
                    cancelAutoConnect()
                    pendingReconnectAuth = false
                    ble.disconnect()
                }
                else -> connectSelected()
            }
        }
        btnAuth.setOnClickListener {
            when (bleState) {
                BleState.READY -> authenticate()
                BleState.SCANNING, BleState.CONNECTING, BleState.DISCOVERING, BleState.CONFIGURING -> toast("正在连接，请稍候…")
                else -> {
                    withBlePermissions {
                        withBluetoothEnabled {
                            pendingReconnectAuth = true
                            if (!ble.reconnectLast()) {
                                pendingReconnectAuth = false
                                toast("请先扫描并连接 ELRS-Helper")
                            }
                        }
                    }
                }
            }
        }
        etPin.setOnEditorActionListener { _, _, _ ->
            if (bleState == BleState.READY) authenticate()
            true
        }
    }

    private fun setupConfigViews() {
        btnEnterConfig.setOnClickListener { confirmEnterConfig() }
        btnExitConfig.setOnClickListener { confirmExitConfig() }
    }

    private fun setupParamsViews() {
        btnReloadParams.setOnClickListener { reloadParams() }
    }

    private fun setupFcModeViews() {
        val langLabels = VoiceLanguage.entries.map { it.label }
        val adapter = ArrayAdapter(this, R.layout.item_spinner_selected, android.R.id.text1, langLabels)
        adapter.setDropDownViewResource(R.layout.item_spinner_dropdown)
        spinnerFcLang.adapter = adapter
        val initialIndex = VoiceLanguage.entries.indexOf(fcLanguage).coerceAtLeast(0)
        spinnerFcLang.setSelection(initialIndex, false)
        spinnerFcLang.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onNothingSelected(parent: AdapterView<*>?) {}
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                val selected = VoiceLanguage.entries.getOrNull(position) ?: return
                if (selected == fcLanguage) return
                fcLanguage = selected
                fcPrefs.saveLanguage(selected)
                voice.preloadLanguage(selected)
                updateFcUi()
                toast("播报语言：${selected.label}")
            }
        }
        btnFcFetch.setOnClickListener { startFcFetch() }
        btnFcModeOnly.setOnClickListener { applyFcModePreset(FcModeAudioPreset.MODE_ONLY) }
        btnFcModeOnOff.setOnClickListener { applyFcModePreset(FcModeAudioPreset.ON_OFF) }
        btnFcDefault.setOnClickListener { resetFcRangesToDefault() }
    }

    // =============================================================================================
    // Permissions / Bluetooth enable / scanning
    // =============================================================================================

    private fun requiredBlePermissions(): Array<String> =
        if (Build.VERSION.SDK_INT >= 31) {
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        } else {
            // Android 10/11 need location permission (fine + coarse) for BLE scan results.
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION)
        }

    private fun hasBlePermissions(): Boolean =
        requiredBlePermissions().all { checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }

    private fun withBlePermissions(action: () -> Unit) {
        if (hasBlePermissions()) {
            action()
        } else {
            pendingPermissionAction = action
            requestPermissions(requiredBlePermissions(), REQ_BLE_PERMISSIONS)
        }
    }

    @SuppressLint("MissingPermission")
    private fun withBluetoothEnabled(action: () -> Unit) {
        val adapter = (getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter
        if (adapter == null) {
            bleState = BleState.UNAVAILABLE
            tvConnMessage.text = "此设备不支持蓝牙。"
            updateConnectionUi()
            return
        }
        if (adapter.isEnabled) {
            action()
            return
        }
        pendingEnableBtAction = action
        try {
            @Suppress("DEPRECATION")
            startActivityForResult(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE), REQ_ENABLE_BLUETOOTH)
        } catch (_: Exception) {
            pendingEnableBtAction = null
            toast("无法打开蓝牙开启请求，请手动开启蓝牙")
        }
    }

    private fun beginScanFlow() {
        pendingReconnectAuth = false
        withBlePermissions {
            withBluetoothEnabled {
                cancelAutoConnect()
                autoConnectEntry = null
                autoConnectArmed = false
                ble.startScan()
            }
        }
    }

    private fun cancelAutoConnect() {
        handler.removeCallbacks(autoConnectRunnable)
        autoConnectArmed = false
    }

    private fun connectSelected() {
        val entry = scanEntries.firstOrNull { it.address == selectedAddress } ?: scanEntries.firstOrNull()
        if (entry == null) {
            toast("未发现设备，请点击“扫描”")
            return
        }
        selectedAddress = entry.address
        cancelAutoConnect()
        pendingReconnectAuth = false
        withBlePermissions {
            withBluetoothEnabled {
                ble.connect(entry.device)
            }
        }
    }

    private fun updateScanResults(entries: List<ScanEntry>, scanning: Boolean) {
        scanEntries = entries
        if (selectedAddress != null && entries.none { it.address == selectedAddress }) {
            selectedAddress = entries.firstOrNull()?.address
        } else if (selectedAddress == null && entries.isNotEmpty()) {
            selectedAddress = entries.first().address
        }
        val labels = if (entries.isEmpty()) {
            listOf(if (scanning) "正在扫描 ELRS-Helper…" else "未发现设备，点击“扫描”")
        } else {
            entries.map { "${it.name} · ${it.address} · ${it.rssi} dBm" }
        }
        val signature = entries.joinToString(",") { it.address } + (if (scanning) "|S" else "|I")
        if (signature != spinnerSignature) {
            spinnerSignature = signature
            val adapter = ArrayAdapter(this, R.layout.item_spinner_selected, android.R.id.text1, labels)
            adapter.setDropDownViewResource(R.layout.item_spinner_dropdown)
            deviceAdapter = adapter
            spinnerDevices.adapter = adapter
        }
        val selIdx = entries.indexOfFirst { it.address == selectedAddress }
        if (selIdx >= 0 && spinnerDevices.selectedItemPosition != selIdx) {
            spinnerDevices.setSelection(selIdx, false)
        }
        if (scanning) {
            if (entries.isEmpty()) {
                tvConnMessage.text = "正在扫描 ELRS-Helper…（12 秒后自动停止）"
            } else if (!autoConnectConsidered) {
                // Arm auto-connect only once per scan, so a manual selection or cancellation is
                // never overridden by later scan results.
                autoConnectConsidered = true
                autoConnectEntry = entries.maxByOrNull { it.rssi }
                autoConnectArmed = true
                tvConnMessage.text = "发现 ${entries.size} 个设备，正在自动连接信号最强的 ELRS-Helper；也可手动选择后点“连接”。"
                handler.postDelayed(autoConnectRunnable, 1100L)
            }
        }
        updateConnectionUi()
    }

    private fun handleBleStateChanged(state: BleState, detail: String) {
        bleState = state
        bleDetail = detail
        if (state == BleState.SCANNING) {
            autoConnectEntry = null
            autoConnectArmed = false
            autoConnectConsidered = false
            handler.removeCallbacks(autoConnectRunnable)
        }
        when (state) {
            BleState.RETRY_WAIT -> tvConnMessage.text = "连接中断，正在自动重连…（固件会在断开后自动退出配置模式；RC 转发不受影响）"
            BleState.CONNECTING, BleState.DISCOVERING, BleState.CONFIGURING -> tvConnMessage.text = detail
            BleState.BLUETOOTH_OFF -> tvConnMessage.text = "蓝牙未开启：点击“扫描”并允许开启蓝牙。"
            BleState.UNAVAILABLE -> tvConnMessage.text = "此设备不支持低功耗蓝牙（BLE）。"
            BleState.IDLE -> if (detail == "扫描已停止" && scanEntries.isEmpty()) {
                tvConnMessage.text = "未发现 ELRS-Helper。请确认模块已上电并靠近手机后重试。"
            }
            else -> {}
        }
        setKeepScreenOn(state == BleState.READY)
        updateConnectionUi()
    }

    private fun handleServiceReady(mtu: Int) {
        val autoAuth = pendingReconnectAuth
        pendingReconnectAuth = false
        resetProtocolSession()
        effectiveMtu = mtu
        engine.setBleConnected(now(), true)
        tvConnMessage.text = "已连接，通知已启用（MTU $mtu）。${if (autoAuth) "正在自动认证…" else "认证后可进入配置模式并读取参数。"}"
        updateConnectionUi()
        sendPing(autoAuth)
    }

    private fun handleLinkDown(reason: String, willRetry: Boolean) {
        val wasConfig = currentMode == 1
        if (!willRetry) pendingReconnectAuth = false
        // Drop in-flight/queued requests from the dead link immediately so their
        // late timeouts/send failures cannot surface on the next connection.
        controller.onDisconnected()
        resetProtocolSession()
        engine.setBleConnected(now(), false)
        voice.stopAll()
        vibration.stopAll()
        cancelAutoConnect()
        val configNote = if (wasConfig) "固件已自动退出配置模式。" else ""
        tvConnMessage.text = when {
            willRetry -> "连接中断（$reason），正在自动重连…$configNote"
            reason == "已断开连接" -> "已断开连接。$configNote 点击“扫描”重新连接。"
            else -> "连接已断开：$reason。$configNote 点击“扫描”或“认证 / 重连”重试。"
        }
        updateConnectionUi()
        updateConfigUi()
        updateParamsStatusUi()
    }

    private fun setKeepScreenOn(on: Boolean) {
        if (on) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
    }

    // =============================================================================================
    // BleClient.Listener
    // =============================================================================================

    override fun onBleStateChanged(state: BleState, detail: String) {
        if (destroyed) return
        handleBleStateChanged(state, detail)
    }

    override fun onScanResults(entries: List<ScanEntry>, scanning: Boolean) {
        if (destroyed) return
        // BleClient's `scanning` flag is true only while a scan is active.
        updateScanResults(entries, scanning || bleState == BleState.SCANNING)
    }

    override fun onServiceReady(mtu: Int) {
        if (destroyed) return
        handleServiceReady(mtu)
    }

    override fun onDisconnected(reason: String, willRetry: Boolean) {
        if (destroyed) return
        handleLinkDown(reason, willRetry)
    }

    override fun onResponseFrame(frame: ByteArray) {
        if (destroyed) return
        controller.onResponseFrame(frame)
    }

    override fun onTelemetryFrame(frame: ByteArray) {
        if (destroyed) return
        handleTelemetryFrame(frame)
    }

    // =============================================================================================
    // Protocol session / polling
    // =============================================================================================

    private fun resetProtocolSession() {
        cancelPoll()
        cancelPendingRefetch()
        invalidateFetch()
        resetUidState()
        modelIdOverride = null
        authenticated = false
        authInFlight = false
        lastAuthError = null
        pong = null
        lastStatus = null
        currentMode = 0
        paramCount = 0
        paramsLoadedFlag = false
        deviceId = ProtocolConstants.DEFAULT_DEVICE_ID
        paramsRevision = -1L
        loadedRevision = -1L
        awaitingParamsLoaded = false
        fastPollUntil = 0L
        statusFailures = 0
        effectiveMtu = ProtocolConstants.DEFAULT_MTU
        chunkNegotiated = false
        chunkNegotiateRetryCount = 0
        chunkNegotiateToken++
        controller.chunkDataMax = ProtocolConstants.CHUNK_MAX_DATA
        configOverride = null
        configOverrideIsError = false
        paramsState = ParamsState.NOT_LOADED
        paramsError = null
        lastLoadFailureAt = 0L
        reloadRequested = false
        paramOverrideText = null
        paramOverrideIsError = false
        descriptors.clear()
        rowHolders.clear()
        paramsContainer.removeAllViews()
        resetTelemetryUi()
        resetFcFetchRuntime()
        updateConnectionUi()
        updateConfigUi()
        updateParamsStatusUi()
    }

    private fun cancelPoll() {
        handler.removeCallbacks(pollRunnable)
        polling = false
    }

    private fun schedulePoll(delayMs: Long) {
        if (destroyed || bleState != BleState.READY) return
        handler.removeCallbacks(pollRunnable)
        handler.postDelayed(pollRunnable, delayMs)
        polling = true
    }

    private fun pollTick() {
        if (destroyed || bleState != BleState.READY) return
        if (controller.isBusy) {
            schedulePoll(120L)
            return
        }
        controller.request(Opcodes.GET_STATUS, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            if (outcome is RequestOutcome.Success) {
                val status = StatusCodec.decode(outcome.payload)
                if (status != null) {
                    statusFailures = 0
                    handleStatus(status)
                } else {
                    statusFailures++
                }
            } else if (outcome is RequestOutcome.Failure) {
                statusFailures++
                if (statusFailures >= 2) {
                    tvConnMessage.text = "设备响应超时（GET_STATUS：${failureText(outcome.reason)}），继续重试…"
                }
            }
            val wait = if (now() < fastPollUntil) FAST_POLL_MS else 2000L
            schedulePoll(wait)
        }
    }

    private fun sendPing(startAuth: Boolean) {
        controller.request(Opcodes.PING, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            if (outcome is RequestOutcome.Success) {
                val decoded = PongCodec.decode(outcome.payload)
                if (decoded != null) {
                    pong = decoded
                    if (lastStatus == null) {
                        currentMode = decoded.mode
                        engine.setConfigMode(now(), decoded.mode == 1)
                    }
                    updateConnectionInfoUi()
                    updateConfigUi()
                    maybeNegotiateLargeChunks(decoded)
                }
            }
            schedulePoll(300L)
            if (startAuth) authenticate()
        }
    }

    /**
     * Ask a capable firmware to use larger BLE chunks (up to min(128, MTU - 7)
     * data bytes) for responses and telemetry. The optional one-byte PING
     * payload is ignored by older firmware, and only sent after the PONG
     * capability bit proves support. The session falls back to 16-byte chunks
     * on any failure or when the negotiated MTU is too small.
     */
    private fun maybeNegotiateLargeChunks(decoded: Pong) {
        if (chunkNegotiated || !decoded.supportsLargeChunks) return
        val desired = (effectiveMtu - 7).coerceAtMost(ProtocolConstants.CHUNK_MAX_DATA_LARGE)
        if (desired <= ProtocolConstants.CHUNK_MAX_DATA) return
        chunkNegotiated = true
        val token = ++chunkNegotiateToken
        fun failed() {
            chunkNegotiated = false
            if (destroyed || bleState != BleState.READY || token != chunkNegotiateToken) return
            if (chunkNegotiateRetryCount >= 1) return
            chunkNegotiateRetryCount++
            handler.postDelayed({
                if (destroyed || bleState != BleState.READY || token != chunkNegotiateToken ||
                    chunkNegotiated
                ) return@postDelayed
                pong?.takeIf { it.supportsLargeChunks }?.let { maybeNegotiateLargeChunks(it) }
            }, 1_000L)
        }
        controller.request(Opcodes.PING, byteArrayOf(desired.toByte())) { outcome ->
            if (destroyed || bleState != BleState.READY || token != chunkNegotiateToken) return@request
            if (outcome is RequestOutcome.Success) {
                val negotiated = PongCodec.decode(outcome.payload)
                if (negotiated != null) {
                    pong = negotiated
                    controller.chunkDataMax = desired
                    updateConnectionInfoUi()
                    return@request
                }
            }
            failed()
        }
    }

    private fun handleStatus(status: StatusInfo) {
        val prevMode = currentMode
        lastStatus = status
        currentMode = status.mode
        engine.setConfigMode(now(), status.isConfigMode)
        if (status.isConfigMode && fcFetching) {
            abortFcFetch("已进入配置模式，FC 功能读取已取消。")
        }
        paramCount = status.paramCount.coerceIn(0, MAX_PARAMS)
        deviceId = status.deviceId
        paramsRevision = status.paramsRevision
        paramsLoadedFlag = status.paramsLoaded
        if (configOverride != null && !configOverrideIsError) configOverride = null

        if (status.isConfigMode) {
            if (status.paramsLoaded) {
                awaitingParamsLoaded = false
                fastPollUntil = 0L
                if (authenticated && !fetchingParams) {
                    when (paramsState) {
                        ParamsState.NOT_LOADED -> startFetchParams()
                        ParamsState.ERROR -> if (now() - lastLoadFailureAt >= PARAM_RETRY_DELAY_MS) startFetchParams()
                        ParamsState.LOADED -> if (paramsRevision != loadedRevision) scheduleDebouncedRefetch()
                        ParamsState.LOADING -> {}
                    }
                }
            } else {
                if (!awaitingParamsLoaded) {
                    awaitingParamsLoaded = true
                    fastPollUntil = maxOf(fastPollUntil, now() + 15_000L)
                }
                if (paramsState == ParamsState.LOADED || paramsState == ParamsState.LOADING) {
                    invalidateFetch()
                    clearParamRows()
                    resetUidState()
                    modelIdOverride = null
                    paramsState = ParamsState.NOT_LOADED
                    loadedRevision = -1L
                    paramsError = null
                }
            }
        } else {
            awaitingParamsLoaded = false
            if (prevMode == 1 || paramsState != ParamsState.NOT_LOADED || descriptors.isNotEmpty()) {
                invalidateFetch()
                cancelPendingRefetch()
                clearParamRows()
                paramsState = ParamsState.NOT_LOADED
                loadedRevision = -1L
                paramsError = null
                reloadRequested = false
                fastPollUntil = 0L
                resetUidState()
                modelIdOverride = null
                if (prevMode == 1) {
                    if (configOverride == null || !configOverrideIsError) {
                        configOverride = "配置模式已结束；RC 转发保持正常。"
                        configOverrideIsError = false
                    }
                    if (authenticated) toast("配置模式已自动退出（超时或设备端操作）")
                }
            }
        }

        // STATUS flags bit0 (module connected) also feeds module_lost detection.
        handleAlerts(engine.feedStatus(now(), status))
        updateConnectionInfoUi()
        updateConfigUi()
        updateParamsStatusUi()
    }

    // =============================================================================================
    // AUTH / config mode
    // =============================================================================================

    private fun authenticate(retried: Boolean = false) {
        if (destroyed || bleState != BleState.READY) return
        if (authInFlight) return
        val pin = etPin.text.toString().trim().toLongOrNull()
        if (pin == null || pin < 0 || pin > 0xFFFFFFFFL) {
            etPin.error = "PIN 格式无效"
            toast("请输入有效的数字 PIN")
            return
        }
        etPin.error = null
        authInFlight = true
        controller.request(Opcodes.AUTH, RequestPayloads.auth(pin)) { outcome ->
            authInFlight = false
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val status = StatusByteCodec.auth(outcome.payload)) {
                    AuthStatus.OK -> {
                        authenticated = true
                        lastAuthError = null
                        tvConnMessage.text = "认证成功。可以进入配置模式并读取参数。"
                        updateConnectionInfoUi()
                        updateConfigUi()
                        schedulePoll(50L)
                    }
                    AuthStatus.BAD_PIN -> {
                        authenticated = false
                        lastAuthError = "PIN 错误"
                        tvConnMessage.text = "认证失败：PIN 错误，请重试（连续失败 5 次将锁定到断开连接）。"
                        updateConnectionInfoUi()
                        updateConfigUi()
                        toast("PIN 错误")
                    }
                    AuthStatus.LOCKED -> {
                        authenticated = false
                        lastAuthError = "已锁定"
                        tvConnMessage.text = "认证已锁定：失败次数过多，请断开并重新连接设备。"
                        updateConnectionInfoUi()
                        updateConfigUi()
                        toast("认证已锁定，请断开重连")
                    }
                    null -> {
                        lastAuthError = "响应格式错误"
                        tvConnMessage.text = "认证失败：AUTH_RESP 格式错误。"
                        updateConnectionInfoUi()
                        updateConfigUi()
                    }
                }
                is RequestOutcome.Failure -> {
                    if (!retried && outcome.reason != RequestOutcome.FailureReason.DISCONNECTED) {
                        // AUTH is idempotent for the firmware; retry once when the
                        // reply was lost/delayed so a transient BLE hiccup does not
                        // look like a failed PIN.
                        authenticate(retried = true)
                    } else {
                        tvConnMessage.text = "认证失败：${failureText(outcome.reason)}"
                        toast("认证失败：${failureText(outcome.reason)}")
                    }
                }
            }
        }
    }

    private fun setConfigOverride(text: String?, isError: Boolean = false) {
        configOverride = text
        configOverrideIsError = isError
        updateConfigUi()
    }

    private fun readyForConfigAction(): Boolean {
        if (bleState != BleState.READY) {
            toast("请先连接设备")
            return false
        }
        if (!authenticated) {
            toast("请先完成 PIN 认证")
            updateConfigUi()
            return false
        }
        return true
    }

    private fun confirmEnterConfig() {
        if (!readyForConfigAction()) return
        if (currentMode == 1) {
            toast("已处于配置模式")
            return
        }
        AlertDialog.Builder(this)
            .setTitle("进入配置模式")
            .setMessage("进入配置模式后 RC 转发保持正常，遥控链路不会中断；参数读写会在转发空隙中完成。\n\n确认进入配置模式？")
            .setPositiveButton("确认进入") { _, _ -> sendEnterConfig() }
            .setNegativeButton("取消", null)
            .show()
    }

    private fun sendEnterConfig() {
        if (!readyForConfigAction()) return
        cancelDebouncedRefetch()
        setConfigOverride("正在请求进入配置模式…")
        controller.request(Opcodes.ENTER_CONFIG, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val status = StatusByteCodec.enterConfig(outcome.payload)) {
                    EnterConfigStatus.OK -> {
                        currentMode = 1
                        engine.setConfigMode(now(), true)
                        awaitingParamsLoaded = true
                        fastPollUntil = now() + 15_000L
                        reloadRequested = false
                        paramsState = ParamsState.NOT_LOADED
                        lastLoadFailureAt = 0L
                        setConfigOverride("已进入配置模式：RC 转发保持正常，正在等待固件加载参数树（params_loaded）…")
                        updateParamsStatusUi()
                        updateConnectionInfoUi()
                        resetUidState()
                        modelIdOverride = null
                        voice.play(VoiceClip.CONFIG_ENTER)
                        schedulePoll(80L)
                    }
                    EnterConfigStatus.AUTH_REQUIRED -> setConfigOverride("进入配置模式失败：需要先认证（AUTH_REQUIRED）", true)
                    EnterConfigStatus.BUSY -> setConfigOverride("进入配置模式失败：物理界面正在使用设置模式（BUSY），请先退出设备端设置", true)
                    EnterConfigStatus.NO_MODULE -> setConfigOverride("进入配置模式失败：模块未连接（NO_MODULE）", true)
                    EnterConfigStatus.FAILED -> setConfigOverride("进入配置模式失败：固件返回 FAILED", true)
                    null -> setConfigOverride("进入配置模式失败：响应格式错误", true)
                }
                is RequestOutcome.Failure -> setConfigOverride("进入配置模式失败：${failureText(outcome.reason)}", true)
            }
        }
    }

    private fun confirmExitConfig() {
        if (!readyForConfigAction()) return
        if (currentMode != 1) {
            toast("当前不在配置模式")
            return
        }
        AlertDialog.Builder(this)
            .setTitle("退出配置模式")
            .setMessage("退出配置模式后参数列表会被清空，尚未确认的写入可能不会保留；RC 转发始终正常。\n\n确认退出配置模式？")
            .setPositiveButton("确认退出") { _, _ -> sendExitConfig() }
            .setNegativeButton("取消", null)
            .show()
    }

    private fun sendExitConfig() {
        if (!readyForConfigAction()) return
        cancelDebouncedRefetch()
        setConfigOverride("正在请求退出配置模式…")
        controller.request(Opcodes.EXIT_CONFIG, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val status = StatusByteCodec.exitConfig(outcome.payload)) {
                    ExitConfigStatus.OK -> {
                        voice.play(VoiceClip.CONFIG_EXIT)
                        invalidateFetch()
                        clearParamRows()
                        resetUidState()
                        modelIdOverride = null
                        paramsLoadedFlag = false
                        currentMode = 0
                        engine.setConfigMode(now(), false)
                        awaitingParamsLoaded = false
                        fastPollUntil = 0L
                        reloadRequested = false
                        paramsState = ParamsState.NOT_LOADED
                        loadedRevision = -1L
                        paramsError = null
                        lastLoadFailureAt = 0L
                        paramOverrideText = null
                        paramOverrideIsError = false
                        setConfigOverride("已退出配置模式；RC 转发保持正常。")
                        updateParamsStatusUi()
                        updateConfigUi()
                        updateConnectionInfoUi()
                        schedulePoll(300L)
                    }
                    ExitConfigStatus.AUTH_REQUIRED -> setConfigOverride("退出配置模式失败：需要先认证（AUTH_REQUIRED）", true)
                    ExitConfigStatus.NOT_OWNER -> setConfigOverride("退出配置模式失败：当前配置模式不由本机控制（NOT_OWNER）", true)
                    ExitConfigStatus.FAILED -> setConfigOverride("退出配置模式失败：固件返回 FAILED", true)
                    null -> setConfigOverride("退出配置模式失败：响应格式错误", true)
                }
                is RequestOutcome.Failure -> setConfigOverride("退出配置模式失败：${failureText(outcome.reason)}", true)
            }
        }
    }

    // =============================================================================================
    // Parameter fetching / reload
    // =============================================================================================

    private fun invalidateFetch() {
        fetchToken++
        fetchingParams = false
        fetchInFlight.clear()
        fetchRetryPending.clear()
    }

    private fun clearParamRows() {
        cancelUidPolling()
        descriptors.clear()
        rowHolders.clear()
        paramsContainer.removeAllViews()
    }

    private fun cancelPendingRefetch() {
        refetchRunnable?.let { handler.removeCallbacks(it) }
        refetchRunnable = null
    }

    private fun cancelDebouncedRefetch() = cancelPendingRefetch()

    private fun scheduleDebouncedRefetch() {
        refetchRunnable?.let { handler.removeCallbacks(it) }
        val runnable = Runnable {
            refetchRunnable = null
            if (destroyed || bleState != BleState.READY) return@Runnable
            if (authenticated && currentMode == 1 && paramsLoadedFlag && paramsState == ParamsState.LOADED && paramsRevision != loadedRevision) {
                startFetchParams()
            }
        }
        refetchRunnable = runnable
        handler.postDelayed(runnable, 450L)
    }

    private fun startFetchParams() {
        if (destroyed || bleState != BleState.READY || !authenticated || currentMode != 1 || !paramsLoadedFlag || fetchingParams) return
        cancelPendingRefetch()
        fetchingParams = true
        fetchToken++
        fetchCount = (paramCount - 1).coerceIn(0, MAX_PARAMS - 1)
        fetchEndField = fetchCount
        fetchDeviceId = deviceId
        fetchNextField = 1 // field 0 is the ELRS root folder; real fields are 1..paramCount-1
        fetchDoneCount = 0
        fetchInFlight.clear()
        fetchRetryCounts.clear()
        fetchRetryPending.clear()
        fetchCollected = TreeMap()
        reloadRequested = false
        paramsState = ParamsState.LOADING
        paramsError = null
        paramOverrideText = null
        paramOverrideIsError = false
        clearParamRows()
        if (fetchEndField < fetchNextField) {
            completeFetchSuccess(fetchToken)
            return
        }
        updateParamsStatusUi()
        pumpFetchParams(fetchToken)
    }

    /**
     * Keep up to [PARAM_FETCH_WINDOW] GET_PARAM requests in flight so BLE
     * round-trips overlap while descriptors are transferred. Responses are
     * matched by their request seq; failed fields are retried independently.
     */
    private fun pumpFetchParams(token: Int) {
        if (destroyed || token != fetchToken || bleState != BleState.READY) return
        while (fetchInFlight.size < PARAM_FETCH_WINDOW && fetchNextField <= fetchEndField) {
            val fieldId = fetchNextField
            fetchNextField++
            fetchInFlight.add(fieldId)
            requestParamField(token, fieldId)
        }
        updateParamsStatusUi()
        if (fetchNextField > fetchEndField && fetchInFlight.isEmpty() && fetchRetryPending.isEmpty()) {
            completeFetchSuccess(token)
        }
    }

    private fun requestParamField(token: Int, fieldId: Int) {
        controller.request(Opcodes.GET_PARAM, ParamCodec.getParamPayload(fetchDeviceId, fieldId)) { outcome ->
            if (destroyed || token != fetchToken || bleState != BleState.READY) return@request
            if (!fetchInFlight.remove(fieldId)) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val response = ParamResponseCodec.parse(outcome.payload)) {
                    is ParamResponse.Ok -> {
                        if (response.descriptor.fieldId != fieldId) {
                            retryFetchField(token, fieldId, "字段编号不匹配")
                            return@request
                        }
                        fetchCollected[fieldId] = response.descriptor
                        fetchRetryCounts.remove(fieldId)
                        fetchDoneCount++
                        if (fetchRetryPending.isEmpty()) {
                            paramOverrideText = null
                            paramOverrideIsError = false
                        }
                        pumpFetchParams(token)
                    }
                    is ParamResponse.Error -> {
                        if (response.status == ParamStatus.NOT_FOUND.code) {
                            // Skip a single missing field; keep reading the rest of the tree.
                            fetchRetryCounts.remove(fieldId)
                            fetchDoneCount++
                            if (fetchRetryPending.isEmpty()) {
                                paramOverrideText = null
                                paramOverrideIsError = false
                            }
                            pumpFetchParams(token)
                        } else if (isRetryableParamError(response.status)) {
                            retryFetchField(token, fieldId, paramErrorText(response.status))
                        } else {
                            failFetch(token, "读取字段 $fieldId 失败：${paramErrorText(response.status)}")
                        }
                    }
                    null -> retryFetchField(token, fieldId, "描述符格式错误")
                }
                is RequestOutcome.Failure -> {
                    if (outcome.reason == RequestOutcome.FailureReason.TIMEOUT ||
                        outcome.reason == RequestOutcome.FailureReason.SEND_FAILED
                    ) {
                        retryFetchField(token, fieldId, failureText(outcome.reason))
                    } else {
                        failFetch(token, "读取字段 $fieldId 失败：${failureText(outcome.reason)}")
                    }
                }
            }
        }
    }

    private fun isRetryableParamError(statusCode: Int): Boolean =
        statusCode != ParamStatus.NOT_FOUND.code && statusCode != ParamStatus.AUTH_REQUIRED.code &&
            statusCode != ParamStatus.NOT_CONFIG.code

    /** Transient BLE/loader failure: retry the same field before aborting the whole tree. */
    private fun retryFetchField(token: Int, fieldId: Int, reason: String) {
        if (token != fetchToken) return
        val attempts = fetchRetryCounts[fieldId] ?: 0
        if (attempts >= MAX_FIELD_RETRIES) {
            failFetch(token, "读取字段 $fieldId 失败（已重试 $MAX_FIELD_RETRIES 次）：$reason")
            return
        }
        val nextAttempt = attempts + 1
        fetchRetryCounts[fieldId] = nextAttempt
        fetchRetryPending.add(fieldId)
        setParamOverride("读取字段 $fieldId 重试 $nextAttempt/$MAX_FIELD_RETRIES：$reason", false)
        // Keep filling the remaining pipeline slots while this field waits.
        pumpFetchParams(token)
        handler.postDelayed({
            if (destroyed || token != fetchToken || bleState != BleState.READY) return@postDelayed
            if (!authenticated || currentMode != 1) return@postDelayed
            if (!fetchRetryPending.remove(fieldId)) return@postDelayed
            fetchInFlight.add(fieldId)
            requestParamField(token, fieldId)
            pumpFetchParams(token)
        }, PARAM_FIELD_RETRY_DELAY_MS)
    }

    private fun completeFetchSuccess(token: Int) {
        if (token != fetchToken) return
        fetchingParams = false
        fetchInFlight.clear()
        fetchRetryPending.clear()
        descriptors.clear()
        for ((id, d) in fetchCollected) {
            if (id in 1 until paramCount) descriptors[id] = d
        }
        paramsState = ParamsState.LOADED
        paramsError = null
        lastLoadFailureAt = 0L
        loadedRevision = paramsRevision
        modelIdOverride = null
        paramOverrideText = null
        paramOverrideIsError = false
        rebuildParamList()
        maybeStartUidPolling()
        updateConfigUi()
        updateParamsStatusUi()
    }

    private fun failFetch(token: Int, message: String) {
        if (token != fetchToken) return
        fetchingParams = false
        fetchInFlight.clear()
        fetchRetryPending.clear()
        paramsState = ParamsState.ERROR
        paramsError = message
        lastLoadFailureAt = now()
        paramOverrideText = null
        paramOverrideIsError = false
        updateConfigUi()
        updateParamsStatusUi()
    }

    private fun reloadParams() {
        if (bleState != BleState.READY) {
            toast("请先连接设备")
            return
        }
        if (!authenticated) {
            setParamOverride("重载失败：需要先认证（AUTH_REQUIRED）", true)
            toast("请先完成 PIN 认证")
            return
        }
        if (currentMode != 1) {
            setParamOverride("重载失败：未进入配置模式（NOT_CONFIG）", true)
            toast("请先进入配置模式")
            return
        }
        cancelPendingRefetch()
        invalidateFetch()
        setParamOverride("正在请求固件重载参数树…", false)
        controller.request(Opcodes.RELOAD_PARAMS, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val status = StatusByteCodec.reload(outcome.payload)) {
                    ReloadStatus.OK -> {
                        clearParamRows()
                        paramsState = ParamsState.NOT_LOADED
                        paramsError = null
                        loadedRevision = -1L
                        lastLoadFailureAt = 0L
                        reloadRequested = true
                        awaitingParamsLoaded = true
                        fastPollUntil = now() + 12_000L
                        paramOverrideText = null
                        paramOverrideIsError = false
                        updateParamsStatusUi()
                        schedulePoll(300L)
                    }
                    ReloadStatus.AUTH_REQUIRED -> setParamOverride("重载失败：需要先认证（AUTH_REQUIRED）", true)
                    ReloadStatus.NOT_CONFIG -> setParamOverride("重载失败：未进入配置模式（NOT_CONFIG）", true)
                    ReloadStatus.FAILED -> setParamOverride("重载失败：固件返回 FAILED", true)
                    null -> setParamOverride("重载失败：响应格式错误", true)
                }
                is RequestOutcome.Failure -> setParamOverride("重载失败：${failureText(outcome.reason)}", true)
            }
        }
    }

    // =============================================================================================
    // Parameter writes / refresh
    // =============================================================================================

    private fun setParamOverride(text: String?, isError: Boolean) {
        paramOverrideText = text
        paramOverrideIsError = isError
        updateParamsStatusUi()
    }

    private fun writeParam(
        d: ParamDescriptor,
        valueBytes: ByteArray,
        label: String,
        onFailure: (() -> Unit)? = null
    ) {
        if (bleState != BleState.READY) {
            setParamOverride("写入「${d.name}」失败：设备未连接", true)
            toast("设备未连接")
            onFailure?.invoke()
            return
        }
        if (!authenticated) {
            setParamOverride("写入「${d.name}」失败：需要先认证（AUTH_REQUIRED）", true)
            toast("请先完成 PIN 认证")
            onFailure?.invoke()
            return
        }
        if (currentMode != 1) {
            setParamOverride("写入「${d.name}」失败：未进入配置模式（NOT_CONFIG）", true)
            toast("请先进入配置模式")
            onFailure?.invoke()
            return
        }
        if (paramsState != ParamsState.LOADED || !paramsLoadedFlag) {
            setParamOverride("写入「${d.name}」失败：参数尚未加载完成（NOT_LOADED）", true)
            toast("参数尚未加载完成")
            onFailure?.invoke()
            return
        }
        val payload = try {
            ParamCodec.writeParamPayload(deviceId, d.fieldId, valueBytes)
        } catch (e: IllegalArgumentException) {
            setParamOverride("写入「${d.name}」失败：${e.message ?: "参数值无效"}", true)
            onFailure?.invoke()
            return
        }
        setParamOverride("正在写入「${d.name}」($label)…", false)
        controller.request(Opcodes.WRITE_PARAM, payload) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val status = StatusByteCodec.write(outcome.payload)) {
                    WriteStatus.QUEUED -> {
                        setParamOverride("已排队写入「${d.name}」($label)，等待模块确认后自动回读…", false)
                        scheduleFieldRefresh(d.fieldId, 350L)
                        scheduleFieldRefresh(d.fieldId, 1500L)
                    }
                    WriteStatus.AUTH_REQUIRED -> { setParamOverride("写入「${d.name}」失败：需要先认证（AUTH_REQUIRED）", true); onFailure?.invoke() }
                    WriteStatus.NOT_CONFIG -> { setParamOverride("写入「${d.name}」失败：未进入配置模式（NOT_CONFIG）", true); onFailure?.invoke() }
                    WriteStatus.NOT_LOADED -> { setParamOverride("写入「${d.name}」失败：参数尚未加载完成（NOT_LOADED）", true); onFailure?.invoke() }
                    WriteStatus.NOT_FOUND -> { setParamOverride("写入「${d.name}」失败：字段不存在（NOT_FOUND）", true); onFailure?.invoke() }
                    WriteStatus.BAD_VALUE -> { setParamOverride("写入「${d.name}」失败：值无效或超出范围（BAD_VALUE）", true); toast("值无效或超出范围"); onFailure?.invoke() }
                    WriteStatus.TX_QUEUE_FULL -> { setParamOverride("写入「${d.name}」失败：固件发送队列已满（TX_QUEUE_FULL），请稍后重试", true); toast("发送队列已满，请稍后重试"); onFailure?.invoke() }
                    WriteStatus.BAD_ARGS -> { setParamOverride("写入「${d.name}」失败：参数错误（BAD_ARGS）", true); onFailure?.invoke() }
                    null -> { setParamOverride("写入「${d.name}」失败：响应格式错误", true); onFailure?.invoke() }
                }
                is RequestOutcome.Failure -> {
                    setParamOverride("写入「${d.name}」失败：${failureText(outcome.reason)}", true)
                    toast("写入失败：${failureText(outcome.reason)}")
                    onFailure?.invoke()
                }
            }
        }
    }

    private fun scheduleFieldRefresh(fieldId: Int, delayMs: Long) {
        handler.postDelayed({
            if (destroyed || bleState != BleState.READY) return@postDelayed
            if (authenticated && currentMode == 1 && paramsLoadedFlag && paramsState == ParamsState.LOADED) {
                refreshField(fieldId)
            }
        }, delayMs)
    }

    private fun refreshField(fieldId: Int) {
        controller.request(Opcodes.GET_PARAM, ParamCodec.getParamPayload(deviceId, fieldId)) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            if (!authenticated || currentMode != 1) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val response = ParamResponseCodec.parse(outcome.payload)) {
                    is ParamResponse.Ok -> applyUpdatedDescriptor(response.descriptor)
                    is ParamResponse.Error -> {
                        if (paramsState == ParamsState.LOADED && paramsLoadedFlag &&
                            response.status != ParamStatus.NOT_LOADED.code && response.status != ParamStatus.NOT_CONFIG.code
                        ) {
                            setParamOverride("回读字段 $fieldId 失败：${paramErrorText(response.status)}", true)
                        }
                    }
                    null -> {}
                }
                is RequestOutcome.Failure -> {}
            }
        }
    }

    private fun applyUpdatedDescriptor(newDescriptor: ParamDescriptor) {
        val old = descriptors[newDescriptor.fieldId] ?: return
        descriptors[newDescriptor.fieldId] = newDescriptor
        val holder = rowHolders[newDescriptor.fieldId]
        val needsRebuild = holder == null ||
            old.type != newDescriptor.type ||
            old.hidden != newDescriptor.hidden ||
            old.name != newDescriptor.name ||
            old.selectOptions() != newDescriptor.selectOptions() ||
            (old.type == ParamType.SELECT && newDescriptor.type == ParamType.SELECT &&
                selectDisplayOptions(old) != selectDisplayOptions(newDescriptor)) ||
            old.stringMaxLen != newDescriptor.stringMaxLen ||
            old.decimals != newDescriptor.decimals ||
            old.unit != newDescriptor.unit ||
            (old.type == ParamType.INFO && old.text != newDescriptor.text) ||
            (old.type != ParamType.FLOAT && old.type != ParamType.STRING && old.type != ParamType.SELECT &&
                old.type != ParamType.COMMAND && (old.min != newDescriptor.min || old.max != newDescriptor.max)) ||
            (old.type == ParamType.FLOAT && (old.floatMin != newDescriptor.floatMin || old.floatMax != newDescriptor.floatMax))
        if (needsRebuild) {
            // Also handles a hidden row becoming visible again (holder == null).
            rebuildParamList()
        } else if (holder != null) {
            holder.descriptor = newDescriptor
            updateRowValue(holder)
        }
    }

    // =============================================================================================
    // Parameter tree / dynamic rows
    // =============================================================================================

    private fun isModelMatchDescriptor(d: ParamDescriptor): Boolean =
        d.name.trim().equals("Model Match", ignoreCase = true)

    private fun isBindDescriptor(d: ParamDescriptor): Boolean =
        d.name.trim().equals("Bind", ignoreCase = true)

    private fun hasHiddenAncestor(id: Int): Boolean {
        var parent = descriptors[id]?.parentId ?: return false
        var guard = 0
        while (parent != 0 && parent != id && guard++ < 32) {
            val p = descriptors[parent] ?: break
            if (p.hidden) return true
            parent = p.parentId
        }
        return false
    }

    private fun parseModelIdValue(modelMatch: ParamDescriptor): Int? {
        val match = Regex("""\(ID:\s*(\d+)\)""", RegexOption.IGNORE_CASE).find(modelMatch.unit)
            ?: return null
        return match.groupValues.getOrNull(1)?.toIntOrNull()?.takeIf { it in 0..63 }
    }

    private fun parseModelIdText(modelMatch: ParamDescriptor): String {
        val value = parseModelIdValue(modelMatch) ?: return "—"
        return "ID: $value"
    }

    private fun currentModelIdText(): String =
        modelIdOverride?.let { "ID: $it" }
            ?: descriptors.values.firstOrNull { isModelMatchDescriptor(it) }?.let { parseModelIdText(it) }
            ?: "—"

    private fun modelIdDescriptor(modelMatch: ParamDescriptor): ParamDescriptor =
        modelMatch.copy(
            fieldId = SYNTH_MODEL_ID_FIELD,
            parentId = 0,
            typeCode = ParamType.INFO.code,
            type = ParamType.INFO,
            hidden = false,
            value = 0,
            name = "Model ID",
            unit = "",
            text = modelIdOverride?.let { "ID: $it" } ?: parseModelIdText(modelMatch)
        )

    private fun bindPhraseDescriptor(bind: ParamDescriptor): ParamDescriptor =
        bind.copy(
            fieldId = SYNTH_BIND_PHRASE_FIELD,
            parentId = 0,
            typeCode = ParamType.STRING.code,
            type = ParamType.STRING,
            hidden = false,
            value = 0,
            name = "Binding Phrase",
            unit = "",
            text = bindPhraseLast
        )

    private fun computeOrderedParams(): List<Pair<ParamDescriptor, Int>> {
        // Hidden fields (and everything inside a hidden folder) stay out of the list;
        // they are rebuilt automatically when a later refresh reports them visible.
        val visible = LinkedHashMap<Int, ParamDescriptor>()
        for ((id, d) in descriptors) {
            if (d.hidden || d.name.isEmpty() || hasHiddenAncestor(id)) continue
            visible[id] = d
        }
        val children = HashMap<Int, MutableList<Int>>()
        val roots = ArrayList<Int>()
        for ((id, d) in visible) {
            val parent = d.parentId
            if (parent == 0 || parent == id || !visible.containsKey(parent)) {
                roots.add(id)
            } else {
                children.getOrPut(parent) { ArrayList() }.add(id)
            }
        }
        val ordered = ArrayList<Pair<ParamDescriptor, Int>>(visible.size + 2)
        val visited = HashSet<Int>()
        fun dfs(id: Int, depth: Int) {
            if (!visited.add(id)) return
            val d = visible[id] ?: return
            ordered.add(d to depth.coerceAtMost(8))
            children[id]?.forEach { child -> dfs(child, depth + 1) }
        }
        roots.forEach { dfs(it, 0) }
        for (id in visible.keys) if (id !in visited) dfs(id, 0)

        val modelMatch = visible.values.firstOrNull { isModelMatchDescriptor(it) }
        val result = ArrayList<Pair<ParamDescriptor, Int>>(ordered.size + 2)
        if (modelMatch != null) {
            // Model ID is derived from the module's Model Match unit "(ID: NN)";
            // the Model Match switch sits directly below it.
            result.add(modelIdDescriptor(modelMatch) to 0)
            result.add(modelMatch to 0)
        }
        for ((descriptor, depth) in ordered) {
            if (modelMatch != null && descriptor.fieldId == modelMatch.fieldId) continue
            result.add(descriptor to depth)
            if (isBindDescriptor(descriptor)) {
                result.add(bindPhraseDescriptor(descriptor) to depth)
            }
        }
        return result
    }

    private fun rebuildParamList() {
        paramsContainer.removeAllViews()
        rowHolders.clear()
        val ordered = computeOrderedParams()
        for ((descriptor, depth) in ordered) {
            addParamRow(descriptor, depth)
        }
        updateParamsStatusUi()
    }

    private fun modelMatchSwitchIndices(d: ParamDescriptor): Pair<Int, Int> {
        val opts = d.selectOptions()
        val off = opts.indexOfFirst {
            it.trim().equals("Off", ignoreCase = true) || it.trim().equals("Disabled", ignoreCase = true)
        }.let { if (it >= 0) it else 0 }
        val on = opts.indexOfFirst {
            it.trim().equals("On", ignoreCase = true) || it.trim().equals("Enabled", ignoreCase = true)
        }.let { if (it >= 0) it else 1 }
        return off to on
    }

    /**
     * Visible SELECT choices: blank placeholders are dropped, and HT Start
     * Channel loses the EdgeTX option. Returns display labels plus the original
     * wire index for each; a filtered-out current value gets one non-writable
     * placeholder ("-1") so the row can still be changed normally.
     */
    private fun selectDisplayOptions(d: ParamDescriptor): Pair<List<String>, List<Int>> {
        val rawOptions = d.selectOptions()
        val labels = ArrayList<String>()
        val wires = ArrayList<Int>()
        val isHtStart = d.name.trim().equals("HT Start Channel", ignoreCase = true)
        for ((index, rawLabel) in rawOptions.withIndex()) {
            if (rawLabel.isEmpty()) continue
            if (isHtStart && rawLabel.trim().equals("EdgeTX", ignoreCase = true)) continue
            labels.add(rawLabel)
            wires.add(index)
        }
        val current = d.selectIndex()
        if (current !in wires) {
            val rawCurrent = rawOptions.getOrNull(current).orEmpty()
            val label = if (isHtStart && rawCurrent.trim().equals("EdgeTX", ignoreCase = true)) {
                "EdgeTX（不可选）"
            } else {
                "(当前值 #$current)"
            }
            labels.add(0, label)
            wires.add(0, -1)
        }
        if (labels.isEmpty()) {
            labels.add("（无选项）")
            wires.add(0, -1)
        }
        return labels to wires
    }

    private fun addParamRow(d: ParamDescriptor, depth: Int) {
        val isFolder = d.type == ParamType.FOLDER || d.type == ParamType.DEVICE || d.type == ParamType.DEVICE_FOLDER
        val isModelId = d.fieldId == SYNTH_MODEL_ID_FIELD
        val isBindPhrase = d.fieldId == SYNTH_BIND_PHRASE_FIELD
        val isModelMatch = isModelMatchDescriptor(d) && d.type == ParamType.SELECT
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(8 + depth * 12), dp(7), dp(4), dp(7))
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(2) }
            if (isFolder) setBackgroundResource(R.drawable.bg_folder_row)
        }
        val left = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        val title = TextView(this).apply {
            val rawName = if (isModelId) "Model ID" else if (isBindPhrase) "Binding Phrase"
            else d.name.ifEmpty { "（未命名 #${d.fieldId}）" }
            text = if (isFolder) {
                (if (d.type == ParamType.FOLDER) "▾ " else "◆ ") + rawName
            } else rawName
            textSize = if (isFolder) 13f else 14f
            setTextColor(
                when {
                    d.hidden -> getColor(R.color.text_muted)
                    isFolder -> getColor(R.color.accent)
                    d.type == ParamType.INFO || d.type == ParamType.BACK -> getColor(R.color.text_secondary)
                    d.type == ParamType.COMMAND -> getColor(R.color.accent)
                    else -> getColor(R.color.text_primary)
                }
            )
            if (isFolder) {
                setTypeface(typeface, Typeface.BOLD)
                letterSpacing = 0.03f
            }
        }
        left.addView(title)
        // Intentionally no type/option-count/range subtitle: rows show only their label.
        val meta = TextView(this).apply { visibility = View.GONE }
        if (isBindPhrase) {
            // Module UID (ELRS 4.1+) in small text on the line below the title.
            meta.textSize = 11f
            meta.typeface = Typeface.MONOSPACE
            meta.setTextColor(getColor(R.color.text_secondary))
            meta.setPadding(0, dp(2), 0, 0)
            meta.text = uidLineText()
            meta.visibility = View.VISIBLE
            left.addView(meta)
        } else if (d.type == ParamType.INFO && !isModelId) {
            left.addView(TextView(this).apply {
                text = d.text.ifEmpty { "—" }
                textSize = 12f
                setTextColor(if (d.hidden) getColor(R.color.text_muted) else getColor(R.color.text_secondary))
                setLineSpacing(0f, 1.15f)
                setPadding(0, dp(3), 0, 0)
            })
        }
        row.addView(left)

        var valueText: TextView? = null
        var spinner: Spinner? = null
        var adapter: ArrayAdapter<String>? = null
        var actionButton: Button? = null
        var switchView: Switch? = null
        var initialShownIndex = -1
        var optionWireIndices: List<Int> = emptyList()

        if (isModelId) {
            val vt = TextView(this).apply {
                textSize = 13f
                typeface = Typeface.MONOSPACE
                setTextColor(getColor(R.color.accent))
                gravity = Gravity.END
                maxWidth = dp(118)
                maxLines = 1
                ellipsize = TextUtils.TruncateAt.END
                text = d.text
            }
            valueText = vt
            row.addView(vt, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { marginEnd = dp(6) })
            val btn = styledButton("修改", R.style.BtnGhostSmall).apply {
                layoutParams = LinearLayout.LayoutParams(dp(52), dp(36))
            }
            actionButton = btn
            row.addView(btn)
        } else if (isBindPhrase) {
            val btn = styledButton("设置", R.style.BtnGhostSmall).apply {
                layoutParams = LinearLayout.LayoutParams(dp(52), dp(36))
            }
            actionButton = btn
            row.addView(btn)
        } else if (isModelMatch) {
            val (_, onIndex) = modelMatchSwitchIndices(d)
            val sw = Switch(this).apply {
                isChecked = d.selectIndex() == onIndex
                showText = false
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                )
            }
            switchView = sw
            row.addView(sw)
        } else if (d.isEditable) {
            when (d.type) {
                ParamType.SELECT -> {
                    val (options, wires) = selectDisplayOptions(d)
                    optionWireIndices = wires
                    val ad = ArrayAdapter(this, R.layout.item_spinner_selected, android.R.id.text1, options)
                    ad.setDropDownViewResource(R.layout.item_spinner_dropdown)
                    val initialIdx = wires.indexOf(d.selectIndex()).let { if (it >= 0) it else 0 }
                    initialShownIndex = initialIdx
                    val sp = Spinner(this).apply {
                        this.adapter = ad
                        background = getDrawable(R.drawable.bg_input)
                        setPopupBackgroundDrawable(android.graphics.drawable.ColorDrawable(getColor(R.color.bg_card)))
                        layoutParams = LinearLayout.LayoutParams(dp(140), dp(40)).apply { marginStart = dp(6) }
                        setSelection(initialIdx, false)
                    }
                    spinner = sp
                    adapter = ad
                    row.addView(sp)
                }
                ParamType.COMMAND -> {
                    val vt = TextView(this).apply {
                        textSize = 12f
                        typeface = Typeface.MONOSPACE
                        setTextColor(getColor(R.color.text_secondary))
                        text = "状态 ${d.commandStatus()}"
                        maxLines = 2
                        gravity = Gravity.END
                    }
                    valueText = vt
                    row.addView(vt, LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.WRAP_CONTENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT
                    ).apply { marginEnd = dp(6) })
                    val btn = styledButton("执行", R.style.BtnPrimarySmall).apply {
                        layoutParams = LinearLayout.LayoutParams(dp(58), dp(36))
                    }
                    actionButton = btn
                    row.addView(btn)
                }
                else -> {
                    val vt = TextView(this).apply {
                        textSize = 13f
                        typeface = Typeface.MONOSPACE
                        setTextColor(getColor(R.color.accent))
                        gravity = Gravity.END
                        maxWidth = dp(118)
                        maxLines = 2
                        ellipsize = TextUtils.TruncateAt.END
                        text = rowValueText(d)
                    }
                    valueText = vt
                    row.addView(vt, LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.WRAP_CONTENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT
                    ).apply { marginEnd = dp(6) })
                    val btn = styledButton("编辑", R.style.BtnGhostSmall).apply {
                        layoutParams = LinearLayout.LayoutParams(dp(52), dp(36))
                    }
                    actionButton = btn
                    row.addView(btn)
                }
            }
        }

        val holder = ParamRowHolder(
            d, row, title, meta, valueText, spinner, adapter, actionButton, switchView
        )
        holder.spinnerShownIndex = initialShownIndex
        holder.optionWireIndices = optionWireIndices
        rowHolders[d.fieldId] = holder

        spinner?.let { sp ->
            sp.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onNothingSelected(parent: AdapterView<*>?) {}
                override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                    val h = rowHolders[d.fieldId] ?: return
                    if (position == h.spinnerShownIndex) return
                    val cur = h.descriptor
                    val wireIndex = h.optionWireIndices.getOrNull(position) ?: -1
                    if (cur.type != ParamType.SELECT || wireIndex < 0 ||
                        wireIndex !in cur.selectOptions().indices
                    ) {
                        syncSpinnerRow(h)
                        return
                    }
                    h.spinnerShownIndex = position
                    writeParam(cur, ParamCodec.encodeSelect(cur, wireIndex), "选项", onFailure = { syncSpinnerRow(h) })
                }
            }
        }
        switchView?.let { sw ->
            sw.setOnCheckedChangeListener { _, checked ->
                val h = rowHolders[d.fieldId] ?: return@setOnCheckedChangeListener
                if (h.updatingSwitch) return@setOnCheckedChangeListener
                val cur = h.descriptor
                val (offIndex, onIndex) = modelMatchSwitchIndices(cur)
                val wireIndex = if (checked) onIndex else offIndex
                if (cur.type != ParamType.SELECT || wireIndex !in cur.selectOptions().indices) {
                    syncSpinnerRow(h)
                    return@setOnCheckedChangeListener
                }
                writeParam(cur, ParamCodec.encodeSelect(cur, wireIndex), "开关", onFailure = { syncSpinnerRow(h) })
            }
        }
        actionButton?.setOnClickListener {
            val h = rowHolders[d.fieldId] ?: return@setOnClickListener
            val cur = h.descriptor
            when {
                cur.fieldId == SYNTH_MODEL_ID_FIELD -> showModelIdDialog()
                cur.fieldId == SYNTH_BIND_PHRASE_FIELD -> showBindPhraseDialog()
                cur.type == ParamType.COMMAND -> confirmCommand(cur)
                else -> showEditDialog(cur)
            }
        }
        paramsContainer.addView(row)
    }

    private fun syncSpinnerRow(h: ParamRowHolder) {
        val sw = h.switchView
        if (sw != null) {
            val (_, onIndex) = modelMatchSwitchIndices(h.descriptor)
            val checked = h.descriptor.selectIndex() == onIndex
            h.updatingSwitch = true
            sw.isChecked = checked
            h.updatingSwitch = false
            return
        }
        val sp = h.spinner ?: return
        val count = h.adapter?.count ?: 0
        if (count <= 0) return
        val idx = h.optionWireIndices.indexOf(h.descriptor.selectIndex()).let { if (it >= 0) it else 0 }
            .coerceIn(0, count - 1)
        h.spinnerShownIndex = idx
        sp.setSelection(idx, false)
    }

    private fun updateRowValue(holder: ParamRowHolder) {
        val d = holder.descriptor
        holder.title.text = when {
            d.fieldId == SYNTH_MODEL_ID_FIELD -> "Model ID"
            d.fieldId == SYNTH_BIND_PHRASE_FIELD -> "Binding Phrase"
            d.type == ParamType.FOLDER || d.type == ParamType.DEVICE || d.type == ParamType.DEVICE_FOLDER ->
                (if (d.type == ParamType.FOLDER) "▾ " else "◆ ") + d.name.ifEmpty { "（未命名 #${d.fieldId}）" }
            else -> d.name.ifEmpty { "（未命名 #${d.fieldId}）" }
        }
        if (d.fieldId == SYNTH_BIND_PHRASE_FIELD) {
            holder.meta.text = uidLineText()
            holder.meta.visibility = View.VISIBLE
        } else {
            holder.meta.text = ""
            holder.meta.visibility = View.GONE
        }
        holder.valueText?.let { tv ->
            tv.text = when {
                d.fieldId == SYNTH_MODEL_ID_FIELD -> modelIdOverride?.let { "ID: $it" } ?: d.text
                d.type == ParamType.COMMAND -> "状态 ${d.commandStatus()}"
                else -> rowValueText(d)
            }
        }
        val theSwitch = holder.switchView
        if (theSwitch != null) {
            val (_, onIndex) = modelMatchSwitchIndices(d)
            val checked = d.selectIndex() == onIndex
            if (theSwitch.isChecked != checked) {
                holder.updatingSwitch = true
                theSwitch.isChecked = checked
                holder.updatingSwitch = false
            }
            return
        }
        val sp = holder.spinner
        if (sp != null) {
            val count = holder.adapter?.count ?: 0
            if (count > 0) {
                val idx = holder.optionWireIndices.indexOf(d.selectIndex()).let { if (it >= 0) it else 0 }
                    .coerceIn(0, count - 1)
                holder.spinnerShownIndex = idx
                sp.setSelection(idx, false)
            }
        }
    }

    private fun rowValueText(d: ParamDescriptor): String {
        val type = d.type
        return when (type) {
            ParamType.STRING -> d.text.ifEmpty { "（空）" }
            ParamType.SELECT -> d.displayValue()
            ParamType.FLOAT -> {
                val formatted = ParamCodec.formatFloat(d.floatValue, d.decimals)
                if (d.unit.isNotEmpty()) "$formatted ${d.unit}" else formatted
            }
            ParamType.INFO -> d.text
            ParamType.COMMAND -> "状态 ${d.commandStatus()}"
            null, ParamType.UINT64, ParamType.INT64 -> d.displayValue()
            else -> {
                val base = d.displayValue()
                if (d.unit.isNotEmpty()) "$base ${d.unit}" else base
            }
        }
    }

    private fun styledButton(textValue: String, styleRes: Int): Button =
        Button(this, null, 0, styleRes).apply {
            text = textValue
            isAllCaps = false
            minWidth = 0
            minimumWidth = 0
            stateListAnimator = null
        }

    private fun moduleSupportsBindingPhrase(): Boolean {
        val s = lastStatus ?: return false
        return s.moduleFwMajor == 0 || s.moduleFwMajor > 4 ||
            (s.moduleFwMajor == 4 && s.moduleFwMinor >= 1)
    }

    private fun uidLineText(): String = when {
        !moduleSupportsBindingPhrase() -> "UID: 需 ELRS 4.1+ 模块"
        uidValid && uidHex.isNotEmpty() -> "UID: $uidHex"
        uidRebootPending -> "UID: 模块重启中…"
        uidTimedOut -> "UID: 读取失败"
        else -> "UID: 读取中…"
    }

    private fun updateBindUidRow() {
        val holder = rowHolders[SYNTH_BIND_PHRASE_FIELD] ?: return
        holder.meta.text = uidLineText()
        holder.meta.visibility = View.VISIBLE
    }

    private fun cancelUidPolling() {
        uidSessionToken++
        uidPollRunnable?.let { handler.removeCallbacks(it) }
        uidPollRunnable = null
        uidInFlight = false
    }

    private fun resetUidState() {
        cancelUidPolling()
        uidValid = false
        uidHex = ""
        uidRetries = 0
        uidTimedOut = false
        uidRebootPending = false
        updateBindUidRow()
    }

    private fun maybeStartUidPolling() {
        if (destroyed || bleState != BleState.READY || !authenticated ||
            currentMode != 1 || !paramsLoadedFlag
        ) return
        if (!moduleSupportsBindingPhrase()) {
            updateBindUidRow()
            return
        }
        if (uidValid && uidHex.isNotEmpty()) {
            updateBindUidRow()
            return
        }
        uidRetries = 0
        uidTimedOut = false
        updateBindUidRow()
        scheduleUidPoll(0L)
    }

    private fun scheduleUidPoll(delayMs: Long) {
        uidPollRunnable?.let { handler.removeCallbacks(it) }
        val token = ++uidSessionToken
        val runnable = Runnable {
            uidPollRunnable = null
            if (token == uidSessionToken) pollUid(token)
        }
        uidPollRunnable = runnable
        handler.postDelayed(runnable, delayMs)
    }

    private fun pollUid(token: Int) {
        if (token != uidSessionToken || destroyed || bleState != BleState.READY ||
            !authenticated || currentMode != 1 || !paramsLoadedFlag
        ) return
        if (!moduleSupportsBindingPhrase() || (uidValid && uidHex.isNotEmpty())) {
            updateBindUidRow()
            return
        }
        if (uidInFlight) return
        if (uidRebootPending) {
            scheduleUidPoll(UID_POLL_RETRY_MS)
            return
        }
        uidInFlight = true
        controller.request(Opcodes.GET_UID, RequestPayloads.EMPTY) { outcome ->
            if (token != uidSessionToken) return@request
            uidInFlight = false
            if (destroyed || bleState != BleState.READY || !authenticated || currentMode != 1) return@request
            var ready = false
            if (outcome is RequestOutcome.Success) {
                val parsed = BindingCodec.parseUidResponse(outcome.payload)
                val info = parsed?.second
                if (parsed?.first == BindingStatus.OK && info != null && info.uidValid) {
                    uidValid = true
                    uidHex = info.uidHex
                    uidTimedOut = false
                    uidRetries = 0
                    ready = true
                }
            }
            if (ready) {
                updateBindUidRow()
                return@request
            }
            uidRetries++
            if (uidRetries >= UID_MAX_RETRIES) {
                uidTimedOut = true
                updateBindUidRow()
            } else {
                updateBindUidRow()
                scheduleUidPoll(UID_POLL_RETRY_MS)
            }
        }
    }

    private fun showModelIdDialog() {
        if (bleState != BleState.READY) {
            toast("请先连接设备")
            return
        }
        if (!authenticated) {
            toast("请先完成 PIN 认证")
            return
        }
        if (currentMode != 1) {
            toast("请先进入配置模式")
            return
        }
        if (pong?.supportsModelIdWrite != true) {
            toast("当前固件不支持设置 Model ID，请先更新 Helper 固件")
            return
        }
        val current = modelIdOverride
            ?: descriptors.values.firstOrNull { isModelMatchDescriptor(it) }?.let { parseModelIdValue(it) }
            ?: 0
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
        container.addView(TextView(this).apply {
            textSize = 12f
            setTextColor(getColor(R.color.text_secondary))
            setLineSpacing(0f, 1.15f)
            text = "ELRS Model Match 使用的模型 ID，范围 0–63。设置后 Helper 会在配置模式和正常 RC 转发时把该 ID 告知高频头。"
        })
        val edit = EditText(this).apply {
            setBackgroundResource(R.drawable.bg_input)
            setTextColor(getColor(R.color.text_primary))
            setHintTextColor(getColor(R.color.text_muted))
            hint = "Model ID（0–63）"
            textSize = 17f
            setPadding(dp(12), 0, dp(12), 0)
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(48)
            ).apply { topMargin = dp(10) }
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_NUMBER
            setText(current.toString())
            setSelection(text.length)
        }
        container.addView(edit)

        val dialog = AlertDialog.Builder(this)
            .setTitle("设置 Model ID")
            .setView(container)
            .setPositiveButton("发送", null)
            .setNegativeButton("取消", null)
            .create()
        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val value = edit.text.toString().trim().toIntOrNull()
                if (value == null || value !in 0..ModelIdCodec.MAX_MODEL_ID) {
                    edit.error = "请输入 0–${ModelIdCodec.MAX_MODEL_ID} 的整数"
                    return@setOnClickListener
                }
                dialog.dismiss()
                sendModelId(value)
            }
        }
        dialog.show()
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    private fun sendModelId(value: Int) {
        if (bleState != BleState.READY || !authenticated || currentMode != 1) {
            toast("请先连接设备、认证并进入配置模式")
            return
        }
        if (value !in 0..ModelIdCodec.MAX_MODEL_ID) {
            toast("Model ID 必须在 0–${ModelIdCodec.MAX_MODEL_ID} 之间")
            return
        }
        setParamOverride("正在设置 Model ID：$value…", false)
        controller.request(Opcodes.SET_MODEL_ID, ModelIdCodec.encodeModelId(value)) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (ModelIdCodec.parseSetStatus(outcome.payload)) {
                    ModelIdStatus.OK -> {
                        modelIdOverride = value
                        val holder = rowHolders[SYNTH_MODEL_ID_FIELD]
                        if (holder != null) {
                            holder.descriptor = holder.descriptor.copy(text = "ID: $value")
                            updateRowValue(holder)
                        }
                        setParamOverride("已设置 Model ID：$value，正在刷新模块参数…", false)
                        toast("已设置 Model ID：$value")
                        // Firmware reloads the CRSF tree right after the module
                        // accepts the command; poll fast for the revision bump.
                        fastPollUntil = now() + 4_000L
                        schedulePoll(150L)
                    }
                    ModelIdStatus.AUTH_REQUIRED -> setParamOverride("设置 Model ID 失败：需要先认证（AUTH_REQUIRED）", true)
                    ModelIdStatus.NOT_CONFIG -> setParamOverride("设置 Model ID 失败：未进入配置模式（NOT_CONFIG）", true)
                    ModelIdStatus.BAD_ARGS -> setParamOverride("设置 Model ID 失败：参数无效（应为 0–63）", true)
                    ModelIdStatus.FAILED -> setParamOverride("设置 Model ID 失败：固件返回 FAILED", true)
                    null -> setParamOverride("设置 Model ID 失败：响应格式错误", true)
                }
                is RequestOutcome.Failure -> {
                    setParamOverride("设置 Model ID 失败：${failureText(outcome.reason)}", true)
                    toast("设置 Model ID 失败：${failureText(outcome.reason)}")
                }
            }
        }
    }

    private fun showBindPhraseDialog() {
        if (bleState != BleState.READY) {
            toast("请先连接设备")
            return
        }
        if (!authenticated) {
            toast("请先完成 PIN 认证")
            return
        }
        if (currentMode != 1) {
            toast("请先进入配置模式")
            return
        }
        if (!moduleSupportsBindingPhrase()) {
            toast("绑定短语需要 ELRS 4.1 及以上模块固件")
            return
        }
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
        container.addView(TextView(this).apply {
            textSize = 12f
            setTextColor(getColor(R.color.text_secondary))
            setLineSpacing(0f, 1.15f)
            text = "1–16 字节（UTF-8），与接收机的绑定短语保持一致；留空可清除绑定。写入后模块会重启并重新绑定接收机。"
        })
        val edit = EditText(this).apply {
            setBackgroundResource(R.drawable.bg_input)
            setTextColor(getColor(R.color.text_primary))
            setHintTextColor(getColor(R.color.text_muted))
            hint = "Binding Phrase"
            textSize = 17f
            setPadding(dp(12), 0, dp(12), 0)
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(48)
            ).apply { topMargin = dp(10) }
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_TEXT
            filters = arrayOf(Utf8ByteLimitFilter(BindingCodec.MAX_PHRASE_BYTES))
            setText(bindPhraseLast)
            setSelection(text.length)
        }
        container.addView(edit)

        val dialog = AlertDialog.Builder(this)
            .setTitle("设置 Binding Phrase")
            .setView(container)
            .setPositiveButton("写入", null)
            .setNegativeButton("取消", null)
            .create()
        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val raw = edit.text.toString()
                val bytes = try {
                    BindingCodec.encodePhrase(raw)
                } catch (e: IllegalArgumentException) {
                    edit.error = e.message ?: "绑定短语无效"
                    return@setOnClickListener
                }
                dialog.dismiss()
                sendBindPhrase(raw, bytes)
            }
        }
        dialog.show()
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    private fun sendBindPhrase(phrase: String, bytes: ByteArray) {
        if (bleState != BleState.READY || !authenticated || currentMode != 1) {
            toast("请先连接设备、认证并进入配置模式")
            return
        }
        setParamOverride("正在设置 Binding Phrase…", false)
        controller.request(Opcodes.SET_BIND_PHRASE, bytes) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (BindingCodec.parsePhraseStatus(outcome.payload)) {
                    BindingStatus.OK -> {
                        bindPhraseLast = phrase
                        getSharedPreferences(AlertPrefs.PREFS_NAME, MODE_PRIVATE).edit()
                            .putString(KEY_BIND_PHRASE_LAST, phrase).apply()
                        // The module reboots ~200 ms after the phrase write and
                        // derives a new UID from it; drop the cached UID and
                        // re-read it once the module is back.
                        cancelUidPolling()
                        val rebootToken = uidSessionToken
                        uidValid = false
                        uidHex = ""
                        uidRetries = 0
                        uidTimedOut = false
                        uidRebootPending = true
                        val holder = rowHolders[SYNTH_BIND_PHRASE_FIELD]
                        if (holder != null) {
                            holder.descriptor = holder.descriptor.copy(text = phrase)
                            updateRowValue(holder)
                        }
                        handler.postDelayed({
                            if (destroyed || rebootToken != uidSessionToken || !uidRebootPending) return@postDelayed
                            uidRebootPending = false
                            updateBindUidRow()
                            maybeStartUidPolling()
                        }, UID_REBOOT_DELAY_MS)
                        val doneText = if (phrase.isEmpty()) "已清除绑定短语，模块将重启" else "已设置绑定短语，模块将重启并重新绑定接收机"
                        setParamOverride(doneText, false)
                        toast(doneText)
                    }
                    BindingStatus.AUTH_REQUIRED -> setParamOverride("设置绑定短语失败：需要先认证（AUTH_REQUIRED）", true)
                    BindingStatus.NOT_CONFIG -> setParamOverride("设置绑定短语失败：未进入配置模式（NOT_CONFIG）", true)
                    BindingStatus.BAD_ARGS -> {
                        setParamOverride("设置绑定短语失败：短语长度无效（最多 16 字节）", true)
                        toast("绑定短语最多 16 字节（UTF-8）")
                    }
                    BindingStatus.QUEUE_FULL -> {
                        setParamOverride("设置绑定短语失败：发送队列已满，请稍后重试", true)
                        toast("发送队列已满，请稍后重试")
                    }
                    null -> setParamOverride("设置绑定短语失败：响应格式错误", true)
                }
                is RequestOutcome.Failure -> {
                    setParamOverride("设置绑定短语失败：${failureText(outcome.reason)}", true)
                    toast("设置绑定短语失败：${failureText(outcome.reason)}")
                }
            }
        }
    }

    private fun confirmCommand(d: ParamDescriptor) {
        val info = if (d.text.isNotEmpty()) "\n\n${d.text}" else ""
        AlertDialog.Builder(this)
            .setTitle("执行命令：${d.name}")
            .setMessage("将向模块发送命令确认（0x04），可能触发立即动作。$info\n\n确认执行？")
            .setPositiveButton("确认执行") { _, _ ->
                val cur = rowHolders[d.fieldId]?.descriptor ?: d
                writeParam(cur, ParamCodec.encodeCommand(), "命令")
            }
            .setNegativeButton("取消", null)
            .show()
    }

    private fun showEditDialog(d: ParamDescriptor) {
        val type = d.type ?: return
        if (!d.isEditable || type == ParamType.SELECT || type == ParamType.COMMAND) return

        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
        container.addView(TextView(this).apply {
            textSize = 12f
            setTextColor(getColor(R.color.text_secondary))
            setLineSpacing(0f, 1.15f)
            text = buildEditHint(d)
        })
        val edit = EditText(this).apply {
            setBackgroundResource(R.drawable.bg_input)
            setTextColor(getColor(R.color.text_primary))
            setHintTextColor(getColor(R.color.text_muted))
            textSize = 17f
            setPadding(dp(12), 0, dp(12), 0)
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(48)
            ).apply { topMargin = dp(10) }
            isSingleLine = true
            inputType = when (type) {
                ParamType.FLOAT -> InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL or InputType.TYPE_NUMBER_FLAG_SIGNED
                ParamType.INT8, ParamType.INT16, ParamType.INT32 -> InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED
                ParamType.STRING -> InputType.TYPE_CLASS_TEXT
                else -> InputType.TYPE_CLASS_NUMBER
            }
            setText(initialEditText(d))
            setSelection(text.length)
        }
        if (type == ParamType.STRING) {
            val limit = ParamCodec.stringWireLimit(d.stringMaxLen)
            // Character filter is a soft guard; the exact UTF-8 byte limit is enforced on write.
            edit.filters = arrayOf(InputFilter.LengthFilter(maxOf(1, limit)))
        }
        container.addView(edit)

        val dialog = AlertDialog.Builder(this)
            .setTitle(if (type == ParamType.STRING) "编辑字符串：${d.name}" else "编辑 ${d.name}")
            .setView(container)
            .setPositiveButton("写入", null)
            .setNegativeButton("取消", null)
            .create()
        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val raw = edit.text.toString()
                val bytes = try {
                    when (type) {
                        ParamType.FLOAT -> {
                            val value = raw.trim().replace(',', '.').toFloatOrNull()
                                ?: throw IllegalArgumentException("请输入有效的十进制数值")
                            ParamCodec.encodeFloat(d, value)
                        }
                        ParamType.STRING -> ParamCodec.encodeString(raw, d.stringMaxLen)
                        else -> {
                            val value = raw.trim().toLongOrNull()
                                ?: throw IllegalArgumentException("请输入有效的整数")
                            ParamCodec.encodeInt(d, value)
                        }
                    }
                } catch (e: IllegalArgumentException) {
                    edit.error = e.message ?: "输入无效"
                    return@setOnClickListener
                }
                dialog.dismiss()
                val latest = rowHolders[d.fieldId]?.descriptor ?: d
                writeParam(latest, bytes, if (type == ParamType.STRING) "字符串" else "数值")
            }
        }
        dialog.show()
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    private fun initialEditText(d: ParamDescriptor): String = when (d.type) {
        ParamType.STRING -> d.text
        ParamType.FLOAT -> if (d.floatValue.isFinite()) d.floatValue.toString() else "0"
        ParamType.SELECT, ParamType.COMMAND, ParamType.INFO, ParamType.FOLDER, ParamType.BACK,
        ParamType.DEVICE, ParamType.DEVICE_FOLDER, ParamType.UINT64, ParamType.INT64, null -> ""
        else -> d.intValue().toString()
    }

    private fun buildEditHint(d: ParamDescriptor): String {
        val unit = if (d.unit.isNotEmpty()) " ${d.unit}" else ""
        return when (d.type) {
            ParamType.FLOAT -> {
                val range = ParamCodec.floatRange(d)
                val rangeText = if (range != null) {
                    "范围 ${ParamCodec.formatFloat(range.start, d.decimals)} ~ ${ParamCodec.formatFloat(range.endInclusive, d.decimals)}$unit"
                } else {
                    "描述符未提供范围限制（任意有限数值）"
                }
                "$rangeText · 小数位 ${d.decimals} · 以 IEEE-754 大端 4 字节写入"
            }
            ParamType.STRING -> {
                val limit = ParamCodec.stringWireLimit(d.stringMaxLen)
                val currentBytes = d.text.toByteArray(Charsets.UTF_8).size
                "UTF-8 编码 + 结尾 NUL，最多 $limit 字节（内容最多 ${limit - 1} 字节，中文每字 3 字节）· 当前 $currentBytes 字节"
            }
            else -> {
                val type = d.type
                val range = ParamCodec.intRange(d)
                val rangeText = if (range != null) "范围 ${range.first} ~ ${range.last}$unit" else "无法确定范围"
                "类型 ${type?.label ?: "?"} · $rangeText · 以 ${
                    when (type) {
                        ParamType.UINT8, ParamType.INT8 -> "1 字节"
                        ParamType.UINT16, ParamType.INT16 -> "2 字节大端"
                        ParamType.UINT32, ParamType.INT32 -> "4 字节大端"
                        else -> "CRSF 线格式"
                    }
                }写入"
            }
        }
    }

    // =============================================================================================
    // Telemetry
    // =============================================================================================

    private fun handleTelemetryFrame(frame: ByteArray) {
        if (bleState != BleState.READY) return
        val decoded = FrameCodec.decode(frame) ?: return
        if (decoded.opcode != Opcodes.TELEMETRY) return
        val telemetry = TelemetryCodec.decode(decoded.payload) ?: return
        val now = now()
        lastTelemetry = telemetry
        lastTelemetryAtMs = now
        telemetryEverReceived = true
        if (telemetry.linkValid) everLinkValid = true
        if (telemetry.elrsValid) everElrsValid = true
        if (telemetry.batteryValid) everBatteryValid = true
        if (telemetry.gpsValid) everGpsValid = true
        if (telemetry.attitudeValid) everAttitudeValid = true
        if (telemetry.flightModeValid) everFlightModeValid = true
        if (telemetry.channelsValid) everChannelsValid = true
        lastRenderedStale = false
        renderTelemetryFull(false, now)
        handleAlerts(engine.feed(now, telemetry))
        handleFcModeTelemetry(telemetry)
        updateFcModeLiveIndicators(telemetry)
    }

    private fun resetTelemetryUi() {
        lastTelemetry = null
        lastTelemetryAtMs = 0L
        telemetryEverReceived = false
        lastRenderedStale = false
        everLinkValid = false
        everElrsValid = false
        everBatteryValid = false
        everGpsValid = false
        everAttitudeValid = false
        everFlightModeValid = false
        everChannelsValid = false
        channelBars.setChannels(null)
        applyFcModeLiveChannels(null)
        renderTelemetryFull(false, now())
        updateTelemetryAgeChip(now(), false)
    }

    private fun setSectionChip(tv: TextView, valid: Boolean, ever: Boolean, shown: Boolean) {
        when {
            shown && valid -> Ui.applyChip(tv, "有效", Ui.Tone.OK)
            ever -> Ui.applyChip(tv, "过期", Ui.Tone.WARN)
            else -> Ui.applyChip(tv, "--", Ui.Tone.NEUTRAL)
        }
    }

    private fun setMetric(tv: TextView, value: String, shown: Boolean, color: Int? = null) {
        if (shown) {
            tv.text = value
            tv.setTextColor(color ?: getColor(R.color.text_value))
        } else {
            tv.text = "--"
            tv.setTextColor(getColor(R.color.text_muted))
        }
    }

    /** Wire RSSI is a positive dBm magnitude (0 = no signal); display it with the dBm minus sign. */
    private fun fmtRssiDbmValue(magnitude: Int): String =
        if (magnitude > 0) "-$magnitude" else "--"

    private fun fmtRssiDbm(magnitude: Int): String =
        if (magnitude > 0) "-$magnitude dBm" else "--"

    private fun renderTelemetryFull(stale: Boolean, now: Long) {
        val t = lastTelemetry
        val show = t != null && !stale
        lastRenderedStale = stale

        // Link
        val linkOk = show && t != null && t.linkValid
        setSectionChip(tvLinkState, valid = t?.linkValid == true, ever = everLinkValid, shown = show)
        if (linkOk && t != null) {
            setMetric(tvRssi1, fmtRssiDbmValue(t.uplinkRssi1), true)
            setMetric(tvRssi2, fmtRssiDbmValue(t.uplinkRssi2), true)
            val lqColor = when {
                t.uplinkLq == 0 -> getColor(R.color.danger)
                t.uplinkLq < engine.thresholds.lowLq -> getColor(R.color.warn)
                else -> getColor(R.color.text_value)
            }
            setMetric(tvLq, t.uplinkLq.toString(), true, lqColor)
            setMetric(tvSnr, t.uplinkSnr.toString(), true)
            setMetric(tvAntenna, if (t.activeAntenna == 0) "1 (RSSI1)" else "2 (RSSI2)", true)
            setMetric(tvRfMode, t.rfMode.toString(), true)
            setMetric(tvTxPower, t.txPower.toString(), true)
            setMetric(tvPackets, "${t.pktsGood}/${t.pktsBad}", true)
            tvDownlink.text = "下行 RSSI ${fmtRssiDbm(t.downlinkRssi)} · LQ ${t.downlinkLq}% · SNR ${t.downlinkSnr} dB"
            tvDownlink.setTextColor(getColor(R.color.text_muted))
        } else {
            setMetric(tvRssi1, "", false)
            setMetric(tvRssi2, "", false)
            setMetric(tvLq, "", false)
            setMetric(tvSnr, "", false)
            setMetric(tvAntenna, "", false)
            setMetric(tvRfMode, "", false)
            setMetric(tvTxPower, "", false)
            setMetric(tvPackets, "", false)
            tvDownlink.text = "下行 RSSI -- · LQ -- · SNR --"
            tvDownlink.setTextColor(getColor(R.color.text_muted))
        }

        // Battery
        val batteryOk = show && t != null && t.batteryValid
        setSectionChip(tvBatteryState, valid = t?.batteryValid == true, ever = everBatteryValid, shown = show)
        if (batteryOk && t != null) {
            val lqWarn = getColor(R.color.warn)
            val lqDanger = getColor(R.color.danger)
            setMetric(tvBatteryVoltage, fmt1(t.batteryVoltageV), true)
            setMetric(tvBatteryCurrent, fmt1(t.batteryCurrentA), true)
            val perCellMv = if (t.batteryCellCount > 0) {
                t.batteryVoltageDv.toLong() * 100L / t.batteryCellCount
            } else {
                null
            }
            val remainingColor = when {
                perCellMv != null && perCellMv <= engine.thresholds.criticalBatteryCellMv.toLong() -> lqDanger
                perCellMv != null && perCellMv <= engine.thresholds.lowBatteryCellMv.toLong() -> lqWarn
                else -> getColor(R.color.text_value)
            }
            setMetric(tvBatteryRemaining, t.batteryRemainingPct.toString(), true, remainingColor)
            setMetric(tvBatteryCells, if (t.batteryCellCount > 0) "${t.batteryCellCount}S" else "--", true)
            val perCell = t.batteryPerCellV
            tvBatteryPerCell.text = "单芯 ${if (perCell != null) fmt2(perCell) + " V" else "--"} · 已用容量 ${t.batteryCapacityMah} mAh"
            tvBatteryPerCell.setTextColor(getColor(R.color.text_muted))
        } else {
            setMetric(tvBatteryVoltage, "", false)
            setMetric(tvBatteryCurrent, "", false)
            setMetric(tvBatteryRemaining, "", false)
            setMetric(tvBatteryCells, "", false)
            tvBatteryPerCell.text = "单芯 -- · 已用容量 -- mAh"
            tvBatteryPerCell.setTextColor(getColor(R.color.text_muted))
        }

        // GPS
        val gpsOk = show && t != null && t.gpsValid
        setSectionChip(tvGpsState, valid = t?.gpsValid == true, ever = everGpsValid, shown = show)
        if (gpsOk && t != null) {
            setMetric(tvGpsLat, String.format(Locale.US, "%.6f°", t.gpsLatitudeDeg), true)
            setMetric(tvGpsLon, String.format(Locale.US, "%.6f°", t.gpsLongitudeDeg), true)
            setMetric(tvGpsSats, t.gpsSatellites.toString(), true)
            setMetric(tvGpsAlt, fmt1(t.gpsAltitudeM), true)
            setMetric(tvGpsSpeed, fmt1(t.gpsGroundspeedKmh), true)
            setMetric(tvGpsHeading, fmt1(t.gpsHeadingDeg), true)
        } else {
            setMetric(tvGpsLat, "", false)
            setMetric(tvGpsLon, "", false)
            setMetric(tvGpsSats, "", false)
            setMetric(tvGpsAlt, "", false)
            setMetric(tvGpsSpeed, "", false)
            setMetric(tvGpsHeading, "", false)
        }

        // Attitude + flight mode
        val attOk = show && t != null && t.attitudeValid
        val fmOk = show && t != null && t.flightModeValid
        when {
            show && t != null && t.attitudeValid && t.flightModeValid -> Ui.applyChip(tvAttitudeState, "有效", Ui.Tone.OK)
            show && t != null && (t.attitudeValid || t.flightModeValid) -> Ui.applyChip(tvAttitudeState, "部分", Ui.Tone.WARN)
            (t != null) && (everAttitudeValid || everFlightModeValid) -> Ui.applyChip(tvAttitudeState, "过期", Ui.Tone.WARN)
            else -> Ui.applyChip(tvAttitudeState, "--", Ui.Tone.NEUTRAL)
        }
        if (attOk && t != null) {
            setMetric(tvPitch, fmt1(t.pitchDeg), true)
            setMetric(tvRoll, fmt1(t.rollDeg), true)
            setMetric(tvYaw, fmt1(t.yawDeg), true)
        } else {
            setMetric(tvPitch, "", false)
            setMetric(tvRoll, "", false)
            setMetric(tvYaw, "", false)
        }
        if (fmOk && t != null) {
            setMetric(tvFlightMode, t.flightMode.ifEmpty { "—" }, true)
        } else {
            setMetric(tvFlightMode, "", false)
        }

        // ELRS status
        val elrsOk = show && t != null && t.elrsValid
        setSectionChip(tvElrsState, valid = t?.elrsValid == true, ever = everElrsValid, shown = show)
        if (elrsOk && t != null) {
            tvElrsLine.text = buildString {
                append(if (t.elrsConnected) "已连接" else "未连接")
                append(" · ")
                append(if (t.elrsArmed) "已解锁" else "未解锁")
                append(" · ")
                if (t.elrsModelMismatch) {
                    val rxId = t.rxModelIdText
                    append("型号不匹配（RX Model ID: ${rxId ?: "未知"}）")
                } else {
                    append("型号匹配")
                }
            }
            val elrsColor = when {
                t.elrsModelMismatch || !t.elrsConnected -> getColor(R.color.danger)
                t.elrsArmed -> getColor(R.color.accent)
                else -> getColor(R.color.text_primary)
            }
            tvElrsLine.setTextColor(elrsColor)
            tvElrsMessage.text = "状态消息：${t.statusMessage.ifEmpty { "—" }}"
            tvElrsMessage.setTextColor(if (t.elrsModelMismatch) getColor(R.color.warn) else getColor(R.color.text_secondary))
        } else {
            tvElrsLine.text = "—"
            tvElrsLine.setTextColor(getColor(R.color.text_muted))
            tvElrsMessage.text = "状态消息：—"
            tvElrsMessage.setTextColor(getColor(R.color.text_secondary))
        }

        // Channels
        val channelsOk = show && t != null && t.channelsValid
        setSectionChip(tvChannelsState, valid = t?.channelsValid == true, ever = everChannelsValid, shown = show)
        channelBars.setChannels(if (channelsOk && t != null) t.channels else null)

        updateTelemetryAgeChip(now, stale)
    }

    private fun updateTelemetryAgeChip(now: Long, stale: Boolean) {
        val t = lastTelemetry
        when {
            t == null -> Ui.applyChip(tvTelemetryChip, if (telemetryEverReceived) "等待遥测" else "等待数据", Ui.Tone.NEUTRAL)
            stale -> Ui.applyChip(tvTelemetryChip, "遥测过期 ${fmt1((now - lastTelemetryAtMs) / 1000.0)}s", Ui.Tone.DANGER)
            else -> Ui.applyChip(tvTelemetryChip, "实时 ${fmt1((now - lastTelemetryAtMs) / 1000.0)}s", Ui.Tone.INFO)
        }
    }

    // =============================================================================================
    // FC channel mode fetch + announcements
    // =============================================================================================

    private fun handleFcModeTelemetry(t: Telemetry) {
        val ready = t.channelsValid && !t.isConfigMode && t.elrsValid && t.elrsConnected
        if (!ready) {
            if (modeBaselineArmed) {
                modeEngine.resetBaseline()
                modeBaselineArmed = false
            }
            return
        }
        if (!modeBaselineArmed) {
            modeEngine.resetBaseline(t.channels)
            modeBaselineArmed = true
            return
        }
        val events = modeEngine.onChannels(t.channels)
        if (events.isEmpty()) return
        for (event in events) {
            if (muted) continue
            val rule = event.rule
            when (rule.alertKind) {
                FcAlertKind.VOICE -> {
                    val clipId = if (event.turningOn) rule.onClipId else rule.offClipId
                    voice.playAnnouncement(
                        clipId,
                        fcLanguage,
                        rule.voiceRepeatCount(),
                        rule.voiceWindowMs()
                    )
                }
                FcAlertKind.VIBRATE -> {
                    vibration.play(rule.vibrationRepeatCount(), rule.vibrationWindowMs())
                }
            }
        }
    }

    private fun currentChannelsForBaseline(): List<Int>? {
        val t = lastTelemetry ?: return null
        if (now() - lastTelemetryAtMs > TELEMETRY_STALE_MS) return null
        if (!t.channelsValid || t.isConfigMode || !t.elrsValid || !t.elrsConnected) return null
        return t.channels
    }

    private fun applyFcRulesToEngine() {
        // Defer the baseline to the next fresh telemetry frame so reading/editing rules
        // never announces whatever state is already on the sticks; only a later edge fires.
        modeEngine.setRules(fcRules, null)
        modeBaselineArmed = false
    }

    private fun resetFcFetchRuntime() {
        fcFetchToken++
        handler.removeCallbacks(fcPollRunnable)
        fcPolling = false
        fcFetching = false
        fcDownloading = false
        fcDownloadCollected.clear()
        fcSessionInfo = null
        fcErrorText = null
        fcAutoRetriesLeft = 0
        fcRequestRetries = 0
        fcRetryHint = null
        modeEngine.resetBaseline()
        modeBaselineArmed = false
        updateFcUi()
    }

    private fun abortFcFetch(message: String?) {
        fcFetchToken++
        handler.removeCallbacks(fcPollRunnable)
        fcPolling = false
        fcFetching = false
        fcDownloading = false
        fcDownloadCollected.clear()
        fcSessionInfo = null
        fcErrorText = message
        fcAutoRetriesLeft = 0
        fcRequestRetries = 0
        fcRetryHint = null
        updateFcUi()
    }

    /** Permanent failure: stops the fetch and shows the reason. */
    private fun failFcFetchNow(message: String) {
        fcFetchToken++
        handler.removeCallbacks(fcPollRunnable)
        fcPolling = false
        fcFetching = false
        fcDownloading = false
        fcDownloadCollected.clear()
        fcAutoRetriesLeft = 0
        fcRequestRetries = 0
        fcRetryHint = null
        fcSessionInfo = fcSessionInfo?.copy(state = FcFetchState.FAILED)
        fcErrorText = message
        updateFcUi()
        toast(message)
    }

    /**
     * Transient failure (BLE timeout, FC timeout/bad response): automatically
     * restart the whole fetch a couple of times before surfacing an error.
     */
    private fun failFcFetch(message: String, retryable: Boolean = false) {
        if (!retryable) {
            failFcFetchNow(message)
            return
        }
        if (destroyed || bleState != BleState.READY || !authenticated || currentMode != 0 ||
            fcAutoRetriesLeft <= 0 || pong?.supportsFcModes != true
        ) {
            failFcFetchNow(message)
            return
        }
        fcAutoRetriesLeft--
        val remaining = fcAutoRetriesLeft
        val scheduledToken = ++fcFetchToken
        handler.removeCallbacks(fcPollRunnable)
        fcPolling = false
        fcFetching = true
        fcDownloading = false
        fcDownloadCollected.clear()
        fcRequestRetries = 0
        fcErrorText = null
        fcSessionInfo = FcFetchInfo(status = FcStatus.OK, state = FcFetchState.RUNNING, progress = 0)
        fcRetryHint = "FC 读取失败（$message），正在自动重试（剩余 $remaining 次）…"
        updateFcUi()
        handler.postDelayed({
            if (destroyed || scheduledToken != fcFetchToken || !fcFetching ||
                bleState != BleState.READY || !authenticated || currentMode != 0
            ) return@postDelayed
            beginFcFetch(autoRetry = true)
        }, FC_RETRY_DELAY_MS)
    }

    private fun startFcFetch() {
        if (bleState != BleState.READY) {
            toast("请先连接设备")
            return
        }
        if (!authenticated) {
            toast("需要先完成 PIN 认证")
            return
        }
        if (currentMode == 1) {
            toast("配置模式下无法读取 FC 模式，请先退出配置模式")
            return
        }
        if (pong?.supportsFcModes != true) {
            toast("Helper 固件不支持 FC 功能读取，请更新模块固件")
            return
        }
        if (fcFetching) return
        fcAutoRetriesLeft = FC_AUTO_RETRIES
        fcRequestRetries = 0
        fcRetryHint = null
        beginFcFetch(autoRetry = false)
    }

    private fun beginFcFetch(autoRetry: Boolean) {
        if (destroyed || bleState != BleState.READY || !authenticated || currentMode != 0 ||
            pong?.supportsFcModes != true
        ) return
        if (!autoRetry && fcFetching) return
        val token = ++fcFetchToken
        fcFetching = true
        fcDownloading = false
        fcDownloadCollected.clear()
        fcRequestRetries = 0
        if (!autoRetry) fcRetryHint = null
        fcErrorText = null
        fcSessionInfo = FcFetchInfo(status = FcStatus.OK, state = FcFetchState.RUNNING, progress = 0)
        updateFcUi()
        requestFcStart(token)
    }

    private fun isTransientFcFailure(reason: RequestOutcome.FailureReason): Boolean =
        reason == RequestOutcome.FailureReason.TIMEOUT || reason == RequestOutcome.FailureReason.SEND_FAILED

    /** Retry one BLE request of the active fetch without restarting the FC side. */
    private fun retryFcAfter(token: Int, delayMs: Long, action: () -> Unit) {
        handler.postDelayed({
            if (destroyed || token != fcFetchToken || !fcFetching ||
                bleState != BleState.READY || !authenticated || currentMode != 0
            ) return@postDelayed
            action()
        }, delayMs)
    }

    private fun requestFcStart(token: Int) {
        controller.request(Opcodes.FC_FETCH_START, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || token != fcFetchToken || !fcFetching || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> {
                    val raw = StatusByteCodec.firstByte(outcome.payload)
                    val status = raw?.let { FcStatus.fromCode(it) }
                    if (status == FcStatus.OK) {
                        fcRequestRetries = 0
                        fcRetryHint = null
                        scheduleFcPoll(token, 300L)
                    } else if ((status == FcStatus.BUSY || status == null) &&
                        fcRequestRetries < FC_REQUEST_RETRIES
                    ) {
                        fcRequestRetries++
                        retryFcAfter(token, 400L) { requestFcStart(token) }
                    } else {
                        failFcFetch(
                            fcStatusText(status, raw),
                            retryable = status == FcStatus.BUSY || status == FcStatus.FAILED || status == null
                        )
                    }
                }
                is RequestOutcome.Failure -> {
                    val transient = isTransientFcFailure(outcome.reason)
                    if (transient && fcRequestRetries < FC_REQUEST_RETRIES) {
                        fcRequestRetries++
                        retryFcAfter(token, 250L) { requestFcStart(token) }
                    } else {
                        failFcFetch("启动 FC 读取失败：${failureText(outcome.reason)}", retryable = transient)
                    }
                }
            }
        }
    }

    private fun scheduleFcPoll(token: Int, delayMs: Long) {
        handler.removeCallbacks(fcPollRunnable)
        if (destroyed || token != fcFetchToken || !fcFetching) return
        fcPolling = true
        handler.postDelayed(fcPollRunnable, delayMs)
    }

    private fun pollFcFetchStatus(token: Int) {
        if (destroyed || token != fcFetchToken || !fcFetching || bleState != BleState.READY) return
        controller.request(Opcodes.FC_FETCH_STATUS, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || token != fcFetchToken || !fcFetching || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Failure -> {
                    val transient = isTransientFcFailure(outcome.reason)
                    if (transient && fcRequestRetries < FC_REQUEST_RETRIES) {
                        fcRequestRetries++
                        retryFcAfter(token, 250L) { pollFcFetchStatus(token) }
                    } else {
                        failFcFetch("读取 FC 状态失败：${failureText(outcome.reason)}", retryable = transient)
                    }
                }
                is RequestOutcome.Success -> {
                    val info = FcFetchStatusCodec.decode(outcome.payload)
                    if (info == null) {
                        if (fcRequestRetries < FC_REQUEST_RETRIES) {
                            fcRequestRetries++
                            retryFcAfter(token, 250L) { pollFcFetchStatus(token) }
                        } else {
                            failFcFetch("FC 状态响应格式错误", retryable = true)
                        }
                        return@request
                    }
                    if (info.status != FcStatus.OK) {
                        failFcFetch(
                            fcStatusText(info.status, info.status.code),
                            retryable = info.status == FcStatus.BUSY || info.status == FcStatus.FAILED
                        )
                        return@request
                    }
                    fcRequestRetries = 0
                    fcSessionInfo = info
                    when (info.state) {
                        FcFetchState.RUNNING -> {
                            updateFcUi()
                            scheduleFcPoll(token, 350L)
                        }
                        FcFetchState.DONE -> {
                            updateFcUi()
                            startFcModeDownload(token, info)
                        }
                        FcFetchState.FAILED -> {
                            val retryable = info.error == FcFetchError.TIMEOUT ||
                                info.error == FcFetchError.BAD_RESPONSE
                            failFcFetch("FC 读取失败：${fcFetchErrorLabel(info.error)}", retryable = retryable)
                        }
                        FcFetchState.IDLE -> {
                            failFcFetch("FC 读取未启动", retryable = true)
                        }
                    }
                }
            }
        }
    }

    private fun startFcModeDownload(token: Int, info: FcFetchInfo) {
        if (destroyed || token != fcFetchToken) return
        fcDownloading = true
        fcDownloadIndex = 0
        fcDownloadTotal = info.modeCount.coerceIn(0, 40)
        fcDownloadCollected.clear()
        fcRequestRetries = 0
        fcRetryHint = null
        updateFcUi()
        downloadNextFcMode(token)
    }

    private fun downloadNextFcMode(token: Int) {
        if (destroyed || token != fcFetchToken || !fcDownloading) return
        if (fcDownloadIndex >= fcDownloadTotal) {
            finishFcDownload(token)
            return
        }
        updateFcUi()
        val index = fcDownloadIndex
        controller.request(Opcodes.FC_GET_MODE, FcRequests.getMode(index)) { outcome ->
            if (destroyed || token != fcFetchToken || !fcDownloading) return@request
            when (outcome) {
                is RequestOutcome.Failure -> {
                    val transient = isTransientFcFailure(outcome.reason)
                    if (transient && fcRequestRetries < FC_REQUEST_RETRIES) {
                        fcRequestRetries++
                        retryFcAfter(token, 250L) { downloadNextFcMode(token) }
                    } else {
                        failFcFetch(
                            "读取模式 ${index + 1}/$fcDownloadTotal 失败：${failureText(outcome.reason)}",
                            retryable = transient
                        )
                    }
                }
                is RequestOutcome.Success -> {
                    val decoded = FcModeCodec.decode(outcome.payload)
                    if (decoded == null) {
                        if (fcRequestRetries < FC_REQUEST_RETRIES) {
                            fcRequestRetries++
                            retryFcAfter(token, 250L) { downloadNextFcMode(token) }
                        } else {
                            failFcFetch("读取模式 ${index + 1}/$fcDownloadTotal 失败：响应格式错误", retryable = true)
                        }
                    } else if (decoded.status != FcStatus.OK || decoded.mode == null) {
                        val transient = decoded.status == FcStatus.NOT_READY || decoded.status == FcStatus.BUSY
                        if (transient && fcRequestRetries < FC_REQUEST_RETRIES) {
                            fcRequestRetries++
                            retryFcAfter(token, 250L) { downloadNextFcMode(token) }
                        } else {
                            failFcFetch(
                                "读取模式 ${index + 1}/$fcDownloadTotal 失败：" +
                                    fcStatusText(decoded.status, decoded.status.code),
                                retryable = transient
                            )
                        }
                    } else {
                        fcRequestRetries = 0
                        fcDownloadCollected.add(decoded.mode)
                        fcDownloadIndex++
                        downloadNextFcMode(token)
                    }
                }
            }
        }
    }

    private fun finishFcDownload(token: Int) {
        if (destroyed || token != fcFetchToken) return
        val info = fcSessionInfo
        val collected = fcDownloadCollected.toList()
        fcRules = FcModeRule.mergeFetched(collected, fcRules)
        val meta = FcConfigMeta(
            variant = info?.variant ?: "",
            fwVersion = info?.fwVersion ?: "",
            apiVersion = info?.apiVersion ?: "",
            rxMap = info?.rxMap ?: ""
        )
        fcMeta = meta
        fcPrefs.saveMeta(meta)
        fcPrefs.saveRules(fcRules)
        fcFetching = false
        fcDownloading = false
        fcDownloadCollected.clear()
        fcErrorText = null
        fcAutoRetriesLeft = 0
        fcRequestRetries = 0
        fcRetryHint = null
        applyFcRulesToEngine()
        renderFcModeRows()
        updateFcUi()
        toast("已读取 ${fcRules.size} 个通道功能")
    }

    private fun fcStatusText(status: FcStatus?, rawCode: Int?): String = when (status) {
        FcStatus.OK -> "成功"
        FcStatus.AUTH_REQUIRED -> "需要先完成 PIN 认证"
        FcStatus.BAD_ARGS -> "请求参数错误"
        FcStatus.NOT_MONITOR -> "需处于监控模式（RC 转发），且未在配置或 OTA 中"
        FcStatus.NO_MODULE -> "模块未连接"
        FcStatus.NO_LINK -> "ELRS 接收机未连接，请确认接收机已上电并连接"
        FcStatus.BUSY -> "正在读取中，请稍候"
        FcStatus.NOT_READY -> "FC 配置尚未读取完成"
        FcStatus.BAD_INDEX -> "模式索引无效"
        FcStatus.FAILED -> "固件启动读取失败"
        null -> "未知状态码 ${rawCode ?: -1}"
    }

    private fun fcFetchErrorLabel(error: FcFetchError): String = when (error) {
        FcFetchError.NONE -> "未知错误"
        FcFetchError.TIMEOUT -> "FC 无响应（超时）"
        FcFetchError.BAD_RESPONSE -> "FC 响应异常"
        FcFetchError.CANCELLED -> "读取被取消"
        FcFetchError.LINK_LOST -> "链路断开"
    }

    private fun fcVariantLabel(variant: String): String = when (variant.uppercase(Locale.US)) {
        "BTFL" -> "Betaflight"
        "INAV" -> "INAV"
        "" -> "FC"
        else -> variant
    }

    private fun updateFcUi() {
        if (!::tvFcChip.isInitialized) return
        val progress = fcSessionInfo?.progress?.coerceIn(0, 100) ?: 0
        val hasCache = fcMeta != null && fcRules.isNotEmpty()
        when {
            fcFetching && fcDownloading -> Ui.applyChip(tvFcChip, "读取模式", Ui.Tone.INFO)
            fcFetching -> Ui.applyChip(tvFcChip, "读取中 $progress%", Ui.Tone.INFO)
            fcErrorText != null -> Ui.applyChip(tvFcChip, "读取失败", Ui.Tone.DANGER)
            fcMeta != null && fcRules.isEmpty() -> Ui.applyChip(tvFcChip, "无模式", Ui.Tone.WARN)
            fcMeta != null -> Ui.applyChip(tvFcChip, "已读取", Ui.Tone.OK)
            else -> Ui.applyChip(tvFcChip, "未读取", Ui.Tone.NEUTRAL)
        }
        pbFc.visibility = if (fcFetching) View.VISIBLE else View.GONE

        val statusText = when {
            fcFetching && fcRetryHint != null -> fcRetryHint!!
            fcFetching && fcDownloading ->
                "正在读取模式列表 ${fcDownloadIndex.coerceAtMost(fcDownloadTotal)}/${fcDownloadTotal.coerceAtLeast(1)}…"
            fcFetching -> "正在读取 FC 信息… $progress%"
            fcErrorText != null -> fcErrorText!!
            bleState != BleState.READY ->
                if (hasCache) "未连接；显示上次读取的配置。" else "连接设备并完成认证后读取 FC 通道功能。"
            !authenticated ->
                if (hasCache) "已保存上次读取的配置；认证后可重新读取。" else "需要先完成 PIN 认证。"
            currentMode == 1 -> "配置模式下无法读取 FC 模式；请退出配置模式后读取。"
            pong?.supportsFcModes != true -> "Helper 固件不支持 FC 功能读取，请更新模块固件。"
            hasCache -> "已保存读取结果；接收机在线时可重新读取更新。"
            else -> "连接接收机并保持 ELRS 链路后，点击“读取 FC 功能”。"
        }
        tvFcStatus.text = statusText
        tvFcStatus.setTextColor(
            if (fcErrorText != null) getColor(R.color.danger) else getColor(R.color.text_secondary)
        )

        val meta = fcMeta
        tvFcSummary.text = if (meta == null) {
            "尚未读取 FC 功能配置"
        } else {
            "${fcVariantLabel(meta.variant)} ${meta.fwVersion.ifEmpty { "—" }} · API ${
                meta.apiVersion.ifEmpty { "—" }
            } · 通道映射 ${meta.rxMap.ifEmpty { "—" }} · ${fcRules.size} 个模式"
        }
        btnFcFetch.isEnabled = bleState == BleState.READY && authenticated && currentMode == 0 &&
            !fcFetching && pong?.supportsFcModes == true

        val hasRows = fcRules.isNotEmpty()
        btnFcModeOnly.isEnabled = hasRows
        btnFcModeOnOff.isEnabled = hasRows
        btnFcDefault.isEnabled = hasRows
        tvFcEmpty.visibility = if (hasRows) View.GONE else View.VISIBLE
        if (!hasRows) {
            tvFcEmpty.text = when {
                fcFetching -> "正在读取…"
                fcMeta != null -> "FC 未返回已分配到通道的模式。"
                else -> "尚未读取到通道功能。"
            }
        }
    }

    /**
     * Renders fetched FC modes like the Betaflight/INAV Configurator Modes/Auxiliary tab:
     * a state-colored mode info block (name + ON/OFF + inline alert selectors) above the
     * AUX channel / Min-Max / range slider body, adapted for narrow phone widths.
     */
    private fun renderFcModeRows() {
        if (!::fcModesContainer.isInitialized) return
        fcModesContainer.removeAllViews()
        fcModeRows.clear()
        val channels = currentChannelsForBaseline()
        for (rule in fcRules) {
            val card = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                setBackgroundResource(R.drawable.bg_inner)
                clipToOutline = true
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(8) }
            }

            // BF/INAV configurator info block: mode name + state, then inline alert selectors.
            val info = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(10), dp(7), dp(8), dp(7))
            }
            val infoText = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
            }
            val nameView = TextView(this).apply {
                text = rule.name
                textSize = 14f
                typeface = Typeface.DEFAULT_BOLD
                isSingleLine = true
                ellipsize = TextUtils.TruncateAt.END
                includeFontPadding = false
            }
            val stateView = TextView(this).apply {
                textSize = 10f
                typeface = Typeface.DEFAULT_BOLD
                letterSpacing = 0.06f
                includeFontPadding = false
            }
            infoText.addView(nameView)
            infoText.addView(stateView, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(2) })
            val kindSpinner = fcAlertSpinner(
                FcAlertKind.entries.map { it.label },
                rule.alertKind.ordinal,
                widthDp = 56
            )
            val timingSpinner = fcAlertSpinner(
                FcAlertTiming.entries.map { it.label },
                rule.alertTiming.ordinal,
                widthDp = 48
            )
            val styleSpinner = fcAlertSpinner(
                FcModeAudioPreset.entries.map { it.label },
                rule.alertStyle.ordinal,
                widthDp = 74
            )
            info.addView(infoText)
            info.addView(kindSpinner)
            info.addView(timingSpinner)
            info.addView(styleSpinner)
            card.addView(info)

            // Range body: AUX select box, Min/Max, BF-style slider and pips.
            val body = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(dp(10), dp(8), dp(10), dp(8))
            }
            val meta = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            val auxBox = TextView(this).apply {
                text = "AUX ${rule.auxIndex + 1}"
                textSize = 11f
                typeface = Typeface.DEFAULT_BOLD
                setTextColor(getColor(R.color.text_primary))
                includeFontPadding = false
                setPadding(dp(8), dp(4), dp(8), dp(4))
                background = roundedBg(getColor(R.color.bg_input), dp(6).toFloat(), getColor(R.color.border))
            }
            meta.addView(auxBox)
            meta.addView(TextView(this).apply {
                text = "CH${rule.channel}"
                textSize = 10f
                setTextColor(getColor(R.color.text_muted))
                includeFontPadding = false
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { marginStart = dp(5) }
            })
            meta.addView(View(this), LinearLayout.LayoutParams(0, 1, 1f))
            val minView = limitText("Min: ", rule.startUs)
            val maxView = limitText("Max: ", rule.endUs).apply {
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { marginStart = dp(9) }
            }
            meta.addView(minView)
            meta.addView(maxView)
            body.addView(meta)

            val rangeBar = ModeRangeBarView(this).apply {
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(2) }
                setRange(rule.startUs, rule.endUs)
                contentDescription = "${rule.name} ${rule.rangeText}"
            }
            body.addView(rangeBar)
            card.addView(body)
            fcModesContainer.addView(card)

            val holder = FcModeRowHolder(
                rule, info, nameView, stateView, kindSpinner, timingSpinner, styleSpinner,
                rangeBar, minView, maxView
            )
            kindSpinner.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onNothingSelected(parent: AdapterView<*>?) {}
                override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                    val kind = FcAlertKind.entries.getOrNull(position) ?: return
                    if (kind == holder.rule.alertKind) return
                    applyFcRuleControls(holder, kind = kind, timing = holder.rule.alertTiming, style = holder.rule.alertStyle)
                }
            }
            timingSpinner.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onNothingSelected(parent: AdapterView<*>?) {}
                override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                    val timing = FcAlertTiming.entries.getOrNull(position) ?: return
                    if (timing == holder.rule.alertTiming) return
                    applyFcRuleControls(holder, kind = holder.rule.alertKind, timing = timing, style = holder.rule.alertStyle)
                }
            }
            styleSpinner.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onNothingSelected(parent: AdapterView<*>?) {}
                override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                    val style = FcModeAudioPreset.entries.getOrNull(position) ?: return
                    if (style == holder.rule.alertStyle) return
                    applyFcRuleControls(holder, kind = holder.rule.alertKind, timing = holder.rule.alertTiming, style = style)
                }
            }
            rangeBar.onRangeChangeListener = object : ModeRangeBarView.OnRangeChangeListener {
                override fun onRangeChanged(startUs: Int, endUs: Int, finished: Boolean) {
                    applyFcRuleRange(holder, startUs, endUs, finished)
                }
            }
            applyFcModeRowState(holder, channels, force = true)
            fcModeRows.add(holder)
        }
    }

    private fun fcAlertSpinner(labels: List<String>, selected: Int, widthDp: Int): Spinner {
        val adapter = ArrayAdapter(this, R.layout.item_spinner_compact, android.R.id.text1, labels)
        adapter.setDropDownViewResource(R.layout.item_spinner_dropdown)
        return Spinner(this).apply {
            this.adapter = adapter
            background = getDrawable(R.drawable.bg_input)
            setPopupBackgroundDrawable(android.graphics.drawable.ColorDrawable(getColor(R.color.bg_card)))
            setGravity(Gravity.CENTER_VERTICAL)
            layoutParams = LinearLayout.LayoutParams(dp(widthDp), dp(32)).apply { marginStart = dp(6) }
            setSelection(selected, false)
        }
    }

    /** Inline selector change: keep the row in place and reset the alert baseline silently. */
    private fun applyFcRuleControls(
        holder: FcModeRowHolder,
        kind: FcAlertKind,
        timing: FcAlertTiming,
        style: FcModeAudioPreset
    ) {
        val old = holder.rule
        val base = old.copy(alertKind = kind, alertTiming = timing, enabled = true)
        val updated = if (style != old.alertStyle) base.withAudioPreset(style) else base
        if (updated == old) return
        holder.rule = updated
        fcRules = fcRules.map { rule -> if (sameFcRule(rule, old)) updated else rule }
        fcPrefs.saveRules(fcRules)
        applyFcRulesToEngine()
        applyFcModeRowState(holder, currentChannelsForBaseline(), force = true)
    }

    /**
     * Orange range bar was dragged: update the local rule immediately, refresh Min/Max
     * and state highlights, and persist/rebaseline once the gesture ends.
     */
    private fun applyFcRuleRange(holder: FcModeRowHolder, startUs: Int, endUs: Int, finished: Boolean) {
        val old = holder.rule
        val updated = old.copy(
            startStep = FcModeRange.toStep(startUs),
            endStep = FcModeRange.toStep(endUs)
        )
        if (updated != old) {
            holder.rule = updated
            fcRules = fcRules.map { rule -> if (sameFcRule(rule, old)) updated else rule }
            setLimitText(holder.minView, "Min: ", updated.startUs)
            setLimitText(holder.maxView, "Max: ", updated.endUs)
            holder.rangeBar.contentDescription = "${updated.name} ${updated.rangeText}"
            applyFcModeRowState(holder, currentChannelsForBaseline(), force = true)
        }
        if (finished) {
            fcPrefs.saveRules(fcRules)
            applyFcRulesToEngine()
        }
    }

    private fun sameFcRule(a: FcModeRule, b: FcModeRule): Boolean =
        a.index == b.index && a.permanentId == b.permanentId && a.name == b.name

    private fun roundedBg(fill: Int, radius: Float, strokeColor: Int? = null): GradientDrawable =
        GradientDrawable().apply {
            shape = GradientDrawable.RECTANGLE
            cornerRadius = radius
            setColor(fill)
            if (strokeColor != null) setStroke(dp(1), strokeColor)
        }

    private fun roundedTopBg(fill: Int, radius: Float): GradientDrawable =
        GradientDrawable().apply {
            shape = GradientDrawable.RECTANGLE
            cornerRadii = floatArrayOf(radius, radius, radius, radius, 0f, 0f, 0f, 0f)
            setColor(fill)
        }

    private fun buildLimitText(prefix: String, value: Int): CharSequence =
        SpannableStringBuilder().apply {
            append(prefix)
            val start = length
            append(value.toString())
            setSpan(ForegroundColorSpan(getColor(R.color.text_primary)), start, length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            setSpan(StyleSpan(Typeface.BOLD), start, length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        }

    private fun setLimitText(view: TextView, prefix: String, value: Int) {
        view.text = buildLimitText(prefix, value)
    }

    private fun limitText(prefix: String, value: Int): TextView = TextView(this).apply {
        text = buildLimitText(prefix, value)
        textSize = 11f
        setTextColor(getColor(R.color.text_secondary))
        includeFontPadding = false
    }

    private fun updateFcModeLiveIndicators(t: Telemetry) {
        if (fcModeRows.isEmpty()) return
        val ready = t.channelsValid && !t.isConfigMode && t.elrsValid && t.elrsConnected
        applyFcModeLiveChannels(if (ready) t.channels else null)
    }

    private fun applyFcModeLiveChannels(channels: List<Int>?) {
        if (fcModeRows.isEmpty()) return
        for (holder in fcModeRows) applyFcModeRowState(holder, channels)
    }

    private fun applyFcModeRowState(holder: FcModeRowHolder, channels: List<Int>?, force: Boolean = false) {
        val active: Boolean? = channels?.let { holder.rule.isActive(it) }
        val live = channels != null
        val enabled = holder.rule.enabled
        val channelUs = channels?.let { holder.rule.channelUs(it) }
        if (!force && holder.lastLive == live && holder.lastActive == active && holder.lastEnabled == enabled) {
            holder.rangeBar.setChannelUs(channelUs)
            return
        }
        holder.lastLive = live
        holder.lastActive = active
        holder.lastEnabled = enabled
        holder.rangeBar.setChannelUs(channelUs)

        val infoBg: Int
        val nameColor: Int
        val stateColor: Int
        val stateText: String
        when {
            !enabled -> {
                infoBg = Color.parseColor("#FF3A1E23")
                nameColor = getColor(R.color.text_primary)
                stateColor = Color.parseColor("#FFFF9EA2")
                stateText = when (active) {
                    true -> "ON · 播报关闭"
                    false -> "OFF · 播报关闭"
                    null -> "播报关闭"
                }
            }
            active == true -> {
                infoBg = getColor(R.color.accent)
                nameColor = getColor(R.color.on_accent)
                stateColor = Color.parseColor("#FF2B1200")
                stateText = "ON"
            }
            else -> {
                infoBg = Color.parseColor("#FF1B2A3B")
                nameColor = getColor(R.color.text_primary)
                stateColor = getColor(R.color.text_secondary)
                stateText = if (active == false) "OFF" else "—"
            }
        }
        holder.info.background = roundedTopBg(infoBg, dp(10).toFloat())
        holder.name.setTextColor(nameColor)
        holder.state.text = stateText
        holder.state.setTextColor(stateColor)
    }

    /** Quick audio preset: rewrites every rule's style and clip IDs; editing stays unlocked. */
    private fun applyFcModePreset(preset: FcModeAudioPreset) {
        if (fcRules.isEmpty()) {
            toast("请先读取 FC 功能")
            return
        }
        fcRules = FcModeRule.applyAudioPreset(fcRules, preset)
        fcPrefs.saveRules(fcRules)
        applyFcRulesToEngine()
        renderFcModeRows()
        updateFcUi()
        toast("已批量设置为“${preset.label}”，仍可逐个编辑")
    }

    /** One-shot restore of every draggable trigger range to the values read from the FC. */
    private fun resetFcRangesToDefault() {
        if (fcRules.isEmpty()) {
            toast("请先读取 FC 功能")
            return
        }
        if (fcRules.all { it.isRangeDefault }) {
            toast("触发范围已与 FC 一致")
            return
        }
        fcRules = FcModeRule.resetRangesToFc(fcRules)
        fcPrefs.saveRules(fcRules)
        applyFcRulesToEngine()
        renderFcModeRows()
        updateFcUi()
        toast("已将全部触发范围恢复为 FC 设置")
    }

    // =============================================================================================
    // Voice alerts
    // =============================================================================================

    private fun handleAlerts(alerts: List<String>) {
        if (alerts.isEmpty()) return
        for (id in alerts) voice.playAlertId(id, engine.repeatCountFor(id))
        updateAlertLine()
    }

    private fun alertLabel(id: String): String = when (id) {
        AlertIds.MODULE_LOST -> "模块离线"
        AlertIds.TELEMETRY_LOST -> "遥测丢失"
        AlertIds.CRITICAL_BATTERY -> "电量严重不足"
        AlertIds.LINK_LOST -> "链路丢失"
        AlertIds.GPS_LOST -> "GPS 丢失"
        AlertIds.LOW_BATTERY -> "电量低"
        AlertIds.LOW_RSSI -> "RSSI 偏低"
        AlertIds.LOW_LQ -> "LQ 偏低"
        else -> id
    }

    private fun updateAlertLine() {
        if (!::tvAlertLine.isInitialized) return
        val prefix = if (muted) "语音告警：已静音" else "语音告警：开启"
        val active = engine.activeAlertIds()
        if (active.isEmpty()) {
            tvAlertLine.text = "$prefix · 当前无告警"
            tvAlertLine.setTextColor(getColor(R.color.text_muted))
        } else {
            tvAlertLine.text = "$prefix · 当前告警：${active.joinToString("、") { alertLabel(it) }}"
            tvAlertLine.setTextColor(getColor(R.color.warn))
        }
    }

    private fun updateMuteUi() {
        btnMute.text = if (muted) "告警 静音" else "告警 开"
        btnMute.alpha = if (muted) 0.65f else 1f
    }

    // =============================================================================================
    // UI state renderers
    // =============================================================================================

    private fun updateConnectionUi() {
        // state chip
        val (stateText, tone) = when (bleState) {
            BleState.UNAVAILABLE -> "不支持 BLE" to Ui.Tone.DANGER
            BleState.BLUETOOTH_OFF -> "蓝牙未开启" to Ui.Tone.WARN
            BleState.IDLE -> "未连接" to Ui.Tone.NEUTRAL
            BleState.SCANNING -> "扫描中…" to Ui.Tone.INFO
            BleState.CONNECTING -> "连接中…" to Ui.Tone.INFO
            BleState.DISCOVERING -> "发现服务…" to Ui.Tone.INFO
            BleState.CONFIGURING -> "启用通知…" to Ui.Tone.INFO
            BleState.READY -> "已连接" to Ui.Tone.OK
            BleState.RETRY_WAIT -> "重连中…" to Ui.Tone.WARN
            BleState.DISCONNECTED -> "未连接" to Ui.Tone.NEUTRAL
        }
        Ui.applyChip(tvBleState, stateText, tone)

        btnScan.text = if (bleState == BleState.SCANNING) "停止" else "扫描"
        val connectedLike = bleState == BleState.CONNECTING || bleState == BleState.DISCOVERING ||
            bleState == BleState.CONFIGURING || bleState == BleState.READY || bleState == BleState.RETRY_WAIT
        btnConnect.text = if (connectedLike) "断开" else "连接"
        btnConnect.isEnabled = connectedLike || scanEntries.isNotEmpty()
        btnAuth.isEnabled = bleState != BleState.UNAVAILABLE

        updateConnectionInfoUi()
        updateConfigUi()
    }

    private fun updateConnectionInfoUi() {
        val address = ble.lastDevice?.address
        tvDeviceName.text = when {
            address == null -> "—"
            bleState == BleState.READY -> "${ProtocolConstants.DEVICE_NAME} · $address"
            else -> "${ProtocolConstants.DEVICE_NAME} · $address（${bleDetail.ifEmpty { stateLabel() }}）"
        }

        val status = lastStatus
        tvModuleInfo.text = when {
            bleState != BleState.READY -> "—"
            status == null -> "等待 STATUS…"
            status.deviceInfoReady || status.moduleName.isNotEmpty() -> {
                val name = status.moduleName.ifEmpty { "未命名模块" }
                "$name · FW ${status.moduleFwVersion}"
            }
            else -> "模块未连接 / 信息未就绪"
        }
        tvHelperFw.text = when {
            bleState != BleState.READY -> "Helper 固件 — · 协议 —"
            pong != null -> "Helper 固件 ${pong!!.fwVersion} · 协议 v${pong!!.protocolVersion} · MTU $effectiveMtu"
            else -> "Helper 固件 — · 协议 — · MTU $effectiveMtu"
        }

        // mode chip
        when {
            bleState != BleState.READY -> Ui.applyChip(tvModeChip, "未知模式", Ui.Tone.NEUTRAL)
            currentMode == 1 -> Ui.applyChip(tvModeChip, "配置模式 · RC 正常", Ui.Tone.ACCENT)
            else -> Ui.applyChip(tvModeChip, "监控模式 · RC 转发", Ui.Tone.OK)
        }
        // auth chip
        when {
            bleState != BleState.READY -> Ui.applyChip(tvAuthChip, "未认证", Ui.Tone.NEUTRAL)
            authenticated -> Ui.applyChip(tvAuthChip, "已认证", Ui.Tone.OK)
            lastAuthError != null -> Ui.applyChip(tvAuthChip, "认证失败：$lastAuthError", Ui.Tone.DANGER)
            else -> Ui.applyChip(tvAuthChip, "未认证", Ui.Tone.WARN)
        }
        // BLE config ownership chip
        if (bleState == BleState.READY && lastStatus?.bleOwnsConfig == true) {
            tvOwnChip.visibility = View.VISIBLE
            Ui.applyChip(tvOwnChip, "BLE 占用配置", Ui.Tone.ACCENT)
        } else {
            tvOwnChip.visibility = View.GONE
        }
        // capabilities
        val p = pong
        tvCapabilities.text = if (p == null) {
            "—"
        } else {
            "遥测${mark(p.supportsTelemetry)} · 读参${mark(p.supportsParamRead)} · 写参${mark(p.supportsParamWrite)} · 配置${mark(p.supportsConfigMode)} · 重载${mark(p.supportsReloadParams)} · FC${mark(p.supportsFcModes)} · 大分片${mark(p.supportsLargeChunks)} · 模型ID${mark(p.supportsModelIdWrite)}"
        }
        updateFcUi()
    }

    private fun mark(supported: Boolean): String = if (supported) "✓" else "✗"

    private fun stateLabel(): String = when (bleState) {
        BleState.CONNECTING -> "连接中"
        BleState.DISCOVERING -> "发现服务"
        BleState.CONFIGURING -> "启用通知"
        BleState.RETRY_WAIT -> "等待重连"
        else -> "未连接"
    }

    private fun updateConfigUi() {
        // mode chip
        when {
            bleState != BleState.READY -> Ui.applyChip(tvConfigModeChip, "未连接", Ui.Tone.NEUTRAL)
            currentMode == 1 -> Ui.applyChip(tvConfigModeChip, "配置模式", Ui.Tone.ACCENT)
            else -> Ui.applyChip(tvConfigModeChip, "监控模式", Ui.Tone.OK)
        }
        // hint
        tvConfigHint.text = when {
            bleState != BleState.READY -> "连接设备并完成 PIN 认证后，可进入配置模式。配置模式下 RC 转发保持正常，参数读写通过转发空隙完成。"
            !authenticated -> "请先输入 PIN 并点击“认证 / 重连”。配置模式不会中断 RC 转发，断开连接或长时间无操作会自动退出配置。"
            currentMode == 1 -> "配置模式中：RC 转发保持正常。固件在断开连接或 60 秒无认证请求时自动退出配置；本应用每 2 秒轮询以保持会话。"
            else -> "监控模式：RC 转发正常。点击“进入配置模式”会弹出确认，确认后即可读写模块参数，RC 转发保持正常。"
        }
        // status text: override or derived
        val overrideText = configOverride
        val overrideIsError = configOverrideIsError
        val derived: String = when {
            bleState != BleState.READY -> when (bleState) {
                BleState.RETRY_WAIT -> "连接中断，正在自动重连…（固件会自动退出配置模式；RC 转发不受影响）"
                BleState.CONNECTING, BleState.DISCOVERING, BleState.CONFIGURING -> "正在建立连接…"
                else -> "尚未连接设备。"
            }
            !authenticated -> "未认证：请输入 PIN 并点击“认证 / 重连”。"
            currentMode == 1 -> when {
                paramsState == ParamsState.LOADING || fetchingParams -> "配置模式：RC 转发保持正常；正在读取参数…"
                paramsState == ParamsState.ERROR -> "配置模式：参数读取失败，可点击“重载参数”重试。"
                !paramsLoadedFlag -> "配置模式：RC 转发保持正常，正在等待固件加载参数树（params_loaded）…"
                paramsState == ParamsState.LOADED -> "配置模式：RC 转发保持正常；参数已加载（${descriptors.size} 项）。"
                else -> "配置模式：RC 转发保持正常，已收到 params_loaded，准备读取参数…"
            }
            else -> "监控模式：RC 转发正常；参数列表仅在配置模式下读取。"
        }
        tvConfigStatus.text = overrideText ?: derived
        tvConfigStatus.setTextColor(
            if (overrideText != null && overrideIsError) getColor(R.color.danger)
            else if (overrideText != null) getColor(R.color.text_primary)
            else if (derived.contains("失败") || derived.contains("未认证") && bleState == BleState.READY) getColor(R.color.warn)
            else getColor(R.color.text_primary)
        )
        // buttons
        btnEnterConfig.isEnabled = bleState == BleState.READY && authenticated && currentMode == 0
        btnExitConfig.isEnabled = bleState == BleState.READY && authenticated && currentMode == 1
        btnReloadParams.isEnabled = bleState == BleState.READY && authenticated && currentMode == 1 && paramsLoadedFlag

        tvParamsMeta.text = "参数已加载: ${if (paramsLoadedFlag) "是" else "否"} · 数量: ${
            if (bleState == BleState.READY) paramCount.toString() else "--"
        } · 修订: ${if (paramsRevision >= 0) paramsRevision.toString() else "--"} · 已读取: ${if (paramsState == ParamsState.LOADED) descriptors.size else 0}"
    }

    private fun updateParamsStatusUi() {
        val loading = paramsState == ParamsState.LOADING && fetchingParams
        pbParams.visibility = if (loading) View.VISIBLE else View.GONE

        val overrideText = paramOverrideText
        val overrideIsError = paramOverrideIsError
        val text: String
        val isError: Boolean
        if (overrideText != null) {
            text = overrideText
            isError = overrideIsError
        } else {
            when (paramsState) {
                ParamsState.LOADING -> {
                    val shownIndex = fetchDoneCount.coerceAtMost(fetchCount.coerceAtLeast(1))
                    text = "正在读取参数 $shownIndex/$fetchCount…"
                    isError = false
                }
                ParamsState.ERROR -> {
                    text = "${paramsError ?: "读取参数失败"}（约 ${PARAM_RETRY_DELAY_MS / 1000} 秒后自动重试，或点击“重载参数”）"
                    isError = true
                }
                ParamsState.LOADED -> {
                    text = if (descriptors.isEmpty()) "固件报告参数树为空（0 项）。"
                    else "已加载 ${descriptors.size} 个字段 · 修订 $loadedRevision · 点击“编辑/执行”或下拉选项修改，写入后自动回读。"
                    isError = false
                }
                ParamsState.NOT_LOADED -> when {
                    bleState != BleState.READY -> { text = "认证并进入配置模式后自动读取参数。"; isError = false }
                    !authenticated -> { text = "需要先完成 PIN 认证，然后进入配置模式。"; isError = false }
                    currentMode != 1 -> { text = "当前为监控模式；进入配置模式后将自动读取参数。"; isError = false }
                    reloadRequested -> { text = "固件正在重载参数树，等待 params_loaded…"; isError = false }
                    !paramsLoadedFlag -> { text = "配置模式：等待固件加载参数树（params_loaded）…"; isError = false }
                    else -> { text = "准备读取参数…"; isError = false }
                }
            }
        }
        tvParamStatus.text = text
        tvParamStatus.setTextColor(
            when {
                isError -> getColor(R.color.danger)
                paramsState == ParamsState.LOADED && descriptors.isNotEmpty() -> getColor(R.color.text_secondary)
                else -> getColor(R.color.text_secondary)
            }
        )

        // empty placeholder
        val hasRows = rowHolders.isNotEmpty()
        if (hasRows) {
            tvParamsEmpty.visibility = View.GONE
        } else {
            tvParamsEmpty.visibility = View.VISIBLE
            tvParamsEmpty.text = when {
                paramsState == ParamsState.LOADING -> "正在读取参数…"
                paramsState == ParamsState.ERROR -> "读取参数失败：${paramsError ?: "未知错误"}"
                paramsState == ParamsState.LOADED -> "参数树为空（0 项）。"
                reloadRequested -> "固件正在重载参数树，等待 params_loaded…"
                bleState != BleState.READY -> "尚无参数。请先连接设备并完成认证。"
                !authenticated -> "需要先完成 PIN 认证。"
                currentMode != 1 -> "监控模式下不读取参数；进入配置模式后自动加载。"
                !paramsLoadedFlag -> "配置模式中：等待固件加载参数（params_loaded）…"
                else -> "准备读取参数…"
            }
            tvParamsEmpty.setTextColor(
                if (paramsState == ParamsState.ERROR) getColor(R.color.danger) else getColor(R.color.text_muted)
            )
        }
    }

    // =============================================================================================
    // Small helpers
    // =============================================================================================

    private fun now(): Long = SystemClock.elapsedRealtime()

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density + 0.5f).toInt()

    private fun toast(message: String) {
        if (!destroyed) Toast.makeText(this, message, Toast.LENGTH_SHORT).show()
    }

    private fun fmt1(v: Double): String = String.format(Locale.US, "%.1f", v)

    private fun fmt2(v: Double): String = String.format(Locale.US, "%.2f", v)

    private fun failureText(reason: RequestOutcome.FailureReason): String = when (reason) {
        RequestOutcome.FailureReason.TIMEOUT -> "请求超时（3 秒）"
        RequestOutcome.FailureReason.DISCONNECTED -> "连接已断开"
        RequestOutcome.FailureReason.SEND_FAILED -> "BLE 写入失败"
    }

    private fun paramErrorText(status: Int): String = when (ParamStatus.fromCode(status)) {
        ParamStatus.AUTH_REQUIRED -> "需要先认证（AUTH_REQUIRED）"
        ParamStatus.NOT_CONFIG -> "未进入配置模式（NOT_CONFIG）"
        ParamStatus.NOT_LOADED -> "参数尚未加载完成（NOT_LOADED）"
        ParamStatus.NOT_FOUND -> "字段不存在（NOT_FOUND）"
        ParamStatus.BAD_ARGS -> "参数错误（BAD_ARGS）"
        ParamStatus.OK -> "状态异常"
        null -> "未知状态码 $status"
    }

    companion object {
        private const val REQ_BLE_PERMISSIONS = 1001
        private const val REQ_ENABLE_BLUETOOTH = 1002
        private const val MAX_PARAMS = 64
        private const val MAX_FIELD_RETRIES = 3
        private const val SYNTH_MODEL_ID_FIELD = -1
        private const val SYNTH_BIND_PHRASE_FIELD = -2
        private const val KEY_BIND_PHRASE_LAST = "bind_phrase_last"
        private const val UI_TICK_MS = 250L
        private const val FAST_POLL_MS = 100L
        private const val UID_POLL_RETRY_MS = 400L
        private const val UID_MAX_RETRIES = 25
        private const val UID_REBOOT_DELAY_MS = 1_500L
        private const val TELEMETRY_STALE_MS = 2_000L
        private const val PARAM_RETRY_DELAY_MS = 5_000L
        private const val PARAM_FETCH_WINDOW = 4
        private const val PARAM_FIELD_RETRY_DELAY_MS = 180L
        private const val FC_AUTO_RETRIES = 2
        private const val FC_REQUEST_RETRIES = 3
        private const val FC_RETRY_DELAY_MS = 700L
    }
}

/**
 * Caps input to [maxBytes] UTF-8 bytes. [InputFilter.LengthFilter] counts UTF-16
 * code units, which lets multi-byte characters exceed the binding-phrase limit.
 * An over-long insertion is trimmed on a code-point boundary to the remaining budget.
 */
private class Utf8ByteLimitFilter(private val maxBytes: Int) : InputFilter {
    override fun filter(
        source: CharSequence,
        start: Int,
        end: Int,
        dest: Spanned,
        dstart: Int,
        dend: Int
    ): CharSequence? {
        val fixedBytes = (dest.subSequence(0, dstart).toString() + dest.subSequence(dend, dest.length).toString())
            .toByteArray(Charsets.UTF_8).size
        val insert = source.subSequence(start, end)
        if (fixedBytes + insert.toString().toByteArray(Charsets.UTF_8).size <= maxBytes) return null
        val budget = maxBytes - fixedBytes
        if (budget <= 0) return ""
        var used = 0
        var cut = 0
        while (cut < insert.length) {
            val codePoint = Character.codePointAt(insert, cut)
            val step = Character.charCount(codePoint)
            val bytes = String(Character.toChars(codePoint)).toByteArray(Charsets.UTF_8).size
            if (used + bytes > budget) break
            used += bytes
            cut += step
        }
        return insert.subSequence(0, cut)
    }
}
