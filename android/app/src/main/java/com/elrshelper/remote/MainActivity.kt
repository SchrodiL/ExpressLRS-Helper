package com.elrshelper.remote

import android.Manifest
import android.annotation.SuppressLint
import android.app.AlertDialog
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.content.pm.PackageManager
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Bundle
import android.provider.Settings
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
import com.elrshelper.remote.alert.AlertThresholds
import com.elrshelper.remote.alert.FcAlertKind
import com.elrshelper.remote.alert.FcAlertTiming
import com.elrshelper.remote.alert.FcModeRange
import com.elrshelper.remote.alert.FcModeAlertEngine
import com.elrshelper.remote.alert.FcModeAudioPreset
import com.elrshelper.remote.alert.FcModeRule
import com.elrshelper.remote.ble.BleClient
import com.elrshelper.remote.ble.BleState
import com.elrshelper.remote.ble.ScanEntry
import com.elrshelper.remote.protocol.AuthorizedPeer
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
import com.elrshelper.remote.protocol.ManageCodec
import com.elrshelper.remote.protocol.ManageStatus
import com.elrshelper.remote.protocol.ModelIdStatus
import com.elrshelper.remote.protocol.Opcodes
import com.elrshelper.remote.protocol.ParamCodec
import com.elrshelper.remote.protocol.ParamDescriptor
import com.elrshelper.remote.protocol.ParamResponse
import com.elrshelper.remote.protocol.ParamResponseCodec
import com.elrshelper.remote.protocol.ParamStatus
import com.elrshelper.remote.protocol.ParamType
import com.elrshelper.remote.protocol.PairCodec
import com.elrshelper.remote.protocol.PairPhase
import com.elrshelper.remote.protocol.PairState
import com.elrshelper.remote.protocol.PairStatus
import com.elrshelper.remote.protocol.Pong
import com.elrshelper.remote.protocol.PongCodec
import com.elrshelper.remote.protocol.ProfileApplyError
import com.elrshelper.remote.protocol.ProfileApplyStartStatus
import com.elrshelper.remote.protocol.ProfileApplyState
import com.elrshelper.remote.protocol.ProfileApplyStatus
import com.elrshelper.remote.protocol.ProfileRequestStatus
import com.elrshelper.remote.protocol.ProfileSaveStatus
import com.elrshelper.remote.protocol.ProfileSlotInfo
import com.elrshelper.remote.protocol.ProfileStatusResponse
import com.elrshelper.remote.protocol.ProfilesCodec
import com.elrshelper.remote.protocol.ProfilesResponse
import com.elrshelper.remote.protocol.ProtocolConstants
import com.elrshelper.remote.protocol.ProtocolController
import com.elrshelper.remote.protocol.ProtocolScheduler
import com.elrshelper.remote.protocol.ReloadStatus
import com.elrshelper.remote.protocol.RfModeCodec
import com.elrshelper.remote.protocol.RequestOutcome
import com.elrshelper.remote.protocol.RequestPayloads
import com.elrshelper.remote.protocol.StatusByteCodec
import com.elrshelper.remote.protocol.StatusCodec
import com.elrshelper.remote.protocol.StatusInfo
import com.elrshelper.remote.protocol.Telemetry
import com.elrshelper.remote.protocol.TelemetryCodec
import com.elrshelper.remote.protocol.ThemeCodec
import com.elrshelper.remote.protocol.WriteStatus
import com.elrshelper.remote.settings.AlertPrefs
import com.elrshelper.remote.settings.AppPrefs
import com.elrshelper.remote.settings.FcConfigMeta
import com.elrshelper.remote.settings.FcModePrefs
import com.elrshelper.remote.ui.AppTheme
import com.elrshelper.remote.ui.ChannelBarsView
import com.elrshelper.remote.ui.ConnectionManageDialog
import com.elrshelper.remote.ui.ModuleTheme
import com.elrshelper.remote.ui.ModeRangeBarView
import com.elrshelper.remote.ui.RippleChoiceDialog
import com.elrshelper.remote.ui.SegmentedBarView
import com.elrshelper.remote.ui.SettingsDialog
import com.elrshelper.remote.ui.Ui
import com.elrshelper.remote.ui.UpdateDialogs
import com.elrshelper.remote.update.AppVersion
import com.elrshelper.remote.update.UpdateFetchResult
import com.elrshelper.remote.update.UpdateRepository
import com.elrshelper.remote.update.UpdateVersions
import com.elrshelper.remote.vibration.VibrationPlayer
import com.elrshelper.remote.voice.VoiceClip
import com.elrshelper.remote.voice.VoiceLanguage
import com.elrshelper.remote.voice.VoicePlayer
import java.util.Locale
import java.util.TreeMap

/**
 * Single-activity BLE remote for ELRS Helper (protocol v1).
 * Uses only Android framework widgets (no AndroidX, no Compose, no TTS).
 * Network access is limited to update checks and the built-in Wi-Fi OTA flow.
 */
class MainActivity : android.app.Activity(), BleClient.Listener {

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(AppTheme.wrap(newBase))
    }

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
    private lateinit var btnAppSettings: Button

    // ---- views: connection ----
    private lateinit var tvBleState: TextView
    private lateinit var tvModuleInfo: TextView
    private lateinit var tvModeChip: TextView
    private lateinit var tvAuthChip: TextView
    private lateinit var spinnerDevices: Spinner
    private lateinit var btnScan: Button
    private lateinit var btnConnect: Button
    private lateinit var btnConnectionManage: Button
    private lateinit var tvConnMessage: TextView

    // ---- views: telemetry ----
    private lateinit var tvTelemetryChip: TextView
    private lateinit var tvAlertLine: TextView
    private lateinit var tvRssi1: TextView
    private lateinit var tvRssi2: TextView
    private lateinit var tvLq: TextView
    private lateinit var tvSnr: TextView
    private lateinit var tvAntenna: TextView
    private lateinit var tvRfMode: TextView
    private lateinit var tvTxPower: TextView
    private lateinit var tvDownlinkLq: TextView
    private lateinit var tvDownlinkRssi: TextView
    private lateinit var tvDownlinkSnr: TextView
    private lateinit var upLqBar: SegmentedBarView
    private lateinit var downLqBar: SegmentedBarView
    private lateinit var tvBatteryVoltage: TextView
    private lateinit var tvBatteryCurrent: TextView
    private lateinit var tvBatteryRemaining: TextView
    private lateinit var tvBatteryCells: TextView
    private lateinit var tvBatteryPerCell: TextView
    private lateinit var tvBatteryCapacity: TextView
    private lateinit var batteryBar: SegmentedBarView
    private lateinit var tvGpsLat: TextView
    private lateinit var tvGpsLon: TextView
    private lateinit var tvGpsSats: TextView
    private lateinit var tvGpsAlt: TextView
    private lateinit var tvGpsSpeed: TextView
    private lateinit var tvGpsHeading: TextView
    private lateinit var tvPitch: TextView
    private lateinit var tvRoll: TextView
    private lateinit var tvYaw: TextView
    private lateinit var tvFlightMode: TextView
    private lateinit var tvElrsLine: TextView
    private lateinit var channelBars: ChannelBarsView

    // ---- views: config ----
    private lateinit var tvConfigModeChip: TextView
    private lateinit var tvConfigStatus: TextView
    private lateinit var btnEnterConfig: Button
    private lateinit var btnExitConfig: Button

    // ---- views: parameters ----
    private lateinit var btnReloadParams: Button
    private lateinit var pbParams: ProgressBar
    private lateinit var tvParamStatus: TextView
    private lateinit var paramStatusRow: LinearLayout
    private lateinit var paramsContainer: LinearLayout

    // ---- views: parameter profile slots ----
    private lateinit var profileSection: LinearLayout
    private lateinit var profileStatusRow: LinearLayout
    private lateinit var pbProfile: ProgressBar
    private lateinit var tvProfileStatus: TextView
    private val profileSlotViews = ArrayList<TextView>()
    private val profileSaveButtons = ArrayList<Button>()
    private val profileApplyButtons = ArrayList<Button>()

    // ---- views: FC channel mode announcements ----
    private lateinit var tvFcChip: TextView
    private lateinit var spinnerFcLang: Spinner
    private lateinit var btnFcFetch: Button
    private lateinit var btnFcModeOnly: Button
    private lateinit var btnFcModeOnOff: Button
    private lateinit var btnFcDefault: Button
    private lateinit var pbFc: ProgressBar
    private lateinit var tvFcStatus: TextView
    private lateinit var fcStatusRow: LinearLayout
    private lateinit var fcModesContainer: LinearLayout

    // ---- core ----
    private lateinit var ble: BleClient
    private lateinit var controller: ProtocolController
    private lateinit var voice: VoicePlayer
    private lateinit var vibration: VibrationPlayer
    private lateinit var prefs: AlertPrefs
    private lateinit var appPrefs: AppPrefs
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

    // ---- app settings / update checks ----
    private var appliedTheme: String = AppPrefs.THEME_DARK
    private var activityResumed = false
    private var pendingAppUpdate: UpdateDialogs.AppUpdate? = null
    private var pendingModuleUpdate: UpdateDialogs.ModuleUpdate? = null
    private var updateDialog: AlertDialog? = null
    private var updateDialogKey: String? = null
    private var moduleUpdateCheckStarted = false
    private val otaHandoff = {
        if (!destroyed && bleState == BleState.READY && authenticated && currentMode == 1) {
            sendExitConfig()
        }
    }

    // ---- BLE / scan state ----
    private var bleState: BleState = BleState.IDLE
    private var scanEntries: List<ScanEntry> = emptyList()
    private var selectedAddress: String? = null
    private var deviceAdapter: ArrayAdapter<String>? = null
    private var spinnerSignature: String = ""
    private var autoConnectEntry: ScanEntry? = null
    private var autoConnectArmed = false
    private var autoConnectConsidered = false
    private var pendingPermissionAction: (() -> Unit)? = null
    private var permissionDialog: RippleChoiceDialog? = null
    private var permissionFlowActive = false
    private var permissionRequestInFlight = false
    private var pendingEnableBtAction: (() -> Unit)? = null
    private var initialScanDone = false
    private var effectiveMtu = ProtocolConstants.DEFAULT_MTU
    private var chunkNegotiated = false
    private var chunkNegotiateRetryCount = 0
    private var chunkNegotiateToken = 0

    // ---- protocol / session state ----
    private var authenticated = false
    private var paired = false              // this phone holds a token stored by the module
    private var readOnlyMode = false        // user chose read-only for this connection
    private var pairingSupported = false
    private var manageSupported = false
    private var pairHandshakeStarted = false
    private var unpairedPromptShown = false
    private var authorizedCount = 0
    private var pairSession = 0L
    private var pairCode = 0
    private var pairPollFailures = 0
    private var pairPollToken = 0
    private var clearPollFailures = 0
    private var clearPollToken = 0
    private var clearInFlight = false
    private var manageInfoToken = 0
    private var moduleTheme: ModuleTheme = ModuleTheme.DEFAULT
    private var unpairedDialog: RippleChoiceDialog? = null
    private var pairDialog: RippleChoiceDialog? = null
    private var unpairConfirmDialog: RippleChoiceDialog? = null
    private var clearConfirmDialog: RippleChoiceDialog? = null
    private var connectionManageDialog: ConnectionManageDialog? = null
    private var manageDeleteDialog: RippleChoiceDialog? = null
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

    // ---- module-stored parameter profile slots ----
    private var profileSlots: List<ProfileSlotInfo> =
        List(ProfilesCodec.SLOT_COUNT) { ProfileSlotInfo(false, 0, 0, "") }
    private var profilesLoaded = false
    private var profilesFetching = false
    private var profileFetchToken = 0
    private var profileOpToken = 0
    private var profileBusy = false
    private var profileApplying = false
    private var profileApplySlot: Int? = null
    private var profileApplyStartedAt = 0L
    private var profileStatusInFlight = false
    private var profileStatusRunnable: Runnable? = null
    private var profileStatusText: String? = null
    private var profileStatusIsError = false

    // ---- telemetry UI state ----
    private var lastTelemetry: Telemetry? = null
    private var lastTelemetryAtMs = 0L
    private var lastRenderedStale = false
    private var lastRenderWasStale = false
    private var lastRenderedTelemetry: Telemetry? = null
    private var lastRenderedThresholds: AlertThresholds? = null
    private var lastRenderedRfModeMajor = 0
    private val metricStates = HashMap<TextView, Pair<String, Int>>()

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
                updateTelemetryAgeChip(stale)
            }
            updateAlertLine()
            maybeShowUpdateDialog()
            handler.postDelayed(this, UI_TICK_MS)
        }
    }

    // =============================================================================================
    // Lifecycle
    // =============================================================================================

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        appPrefs = AppPrefs(this)
        appliedTheme = appPrefs.themeMode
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
        voice.setVolume(appPrefs.voiceVolumePercent / 100f)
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
        updateTelemetryAgeChip(false)
        updateAlertLine()
        updateConnectionUi()
        updateConfigUi()
        updateParamsStatusUi()

        handler.postDelayed(uiTick, UI_TICK_MS)

        if (!hasBlePermissions()) {
            permissionFlowActive = true
            setConnMessage("需要蓝牙权限", error = true)
            handler.post {
                if (!destroyed && !hasBlePermissions() && permissionDialog == null) {
                    showPermissionDialog(deniedOnce = false)
                }
            }
        } else {
            startInitialScanAfterPermissions()
        }

        UpdateDialogs.beforeStartOta = otaHandoff

        if (savedInstanceState == null && appPrefs.autoCheckApp) {
            autoCheckAppUpdate()
        }
    }

    /** Edge-to-edge transparent status bar with content inset clear of system bars. */
    private fun applySystemBarInsets() {
        AppTheme.applySystemBarInsets(this, findViewById(R.id.scrollRoot))
    }

    override fun onResume() {
        super.onResume()
        activityResumed = true
        if (appPrefs.themeMode != appliedTheme) {
            recreate()
            return
        }
        if (::voice.isInitialized) {
            voice.setVolume(appPrefs.voiceVolumePercent / 100f)
        }
        maybeShowUpdateDialog()
        if (!destroyed && permissionFlowActive && !permissionRequestInFlight) {
            if (hasBlePermissions()) {
                permissionFlowActive = false
                dismissPermissionDialog()
                startInitialScanAfterPermissions()
            } else if (permissionDialog == null) {
                showPermissionDialog(deniedOnce = true)
            }
        }
        if (!destroyed && bleState == BleState.BLUETOOTH_OFF && ble.isBluetoothEnabled()) {
            bleState = BleState.IDLE
            setConnMessage(null)
            updateConnectionUi()
        }
    }

    override fun onPause() {
        activityResumed = false
        super.onPause()
    }

    override fun onDestroy() {
        destroyed = true
        activityResumed = false
        permissionRequestInFlight = false
        permissionFlowActive = false
        dismissPermissionDialog()
        dismissUpdateDialogOnly()
        if (UpdateDialogs.beforeStartOta === otaHandoff) {
            UpdateDialogs.beforeStartOta = null
        }
        cancelPairingUi()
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
        permissionRequestInFlight = false
        val action = pendingPermissionAction
        pendingPermissionAction = null
        if (hasBlePermissions()) {
            permissionFlowActive = false
            dismissPermissionDialog()
            if (action != null) {
                action()
            } else {
                startInitialScanAfterPermissions()
            }
        } else {
            setConnMessage("未授予蓝牙权限", error = true)
            updateConnectionUi()
            if (action == null || permissionFlowActive) {
                permissionFlowActive = true
                handler.post {
                    if (!destroyed && !hasBlePermissions()) {
                        showPermissionDialog(deniedOnce = true)
                    }
                }
            } else {
                toast("需要蓝牙权限")
            }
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
            setConnMessage("蓝牙未开启", error = true)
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
        btnAppSettings = findViewById(R.id.btnAppSettings)

        tvBleState = findViewById(R.id.tvBleState)
        tvModuleInfo = findViewById(R.id.tvModuleInfo)
        tvModeChip = findViewById(R.id.tvModeChip)
        tvAuthChip = findViewById(R.id.tvAuthChip)
        spinnerDevices = findViewById(R.id.spinnerDevices)
        btnScan = findViewById(R.id.btnScan)
        btnConnect = findViewById(R.id.btnConnect)
        btnConnectionManage = findViewById(R.id.btnConnectionManage)
        tvConnMessage = findViewById(R.id.tvConnMessage)

        tvTelemetryChip = findViewById(R.id.tvTelemetryChip)
        tvAlertLine = findViewById(R.id.tvAlertLine)
        tvRssi1 = findViewById(R.id.tvRssi1)
        tvRssi2 = findViewById(R.id.tvRssi2)
        tvLq = findViewById(R.id.tvLq)
        tvSnr = findViewById(R.id.tvSnr)
        tvAntenna = findViewById(R.id.tvAntenna)
        tvRfMode = findViewById(R.id.tvRfMode)
        tvTxPower = findViewById(R.id.tvTxPower)
        tvDownlinkLq = findViewById(R.id.tvDownlinkLq)
        tvDownlinkRssi = findViewById(R.id.tvDownlinkRssi)
        tvDownlinkSnr = findViewById(R.id.tvDownlinkSnr)
        upLqBar = findViewById(R.id.upLqBar)
        downLqBar = findViewById(R.id.downLqBar)
        tvBatteryVoltage = findViewById(R.id.tvBatteryVoltage)
        tvBatteryCurrent = findViewById(R.id.tvBatteryCurrent)
        tvBatteryRemaining = findViewById(R.id.tvBatteryRemaining)
        tvBatteryCells = findViewById(R.id.tvBatteryCells)
        tvBatteryPerCell = findViewById(R.id.tvBatteryPerCell)
        tvBatteryCapacity = findViewById(R.id.tvBatteryCapacity)
        batteryBar = findViewById(R.id.batteryBar)
        tvGpsLat = findViewById(R.id.tvGpsLat)
        tvGpsLon = findViewById(R.id.tvGpsLon)
        tvGpsSats = findViewById(R.id.tvGpsSats)
        tvGpsAlt = findViewById(R.id.tvGpsAlt)
        tvGpsSpeed = findViewById(R.id.tvGpsSpeed)
        tvGpsHeading = findViewById(R.id.tvGpsHeading)
        tvPitch = findViewById(R.id.tvPitch)
        tvRoll = findViewById(R.id.tvRoll)
        tvYaw = findViewById(R.id.tvYaw)
        tvFlightMode = findViewById(R.id.tvFlightMode)
        tvElrsLine = findViewById(R.id.tvElrsLine)
        channelBars = findViewById(R.id.channelBars)

        tvConfigModeChip = findViewById(R.id.tvConfigModeChip)
        tvConfigStatus = findViewById(R.id.tvConfigStatus)
        btnEnterConfig = findViewById(R.id.btnEnterConfig)
        btnExitConfig = findViewById(R.id.btnExitConfig)

        btnReloadParams = findViewById(R.id.btnReloadParams)
        pbParams = findViewById(R.id.pbParams)
        tvParamStatus = findViewById(R.id.tvParamStatus)
        paramStatusRow = findViewById(R.id.paramStatusRow)
        paramsContainer = findViewById(R.id.paramsContainer)

        profileSection = findViewById(R.id.profileSection)
        profileStatusRow = findViewById(R.id.profileStatusRow)
        pbProfile = findViewById(R.id.pbProfile)
        tvProfileStatus = findViewById(R.id.tvProfileStatus)
        profileSlotViews.clear()
        profileSaveButtons.clear()
        profileApplyButtons.clear()
        profileSlotViews.add(findViewById(R.id.tvProfileSlot0))
        profileSlotViews.add(findViewById(R.id.tvProfileSlot1))
        profileSlotViews.add(findViewById(R.id.tvProfileSlot2))
        profileSaveButtons.add(findViewById(R.id.btnProfileSave0))
        profileSaveButtons.add(findViewById(R.id.btnProfileSave1))
        profileSaveButtons.add(findViewById(R.id.btnProfileSave2))
        profileApplyButtons.add(findViewById(R.id.btnProfileApply0))
        profileApplyButtons.add(findViewById(R.id.btnProfileApply1))
        profileApplyButtons.add(findViewById(R.id.btnProfileApply2))

        tvFcChip = findViewById(R.id.tvFcChip)
        spinnerFcLang = findViewById(R.id.spinnerFcLang)
        btnFcFetch = findViewById(R.id.btnFcFetch)
        btnFcModeOnly = findViewById(R.id.btnFcModeOnly)
        btnFcModeOnOff = findViewById(R.id.btnFcModeOnOff)
        btnFcDefault = findViewById(R.id.btnFcDefault)
        pbFc = findViewById(R.id.pbFc)
        tvFcStatus = findViewById(R.id.tvFcStatus)
        fcStatusRow = findViewById(R.id.fcStatusRow)
        fcModesContainer = findViewById(R.id.fcModesContainer)
    }

    private fun setupHeader() {
        btnMute.setOnClickListener {
            muted = !muted
            prefs.muted = muted
            voice.setMuted(muted)
            vibration.setEnabled(!muted)
            updateMuteUi()
            updateAlertLine()
            toast(if (muted) "已静音" else "已开启")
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
        btnAppSettings.setOnClickListener {
            val currentPong = pong?.takeIf { bleState == BleState.READY }
            val intent = Intent(this, AppSettingsActivity::class.java).apply {
                putExtra(AppSettingsActivity.EXTRA_MODULE_CONNECTED, currentPong != null)
                if (currentPong != null) {
                    putExtra(AppSettingsActivity.EXTRA_MODULE_VERSION, currentPong.fwVersion)
                }
            }
            startActivity(intent)
        }
    }

    // =============================================================================================
    // App settings / update checks
    // =============================================================================================

    private fun autoCheckAppUpdate() {
        val current = AppVersion.name(this)
        UpdateRepository.fetch(force = false) { result ->
            if (destroyed || result !is UpdateFetchResult.Success) return@fetch
            if (!appPrefs.autoCheckApp) return@fetch
            val manifest = result.manifest
            if (!UpdateVersions.isNewer(manifest.app.versionName, current)) return@fetch
            pendingAppUpdate = if (pendingAppUpdate == null) {
                UpdateDialogs.AppUpdate(current, manifest.app)
            } else {
                pendingAppUpdate
            }
            maybeShowUpdateDialog()
        }
    }

    /** Once per connection, when enabled, check the connected module firmware version. */
    private fun maybeAutoCheckModuleUpdate(fwVersion: String) {
        if (moduleUpdateCheckStarted) return
        if (!appPrefs.autoCheckModule) return
        val current = fwVersion.trim()
        if (current.isEmpty()) return
        moduleUpdateCheckStarted = true
        UpdateRepository.fetch(force = false) { result ->
            if (destroyed || result !is UpdateFetchResult.Success) return@fetch
            if (!appPrefs.autoCheckModule) return@fetch
            if (bleState != BleState.READY) return@fetch
            if (pong?.fwVersion != current) return@fetch
            val manifest = result.manifest
            if (!UpdateVersions.isNewer(manifest.module.version, current)) return@fetch
            pendingModuleUpdate = if (pendingModuleUpdate == null) {
                UpdateDialogs.ModuleUpdate(current, manifest.module)
            } else {
                pendingModuleUpdate
            }
            maybeShowUpdateDialog()
        }
    }

    private fun updateDialogBlocked(): Boolean =
        permissionDialog != null ||
            permissionRequestInFlight ||
            (permissionFlowActive && !hasBlePermissions()) ||
            // Let the initial pairing/authorization prompt settle before covering it.
            (pairingSupported && !paired && !readOnlyMode) ||
            unpairedDialog != null ||
            pairDialog != null ||
            unpairConfirmDialog != null ||
            clearConfirmDialog != null ||
            connectionManageDialog != null ||
            manageDeleteDialog != null

    /** Show one merged dialog when APP and/or module updates are pending. */
    private fun maybeShowUpdateDialog() {
        if (destroyed || !activityResumed) return
        if (updateDialogBlocked()) return
        val app = pendingAppUpdate
        val module = pendingModuleUpdate
        if (app == null && module == null) return
        val key = "${app?.latest?.versionName.orEmpty()}|${module?.latest?.version.orEmpty()}"
        if (updateDialog != null && updateDialogKey == key) return
        dismissUpdateDialogOnly()
        val dialog = UpdateDialogs.create(this, app, module) ?: return
        updateDialog = dialog
        updateDialogKey = key
        dialog.setOnDismissListener {
            if (updateDialog === dialog) {
                updateDialog = null
                updateDialogKey = null
                pendingAppUpdate = null
                pendingModuleUpdate = null
            }
        }
        dialog.show()
        Ui.styleDialogButtons(dialog)
    }

    /** Dismiss the current update dialog without discarding pending releases. */
    private fun dismissUpdateDialogOnly() {
        val dialog = updateDialog
        updateDialog = null
        updateDialogKey = null
        dialog?.let { runCatching { it.dismiss() } }
    }

    private fun setupConnectionViews() {
        val initial = listOf("未发现设备")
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
                }
            }
        }

        btnScan.setOnClickListener {
            when {
                bleState == BleState.READY -> {
                    cancelAutoConnect()
                    ble.disconnect()
                }
                bleState == BleState.SCANNING -> ble.stopScan()
                else -> beginScanFlow()
            }
        }
        btnConnect.setOnClickListener {
            when {
                bleState == BleState.READY -> {
                    // Connected: paired connections offer "取消配对"; read-only
                    // (and other unpaired) connections offer "配对".
                    if (authenticated && paired && pairingSupported) {
                        confirmUnpair()
                    } else if (pairingSupported && !paired) {
                        startPairingRequest()
                    }
                }
                bleState == BleState.CONNECTING || bleState == BleState.DISCOVERING ||
                    bleState == BleState.CONFIGURING || bleState == BleState.RETRY_WAIT -> {
                    cancelAutoConnect()
                    ble.disconnect()
                }
                else -> connectSelected()
            }
        }
        btnConnectionManage.setOnClickListener {
            openConnectionManage()
        }
    }

    private fun setupConfigViews() {
        btnEnterConfig.setOnClickListener { confirmEnterConfig() }
        btnExitConfig.setOnClickListener { confirmExitConfig() }
        for (slot in 0 until ProfilesCodec.SLOT_COUNT) {
            profileSaveButtons[slot].setOnClickListener { confirmSaveProfile(slot) }
            profileApplyButtons[slot].setOnClickListener { confirmApplyProfile(slot) }
        }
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
                toast("语言：${selected.label}")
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

    private fun requestBlePermissions(action: (() -> Unit)? = null) {
        pendingPermissionAction = action
        permissionRequestInFlight = true
        requestPermissions(requiredBlePermissions(), REQ_BLE_PERMISSIONS)
    }

    private fun withBlePermissions(action: () -> Unit) {
        if (hasBlePermissions()) {
            action()
        } else {
            requestBlePermissions(action)
        }
    }

    private fun dismissPermissionDialog() {
        val dlg = permissionDialog
        permissionDialog = null
        dlg?.let { runCatching { it.dismiss() } }
    }

    private fun permissionRequirementText(): String =
        if (Build.VERSION.SDK_INT >= 31) {
            "• 附近设备（蓝牙扫描、蓝牙连接）"
        } else {
            "• 位置信息（用于 BLE 扫描）"
        }

    private fun showPermissionDialog(deniedOnce: Boolean) {
        if (destroyed || hasBlePermissions()) return
        dismissUpdateDialogOnly()
        dismissPermissionDialog()
        val message = if (deniedOnce) {
            "未获得蓝牙所需权限，无法扫描和连接模块。\n\n请点击「授权」，或前往系统设置为 ELRS Helper 开启权限后返回。"
        } else {
            "ELRS Helper 需要以下权限才能扫描并连接模块：\n\n${permissionRequirementText()}\n\n请点击「授权」并在系统弹窗中允许。"
        }
        val spec = if (deniedOnce) {
            RippleChoiceDialog.Spec(
                title = "需要权限",
                message = message,
                choices = listOf("授权", "去系统设置"),
                defaultChoice = 0,
                filledChoice = 0,
                backChoice = 1
            )
        } else {
            RippleChoiceDialog.Spec(
                title = "需要权限",
                message = message,
                choices = listOf("授权", "退出"),
                defaultChoice = 0,
                filledChoice = 0,
                backChoice = 1
            )
        }
        val dlg = RippleChoiceDialog(
            context = this,
            theme = moduleTheme,
            spec = spec,
            onChoice = { index ->
                dismissPermissionDialog()
                if (deniedOnce) {
                    if (index == 0) {
                        requestBlePermissions(null)
                    } else {
                        openAppPermissionSettings()
                    }
                } else {
                    if (index == 0) {
                        requestBlePermissions(null)
                    } else {
                        finish()
                    }
                }
            }
        )
        permissionDialog = dlg
        dlg.show()
    }

    private fun openAppPermissionSettings() {
        try {
            startActivity(
                Intent(
                    Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                    Uri.fromParts("package", packageName, null)
                )
            )
        } catch (_: Exception) {
            toast("无法打开系统设置")
        }
    }

    private fun startInitialScanAfterPermissions() {
        if (destroyed || !hasBlePermissions()) return
        if (!ble.isBluetoothEnabled()) {
            setConnMessage("蓝牙未开启", error = true)
            return
        }
        handler.postDelayed({
            if (!destroyed && !initialScanDone && bleState == BleState.IDLE) {
                initialScanDone = true
                beginScanFlow()
            }
        }, 350L)
    }

    @SuppressLint("MissingPermission")
    private fun withBluetoothEnabled(action: () -> Unit) {
        val adapter = (getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter
        if (adapter == null) {
            bleState = BleState.UNAVAILABLE
            setConnMessage("不支持 BLE", error = true)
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
            toast("未发现设备")
            return
        }
        selectedAddress = entry.address
        cancelAutoConnect()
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
            listOf(if (scanning) "扫描中…" else "未发现设备")
        } else {
            entries.map { it.name }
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
        if (scanning && entries.isNotEmpty() && !autoConnectConsidered) {
            // Arm auto-connect only once per scan, so a manual selection or cancellation is
            // never overridden by later scan results.
            autoConnectConsidered = true
            autoConnectEntry = entries.maxByOrNull { it.rssi }
            autoConnectArmed = true
            handler.postDelayed(autoConnectRunnable, 1100L)
        }
        updateConnectionUi()
    }

    private fun handleBleStateChanged(state: BleState, detail: String) {
        bleState = state
        if (state == BleState.SCANNING) {
            autoConnectEntry = null
            autoConnectArmed = false
            autoConnectConsidered = false
            handler.removeCallbacks(autoConnectRunnable)
        }
        when (state) {
            BleState.RETRY_WAIT -> setConnMessage("连接中断，正在重连…")
            BleState.BLUETOOTH_OFF -> setConnMessage("蓝牙未开启", error = true)
            BleState.UNAVAILABLE -> setConnMessage("不支持 BLE", error = true)
            BleState.IDLE -> if (detail == "扫描已停止" && scanEntries.isEmpty()) {
                setConnMessage("未发现设备")
            } else {
                setConnMessage(null)
            }
            BleState.SCANNING, BleState.CONNECTING, BleState.DISCOVERING, BleState.CONFIGURING -> setConnMessage(null)
            else -> {}
        }
        setKeepScreenOn(state == BleState.READY)
        updateConnectionUi()
    }

    private fun handleServiceReady(mtu: Int) {
        resetProtocolSession()
        effectiveMtu = mtu
        engine.setBleConnected(now(), true)
        setConnMessage(null)
        updateConnectionUi()
        sendPing()
    }

    private fun handleLinkDown(reason: String, willRetry: Boolean) {
        // Drop in-flight/queued requests from the dead link immediately so their
        // late timeouts/send failures cannot surface on the next connection.
        controller.onDisconnected()
        resetProtocolSession()
        engine.setBleConnected(now(), false)
        voice.stopAll()
        vibration.stopAll()
        cancelAutoConnect()
        setConnMessage(
            when {
                willRetry -> "连接中断，正在重连…"
                reason == "已断开连接" -> "已断开连接"
                else -> "连接已断开"
            },
            error = !willRetry
        )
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
        cancelPairingUi()
        cancelPoll()
        cancelPendingRefetch()
        invalidateFetch()
        resetUidState()
        resetProfileSession()
        modelIdOverride = null
        authenticated = false
        paired = false
        readOnlyMode = false
        pairingSupported = false
        pairHandshakeStarted = false
        unpairedPromptShown = false
        authorizedCount = 0
        pairSession = 0L
        pairCode = 0
        pairPollFailures = 0
        clearPollFailures = 0
        clearInFlight = false
        manageInfoToken++
        manageSupported = false
        moduleTheme = ModuleTheme.DEFAULT
        pong = null
        moduleUpdateCheckStarted = false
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
            }
            val wait = if (now() < fastPollUntil) FAST_POLL_MS else 2000L
            schedulePoll(wait)
        }
    }

    private fun sendPing() {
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
                    maybeAutoCheckModuleUpdate(decoded.fwVersion)
                    maybeNegotiateLargeChunks(decoded)
                    if (!pairHandshakeStarted) {
                        pairHandshakeStarted = true
                        beginPairHandshake(decoded)
                    }
                }
            } else {
                handler.postDelayed({
                    if (!destroyed && bleState == BleState.READY && !pairHandshakeStarted) {
                        sendPing()
                    }
                }, 500L)
            }
            schedulePoll(300L)
        }
    }

    /**
     * Ask the firmware to use larger BLE chunks (up to min(128, MTU - 7)
     * data bytes) for responses and telemetry. The one-byte PING payload is
     * only sent after the PONG capability bit proves support. The session
     * falls back to 16-byte chunks on any failure or when the negotiated MTU
     * is too small.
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
        val prevModuleFwMajor = lastStatus?.moduleFwMajor ?: 0
        lastStatus = status
        currentMode = status.mode
        engine.setConfigMode(now(), status.isConfigMode)
        if (status.isConfigMode && fcFetching) {
            abortFcFetch("FC 读取已取消")
        }
        paramCount = status.paramCount.coerceIn(0, MAX_PARAMS)
        deviceId = status.deviceId
        paramsRevision = status.paramsRevision
        paramsLoadedFlag = status.paramsLoaded
        if (configOverride != null && !configOverrideIsError) configOverride = null

        if (status.isConfigMode) {
            if (status.paramsLoaded) {
                awaitingParamsLoaded = false
                if (!profileApplying) fastPollUntil = 0L
                if (authenticated && !fetchingParams && !profileOperationActive()) {
                    when (paramsState) {
                        ParamsState.NOT_LOADED -> startFetchParams()
                        ParamsState.ERROR -> if (now() - lastLoadFailureAt >= PARAM_RETRY_DELAY_MS) startFetchParams()
                        ParamsState.LOADED -> if (paramsRevision != loadedRevision) scheduleDebouncedRefetch()
                        ParamsState.LOADING -> {}
                    }
                }
            } else if (!profileApplying) {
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
            maybeFetchProfiles()
        } else {
            if (prevMode == 1) cancelProfileOps(clearStatus = true, resetSlots = true)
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
                        configOverride = "配置模式已退出"
                        configOverrideIsError = false
                    }
                    if (authenticated) toast("配置模式已退出")
                }
            }
        }

        // STATUS flags bit0 (module connected) also feeds module_lost detection.
        handleAlerts(engine.feedStatus(now(), status))
        updateConnectionInfoUi()
        updateConfigUi()
        updateParamsStatusUi()
        if (prevModuleFwMajor != status.moduleFwMajor && lastTelemetry != null) {
            val ts = now()
            renderTelemetryFull(ts - lastTelemetryAtMs > TELEMETRY_STALE_MS, ts)
        }
    }

    // =============================================================================================
    // AUTH / config mode
    // =============================================================================================

    private fun tokenPrefs() = getSharedPreferences(PAIR_PREFS_NAME, MODE_PRIVATE)

    private fun currentDeviceAddress(): String? {
        selectedAddress?.let { if (it.isNotEmpty()) return it }
        return try {
            ble.lastDevice?.address
        } catch (_: Exception) {
            null
        }
    }

    private fun loadPairToken(address: String?): ByteArray? {
        if (address.isNullOrEmpty()) return null
        val hex = tokenPrefs().getString("token_$address", null) ?: return null
        if (hex.length != ProtocolConstants.PAIR_TOKEN_LEN * 2) return null
        return try {
            ByteArray(ProtocolConstants.PAIR_TOKEN_LEN) { i ->
                hex.substring(i * 2, i * 2 + 2).toInt(16).toByte()
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun savePairToken(address: String?, token: ByteArray) {
        if (address.isNullOrEmpty() || token.size != ProtocolConstants.PAIR_TOKEN_LEN) return
        val hex = token.joinToString("") { String.format(Locale.US, "%02x", it.toInt() and 0xFF) }
        tokenPrefs().edit().putString("token_$address", hex).apply()
    }

    private fun clearPairToken(address: String?) {
        if (address.isNullOrEmpty()) return
        tokenPrefs().edit().remove("token_$address").apply()
    }

    private fun beginPairHandshake(decoded: Pong) {
        if (destroyed || bleState != BleState.READY) return
        pairingSupported = decoded.supportsPairing
        manageSupported = decoded.supportsPairing && decoded.supportsManagement
        updateConnectionUi()
        if (!decoded.supportsPairing) {
            authenticated = false
            paired = false
            setConnMessage("固件不支持配对，请更新固件", error = true)
            updateConnectionInfoUi()
            updateConfigUi()
            updateConnectionUi()
            return
        }
        requestModuleTheme()
        val token = loadPairToken(currentDeviceAddress())
        if (token != null) {
            sendPairTokenAuth(token, retried = false)
        } else {
            requestPairStateAndPrompt(retried = false)
        }
    }

    private fun requestModuleTheme() {
        controller.request(Opcodes.GET_THEME, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            if (outcome is RequestOutcome.Success) {
                val info = ThemeCodec.decode(outcome.payload) ?: return@request
                moduleTheme = ModuleTheme.fromInfo(info)
                unpairedDialog?.updateTheme(moduleTheme)
                pairDialog?.updateTheme(moduleTheme)
                unpairConfirmDialog?.updateTheme(moduleTheme)
                clearConfirmDialog?.updateTheme(moduleTheme)
            }
        }
    }

    private fun requestPairStateAndPrompt(retried: Boolean) {
        controller.request(Opcodes.PAIR_STATE, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            if (outcome is RequestOutcome.Success) {
                val st = PairCodec.decode(outcome.payload)
                if (st == null) {
                    showUnpairedPrompt(null)
                    return@request
                }
                authorizedCount = st.authorizedCount
                if (st.status == PairStatus.OK && (st.authorized || st.phase == PairPhase.PAIRED)) {
                    onPairedAuthorized(st, loadPairToken(currentDeviceAddress()))
                } else {
                    showUnpairedPrompt(st)
                }
            } else if (outcome is RequestOutcome.Failure &&
                !retried && outcome.reason != RequestOutcome.FailureReason.DISCONNECTED) {
                requestPairStateAndPrompt(retried = true)
            } else {
                showUnpairedPrompt(null)
            }
        }
    }

    private fun sendPairTokenAuth(token: ByteArray, retried: Boolean) {
        controller.request(Opcodes.PAIR_TOKEN_AUTH, RequestPayloads.pairToken(token)) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> {
                    val st = PairCodec.decode(outcome.payload)
                    when {
                        st == null -> showUnpairedPrompt(null)
                        st.status == PairStatus.OK && (st.authorized || st.phase == PairPhase.PAIRED) ->
                            onPairedAuthorized(st, token)
                        st.status == PairStatus.BAD_TOKEN -> {
                            // The module no longer knows this phone (cleared or
                            // reflashed): forget the stale token and prompt.
                            clearPairToken(currentDeviceAddress())
                            authorizedCount = st.authorizedCount
                            showUnpairedPrompt(st)
                        }
                        !retried -> sendPairTokenAuth(token, retried = true)
                        else -> {
                            authorizedCount = st.authorizedCount
                            showUnpairedPrompt(st)
                        }
                    }
                }
                is RequestOutcome.Failure -> {
                    if (!retried && outcome.reason != RequestOutcome.FailureReason.DISCONNECTED) {
                        sendPairTokenAuth(token, retried = true)
                    } else {
                        showUnpairedPrompt(null)
                    }
                }
            }
        }
    }

    private fun onPairedAuthorized(st: PairState, token: ByteArray?) {
        authenticated = true
        paired = true
        readOnlyMode = false
        authorizedCount = st.authorizedCount
        unpairedPromptShown = true
        dismissUnpairedDialog()
        dismissPairDialog()
        setConnMessage(null)
        updateConnectionInfoUi()
        updateConfigUi()
        updateConnectionUi()
    }

    private fun showUnpairedPrompt(st: PairState?) {
        if (destroyed || bleState != BleState.READY) return
        if (paired || unpairedPromptShown || readOnlyMode) return
        dismissUpdateDialogOnly()
        if (st != null) authorizedCount = st.authorizedCount
        unpairedPromptShown = true
        val msg = buildString {
            append("模块尚未授权此手机。\n只读连接仅能查看遥测；\n配对后可配置模块。")
            if (authorizedCount > 0) {
                append("\n模块已授权 $authorizedCount 台设备。")
            }
        }
        val spec = RippleChoiceDialog.Spec(
            title = "未配对",
            message = msg,
            choices = listOf("配对", "只读连接"),
            defaultChoice = 0,
            filledChoice = 0,
            backChoice = null
        )
        dismissUnpairedDialog()
        val dlg = RippleChoiceDialog(
            context = this,
            theme = moduleTheme,
            spec = spec,
            onChoice = { index ->
                dismissUnpairedDialog()
                if (!destroyed && bleState == BleState.READY) {
                    if (index == 0) startPairingRequest() else enterReadOnlyMode()
                }
            }
        )
        unpairedDialog = dlg
        dlg.show()
    }

    private fun enterReadOnlyMode() {
        readOnlyMode = true
        paired = false
        authenticated = false
        unpairedPromptShown = true
        setConnMessage("只读模式：未配对")
        updateConnectionInfoUi()
        updateConfigUi()
        updateConnectionUi()
    }

    private fun startPairingRequest() {
        if (destroyed || bleState != BleState.READY || paired) return
        if (!pairingSupported) {
            toast("当前固件不支持配对")
            return
        }
        dismissUnpairedDialog()
        unpairedPromptShown = true
        setConnMessage("正在请求配对…")
        val requestPayload = RequestPayloads.pairRequest(clientDeviceName())
        controller.request(Opcodes.PAIR_REQUEST, requestPayload) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> {
                    val st = PairCodec.decode(outcome.payload)
                    if (st == null) {
                        handlePairRequestFailure("配对响应异常")
                    } else {
                        authorizedCount = st.authorizedCount
                        when (st.status) {
                            PairStatus.OK -> {
                                if (st.phase == PairPhase.WAIT && st.code > 0) {
                                    pairSession = st.session
                                    pairCode = st.code
                                    pairPollFailures = 0
                                    setConnMessage("等待模块确认配对…")
                                    showPairCodeDialog(st.code)
                                    startPairPolling()
                                } else if (st.phase == PairPhase.PAIRED) {
                                    onPairFinalized(st)
                                } else {
                                    handlePairRequestFailure("无法开始配对")
                                }
                            }
                            PairStatus.FULL -> {
                                // Re-open the unpaired prompt even when pairing
                                // was started from the read-only "配对" button;
                                // clearing is always available on the main card.
                                readOnlyMode = false
                                unpairedPromptShown = false
                                showUnpairedPrompt(st)
                                toast("模块授权已满，请在连接管理中删除设备")
                            }
                            PairStatus.BUSY -> handlePairRequestFailure("模块正忙，请稍后重试")
                            else -> handlePairRequestFailure("配对请求失败")
                        }
                    }
                }
                is RequestOutcome.Failure ->
                    handlePairRequestFailure("配对请求失败：${failureText(outcome.reason)}")
            }
        }
    }

    private fun handlePairRequestFailure(message: String) {
        setConnMessage(message, error = true)
        toast(message)
        if (!destroyed && bleState == BleState.READY && !paired && !readOnlyMode) {
            unpairedPromptShown = false
            showUnpairedPrompt(null)
        }
    }

    private fun showPairCodeDialog(code: Int) {
        if (destroyed || bleState != BleState.READY) return
        dismissUpdateDialogOnly()
        val spec = RippleChoiceDialog.Spec(
            title = "配对确认",
            message = "请核对模块屏幕上的配对码，并在模块上确认。",
            code = PairCodec.formatCode(code),
            choices = listOf("取消配对"),
            defaultChoice = 0,
            filledChoice = -1,
            destructiveChoice = 0,
            backChoice = null
        )
        dismissPairDialog()
        val dlg = RippleChoiceDialog(
            context = this,
            theme = moduleTheme,
            spec = spec,
            onChoice = {
                dismissPairDialog()
                cancelPairingFromApp()
            }
        )
        pairDialog = dlg
        dlg.show()
    }

    private val pairPollTask = object : Runnable {
        override fun run() {
            val token = pairPollToken
            if (destroyed || bleState != BleState.READY) return
            controller.request(Opcodes.PAIR_STATE, RequestPayloads.EMPTY) { outcome ->
                if (destroyed || bleState != BleState.READY || token != pairPollToken) return@request
                if (outcome is RequestOutcome.Success) {
                    val st = PairCodec.decode(outcome.payload)
                    if (st != null) {
                        pairPollFailures = 0
                        when (st.phase) {
                            PairPhase.PAIRED -> {
                                onPairFinalized(st)
                                return@request
                            }
                            PairPhase.CANCELLED -> {
                                handlePairTerminal("模块已取消配对")
                                return@request
                            }
                            PairPhase.TIMEOUT -> {
                                handlePairTerminal("配对超时")
                                return@request
                            }
                            PairPhase.WAIT -> {
                                if (st.authorized && st.moduleConfirmed) {
                                    setConnMessage("等待模块确认配对…")
                                }
                            }
                            else -> {}
                        }
                    } else {
                        pairPollFailures++
                    }
                } else {
                    pairPollFailures++
                }
                if (pairPollFailures >= 6) {
                    handlePairTerminal("配对状态查询失败")
                } else {
                    schedulePairPoll()
                }
            }
        }
    }

    private fun startPairPolling() {
        pairPollToken++
        pairPollFailures = 0
        schedulePairPoll()
    }

    private fun schedulePairPoll() {
        handler.removeCallbacks(pairPollTask)
        handler.postDelayed(pairPollTask, 300L)
    }

    private fun cancelPairPolling() {
        pairPollToken++
        pairPollFailures = 0
        handler.removeCallbacks(pairPollTask)
    }

    private fun onPairFinalized(st: PairState) {
        cancelPairPolling()
        val token = st.token
        val address = currentDeviceAddress()
        if (token != null && token.size == ProtocolConstants.PAIR_TOKEN_LEN) {
            savePairToken(address, token)
        }
        authenticated = true
        paired = true
        readOnlyMode = false
        authorizedCount = st.authorizedCount
        unpairedPromptShown = true
        pairSession = 0L
        pairCode = 0
        dismissPairDialog()
        dismissUnpairedDialog()
        setConnMessage(null)
        updateConnectionInfoUi()
        updateConfigUi()
        updateConnectionUi()
        toast("配对成功")
        schedulePoll(50L)
    }

    private fun handlePairTerminal(message: String) {
        cancelPairPolling()
        dismissPairDialog()
        pairSession = 0L
        pairCode = 0
        if (destroyed || bleState != BleState.READY || paired) return
        readOnlyMode = true
        authenticated = false
        unpairedPromptShown = true
        setConnMessage("$message（只读模式）", error = true)
        toast(message)
        updateConnectionInfoUi()
        updateConfigUi()
        updateConnectionUi()
    }

    private fun cancelPairingFromApp() {
        if (destroyed || bleState != BleState.READY) return
        val session = pairSession
        cancelPairPolling()
        dismissPairDialog()
        pairSession = 0L
        pairCode = 0
        if (session != 0L) {
            controller.request(Opcodes.PAIR_CANCEL, RequestPayloads.pairSession(session)) { _ -> }
        }
        readOnlyMode = true
        authenticated = false
        unpairedPromptShown = true
        setConnMessage("已取消配对（只读模式）")
        toast("已取消配对（只读模式）")
        updateConnectionInfoUi()
        updateConfigUi()
        updateConnectionUi()
    }

    private fun clientDeviceName(): String {
        val manufacturer = Build.MANUFACTURER?.trim().orEmpty()
        val model = Build.MODEL?.trim().orEmpty()
        val raw = when {
            manufacturer.isEmpty() -> model
            model.isEmpty() -> manufacturer
            model.startsWith(manufacturer, ignoreCase = true) -> model
            else -> "$manufacturer $model"
        }.filter { it.code >= 0x20 && it.code != 0x7F }.trim().ifEmpty { "Android" }
        val sb = StringBuilder()
        var bytes = 0
        var i = 0
        while (i < raw.length) {
            val cp = raw.codePointAt(i)
            val ch = String(Character.toChars(cp))
            val n = ch.toByteArray(Charsets.UTF_8).size
            if (bytes + n > ProtocolConstants.MANAGE_NAME_MAX_BYTES) break
            sb.append(ch)
            bytes += n
            i += Character.charCount(cp)
        }
        return sb.toString().ifEmpty { "Android" }
    }

    private fun openConnectionManage() {
        if (destroyed || bleState != BleState.READY) {
            toast("请先连接设备")
            return
        }
        if (!manageSupported) {
            toast("当前固件不支持连接管理")
            return
        }
        val existing = connectionManageDialog
        if (existing != null) {
            existing.show()
            existing.setLoading("正在读取模块信息…")
            requestManageInfo()
            return
        }
        var created: ConnectionManageDialog? = null
        val dlg = ConnectionManageDialog(
            activity = this,
            onRename = { name -> saveModuleBleName(name) },
            onDelete = { peer -> confirmDeletePeer(peer) },
            onClearAll = { confirmClearModuleAuth() },
            onDismissed = {
                if (connectionManageDialog === created) {
                    connectionManageDialog = null
                    manageInfoToken++
                    if (!destroyed && bleState == BleState.READY && !clearInFlight &&
                        !paired && !authenticated && !readOnlyMode) {
                        unpairedPromptShown = false
                        showUnpairedPrompt(null)
                    }
                }
            }
        )
        created = dlg
        connectionManageDialog = dlg
        dlg.setLoading("正在读取模块信息…")
        dlg.show()
        requestManageInfo()
    }

    private fun dismissConnectionManageDialog() {
        val dlg = connectionManageDialog
        connectionManageDialog = null
        dlg?.let { runCatching { it.dismiss() } }
    }

    private fun dismissManageDeleteDialog() {
        manageDeleteDialog?.let { runCatching { it.dismiss() } }
        manageDeleteDialog = null
    }

    private fun manageStatusText(status: ManageStatus): String = when (status) {
        ManageStatus.OK -> ""
        ManageStatus.AUTH_REQUIRED -> "只读模式下不可执行此操作，请先配对"
        ManageStatus.BAD_ARGS -> "参数无效"
        ManageStatus.NOT_FOUND -> "设备不存在或已被删除"
        ManageStatus.FAILED -> "模块操作失败"
    }

    private fun requestManageInfo(retried: Boolean = false) {
        if (destroyed || bleState != BleState.READY || !manageSupported) return
        val token = ++manageInfoToken
        controller.request(Opcodes.GET_PAIRS, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY || token != manageInfoToken) return@request
            val dlg = connectionManageDialog
            when (outcome) {
                is RequestOutcome.Success -> {
                    val info = ManageCodec.decodePairs(outcome.payload)
                    if (info == null) {
                        dlg?.setError("连接管理响应异常")
                    } else if (info.status != ManageStatus.OK) {
                        dlg?.setError(manageStatusText(info.status))
                    } else {
                        authorizedCount = info.count
                        dlg?.setContent(info, authenticated && paired)
                    }
                }
                is RequestOutcome.Failure -> {
                    if (!retried && outcome.reason != RequestOutcome.FailureReason.DISCONNECTED) {
                        requestManageInfo(retried = true)
                    } else {
                        dlg?.setError("读取失败：${failureText(outcome.reason)}")
                    }
                }
            }
        }
    }

    private fun saveModuleBleName(name: String) {
        if (destroyed || bleState != BleState.READY || !manageSupported) return
        if (!authenticated) {
            connectionManageDialog?.setError("只读模式下不可修改蓝牙名称，请先配对")
            return
        }
        val payload = try {
            RequestPayloads.bleName(name)
        } catch (_: IllegalArgumentException) {
            connectionManageDialog?.setError("名称格式无效")
            return
        }
        connectionManageDialog?.setBusy(true, "正在保存蓝牙名称…")
        controller.request(Opcodes.SET_BLE_NAME, payload) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            val dlg = connectionManageDialog
            when (outcome) {
                is RequestOutcome.Success -> {
                    val res = ManageCodec.decodeBleNameResponse(outcome.payload)
                    if (res == null) {
                        dlg?.setError("保存蓝牙名称响应异常")
                    } else if (res.status == ManageStatus.OK) {
                        toast("蓝牙名称已保存，断开连接后生效")
                        dlg?.setBusy(true, "蓝牙名称已保存，正在刷新…")
                        requestManageInfo()
                    } else {
                        dlg?.setError(manageStatusText(res.status))
                    }
                }
                is RequestOutcome.Failure ->
                    dlg?.setError("保存蓝牙名称失败：${failureText(outcome.reason)}")
            }
        }
    }

    private fun confirmDeletePeer(peer: AuthorizedPeer) {
        if (destroyed || bleState != BleState.READY || !manageSupported) return
        if (!authenticated) {
            connectionManageDialog?.setError("只读模式下不可删除单个设备，请先配对或使用全部删除")
            return
        }
        val label = peer.name.ifEmpty { "该设备" }
        val msg = if (peer.current) {
            "确定删除本机（$label）在模块上的配对授权吗？\n删除后当前连接将转为只读模式。"
        } else {
            "确定删除「$label」在模块上的配对授权吗？"
        }
        val spec = RippleChoiceDialog.Spec(
            title = "删除已配对设备",
            message = msg,
            choices = listOf("取消", "确认删除"),
            defaultChoice = 0,
            filledChoice = 0,
            destructiveChoice = 1,
            backChoice = 0
        )
        dismissManageDeleteDialog()
        val dlg = RippleChoiceDialog(
            context = this,
            theme = moduleTheme,
            spec = spec,
            onChoice = { index ->
                dismissManageDeleteDialog()
                if (index == 1) sendDeletePeer(peer)
            }
        )
        manageDeleteDialog = dlg
        dlg.show()
    }

    private fun sendDeletePeer(peer: AuthorizedPeer) {
        if (destroyed || bleState != BleState.READY || !manageSupported || !authenticated) return
        val payload = try {
            RequestPayloads.deletePair(peer.id)
        } catch (_: IllegalArgumentException) {
            return
        }
        connectionManageDialog?.setBusy(true, "正在删除设备…")
        controller.request(Opcodes.DELETE_PAIR, payload) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            val dlg = connectionManageDialog
            when (outcome) {
                is RequestOutcome.Success -> {
                    val res = ManageCodec.decodeDeleteResponse(outcome.payload)
                    if (res == null) {
                        dlg?.setError("删除设备响应异常")
                    } else if (res.status == ManageStatus.OK) {
                        authorizedCount = res.count
                        val removedLocal = res.localRemoved || peer.current
                        if (removedLocal) {
                            clearPairToken(currentDeviceAddress())
                            handleAuthorizationLost("已删除本机配对")
                        }
                        toast(if (removedLocal) "已删除本机配对" else "已删除设备")
                        dlg?.setBusy(true, "正在刷新…")
                        requestManageInfo()
                    } else {
                        dlg?.setError(manageStatusText(res.status))
                    }
                }
                is RequestOutcome.Failure ->
                    dlg?.setError("删除设备失败：${failureText(outcome.reason)}")
            }
        }
    }

    private fun confirmClearModuleAuth() {
        if (destroyed || bleState != BleState.READY || !pairingSupported) return
        if (clearInFlight) {
            toast("正在等待模块确认清除配对")
            return
        }
        if (authorizedCount <= 0) {
            toast("模块暂无已配对手机")
            return
        }
        dismissUnpairedDialog()
        val spec = RippleChoiceDialog.Spec(
            title = "全部删除已配对设备",
            message = "将删除模块上保存的全部 $authorizedCount 台已配对手机。\n清除后其他手机需要重新配对。",
            choices = listOf("确认清除", "取消"),
            defaultChoice = 1,
            filledChoice = 1,
            destructiveChoice = 0,
            backChoice = 1
        )
        dismissClearConfirmDialog()
        val dlg = RippleChoiceDialog(
            context = this,
            theme = moduleTheme,
            spec = spec,
            onChoice = { index ->
                dismissClearConfirmDialog()
                if (index == 0) sendClearModuleAuth()
            }
        )
        clearConfirmDialog = dlg
        dlg.show()
    }

    private fun sendClearModuleAuth() {
        if (destroyed || bleState != BleState.READY) return
        if (!pairingSupported) return
        unpairedPromptShown = true
        clearInFlight = true
        updateConnectionUi()
        connectionManageDialog?.setBusy(true, "等待模块确认清除配对…")
        setConnMessage("等待模块确认清除配对…")
        controller.request(Opcodes.PAIR_CLEAR, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            if (outcome is RequestOutcome.Success) {
                val st = PairCodec.decode(outcome.payload)
                when {
                    st == null -> handleClearFailure("清除配对响应异常")
                    st.status == PairStatus.OK && st.phase == PairPhase.CLEAR_WAIT -> startClearPolling()
                    st.status == PairStatus.OK && st.phase == PairPhase.CLEAR_DONE -> onClearDone(st)
                    st.status == PairStatus.BUSY -> handleClearFailure("模块正忙，请稍后重试")
                    else -> handleClearFailure("清除配对失败")
                }
            } else {
                handleClearFailure("清除配对失败")
            }
        }
    }

    private val clearPollTask = object : Runnable {
        override fun run() {
            val token = clearPollToken
            if (destroyed || bleState != BleState.READY) return
            controller.request(Opcodes.PAIR_STATE, RequestPayloads.EMPTY) { outcome ->
                if (destroyed || bleState != BleState.READY || token != clearPollToken) return@request
                if (outcome is RequestOutcome.Success) {
                    val st = PairCodec.decode(outcome.payload)
                    if (st != null) {
                        clearPollFailures = 0
                        when (st.phase) {
                            PairPhase.CLEAR_DONE -> {
                                onClearDone(st)
                                return@request
                            }
                            PairPhase.CANCELLED -> {
                                handleClearFailure("模块已取消清除配对")
                                return@request
                            }
                            PairPhase.TIMEOUT -> {
                                handleClearFailure("清除配对超时")
                                return@request
                            }
                            PairPhase.CLEAR_WAIT -> {}
                            else -> {}
                        }
                    } else {
                        clearPollFailures++
                    }
                } else {
                    clearPollFailures++
                }
                if (clearPollFailures >= 6) {
                    handleClearFailure("清除配对状态查询失败")
                } else {
                    scheduleClearPoll()
                }
            }
        }
    }

    private fun startClearPolling() {
        clearPollToken++
        clearPollFailures = 0
        scheduleClearPoll()
    }

    private fun scheduleClearPoll() {
        handler.removeCallbacks(clearPollTask)
        handler.postDelayed(clearPollTask, 300L)
    }

    private fun cancelClearPolling() {
        clearPollToken++
        clearPollFailures = 0
        handler.removeCallbacks(clearPollTask)
    }

    private fun handleClearFailure(message: String) {
        cancelClearPolling()
        clearInFlight = false
        setConnMessage(message, error = true)
        toast(message)
        connectionManageDialog?.setError(message)
        if (!destroyed && bleState == BleState.READY && !paired && !readOnlyMode &&
            connectionManageDialog == null) {
            unpairedPromptShown = false
            showUnpairedPrompt(null)
        }
        updateConnectionUi()
    }

    private fun onClearDone(st: PairState) {
        cancelClearPolling()
        clearInFlight = false
        authorizedCount = 0
        clearPairToken(currentDeviceAddress())
        if (paired || authenticated) {
            handleAuthorizationLost("已清除模块配对")
        } else {
            readOnlyMode = false
            authenticated = false
            paired = false
            setConnMessage("已清除模块配对")
        }
        toast("已清除模块配对")
        if (!destroyed && bleState == BleState.READY) {
            unpairedPromptShown = false
            if (connectionManageDialog != null) {
                connectionManageDialog?.setBusy(true, "已清除模块配对，正在刷新…")
                requestManageInfo()
            } else if (!readOnlyMode) {
                showUnpairedPrompt(st)
            }
        }
        updateConnectionInfoUi()
        updateConfigUi()
        updateConnectionUi()
    }

    private fun confirmUnpair() {
        if (destroyed || bleState != BleState.READY || !authenticated || !paired) return
        if (!pairingSupported) return
        val spec = RippleChoiceDialog.Spec(
            title = "取消配对",
            message = "确定取消与当前模块的配对吗？\n模块将移除本机授权，当前连接转为只读模式。",
            choices = listOf("保留配对", "确认取消配对"),
            defaultChoice = 0,
            filledChoice = 0,
            destructiveChoice = 1,
            backChoice = 0
        )
        dismissUnpairConfirmDialog()
        val dlg = RippleChoiceDialog(
            context = this,
            theme = moduleTheme,
            spec = spec,
            onChoice = { index ->
                dismissUnpairConfirmDialog()
                if (index == 1) sendUnpairRequest()
            }
        )
        unpairConfirmDialog = dlg
        dlg.show()
    }

    private fun sendUnpairRequest() {
        if (destroyed || bleState != BleState.READY || !authenticated || !paired) return
        setConnMessage("正在取消配对…")
        controller.request(Opcodes.PAIR_UNPAIR, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> {
                    val st = PairCodec.decode(outcome.payload)
                    if (st != null && st.status == PairStatus.OK) {
                        authorizedCount = st.authorizedCount
                        clearPairToken(currentDeviceAddress())
                        handleAuthorizationLost("已取消配对")
                        unpairedPromptShown = true
                        toast("已取消配对")
                    } else {
                        handleUnpairFailure("取消配对失败")
                    }
                }
                is RequestOutcome.Failure -> handleUnpairFailure("取消配对失败：${failureText(outcome.reason)}")
            }
        }
    }

    private fun handleUnpairFailure(message: String) {
        setConnMessage(message, error = true)
        toast(message)
        updateConnectionInfoUi()
        updateConfigUi()
        updateConnectionUi()
    }

    private fun handleAuthorizationLost(message: String) {
        authenticated = false
        paired = false
        readOnlyMode = true
        if (currentMode == 1) {
            invalidateFetch()
            cancelPendingRefetch()
            clearParamRows()
            resetUidState()
            cancelProfileOps(clearStatus = true, resetSlots = true)
            modelIdOverride = null
            currentMode = 0
            engine.setConfigMode(now(), false)
            paramsLoadedFlag = false
            awaitingParamsLoaded = false
            fastPollUntil = 0L
            reloadRequested = false
            paramsState = ParamsState.NOT_LOADED
            loadedRevision = -1L
            paramsError = null
            lastLoadFailureAt = 0L
            paramOverrideText = null
            paramOverrideIsError = false
            configOverride = message
            configOverrideIsError = false
        }
        setConnMessage("$message（只读模式）")
        updateConnectionInfoUi()
        updateConfigUi()
        updateParamsStatusUi()
        updateConnectionUi()
    }

    private fun dismissUnpairedDialog() {
        unpairedDialog?.let { runCatching { it.dismiss() } }
        unpairedDialog = null
    }

    private fun dismissPairDialog() {
        pairDialog?.let { runCatching { it.dismiss() } }
        pairDialog = null
    }

    private fun dismissUnpairConfirmDialog() {
        unpairConfirmDialog?.let { runCatching { it.dismiss() } }
        unpairConfirmDialog = null
    }

    private fun dismissClearConfirmDialog() {
        clearConfirmDialog?.let { runCatching { it.dismiss() } }
        clearConfirmDialog = null
    }

    private fun cancelPairingUi() {
        cancelPairPolling()
        cancelClearPolling()
        clearInFlight = false
        manageInfoToken++
        dismissUnpairedDialog()
        dismissPairDialog()
        dismissUnpairConfirmDialog()
        dismissClearConfirmDialog()
        dismissManageDeleteDialog()
        dismissConnectionManageDialog()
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
            toast(if (readOnlyMode) "只读模式下不可配置，请先断开并配对" else "请先完成配对")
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
        sendEnterConfig()
    }

    private fun sendEnterConfig() {
        if (!readyForConfigAction()) return
        cancelDebouncedRefetch()
        setConfigOverride("正在进入配置模式…")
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
                        setConfigOverride("已进入配置模式")
                        updateParamsStatusUi()
                        updateConnectionInfoUi()
                        resetUidState()
                        modelIdOverride = null
                        voice.play(VoiceClip.CONFIG_ENTER)
                        schedulePoll(80L)
                    }
                    EnterConfigStatus.AUTH_REQUIRED -> setConfigOverride("进入失败：需要认证", true)
                    EnterConfigStatus.BUSY -> setConfigOverride("进入失败：设备端设置中", true)
                    EnterConfigStatus.NO_MODULE -> setConfigOverride("进入失败：模块未连接", true)
                    EnterConfigStatus.FAILED -> setConfigOverride("进入失败：固件错误", true)
                    null -> setConfigOverride("进入失败：响应异常", true)
                }
                is RequestOutcome.Failure -> setConfigOverride("进入失败：${failureText(outcome.reason)}", true)
            }
        }
    }

    private fun confirmExitConfig() {
        if (!readyForConfigAction()) return
        if (currentMode != 1) {
            toast("当前不在配置模式")
            return
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle("退出配置模式")
            .setMessage("参数列表将被清空。")
            .setPositiveButton("退出") { _, _ -> sendExitConfig() }
            .setNegativeButton("取消", null)
            .show()
        Ui.styleDialogButtons(dialog)
    }

    private fun sendExitConfig() {
        if (!readyForConfigAction()) return
        cancelDebouncedRefetch()
        setConfigOverride("正在退出配置模式…")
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
                        cancelProfileOps(clearStatus = true, resetSlots = true)
                        setConfigOverride("已退出配置模式")
                        updateParamsStatusUi()
                        updateConfigUi()
                        updateConnectionInfoUi()
                        schedulePoll(300L)
                    }
                    ExitConfigStatus.AUTH_REQUIRED -> setConfigOverride("退出失败：需要认证", true)
                    ExitConfigStatus.NOT_OWNER -> setConfigOverride("退出失败：非本机占用", true)
                    ExitConfigStatus.FAILED -> setConfigOverride("退出失败：固件错误", true)
                    null -> setConfigOverride("退出失败：响应异常", true)
                }
                is RequestOutcome.Failure -> setConfigOverride("退出失败：${failureText(outcome.reason)}", true)
            }
        }
    }

    // =============================================================================================
    // Module-stored parameter profile slots
    // =============================================================================================

    private fun moduleSupportsProfiles(): Boolean = pong?.supportsProfiles == true

    private fun profileOperationActive(): Boolean = profileBusy || profileApplying

    private fun resetProfileSession() {
        cancelProfileOps(clearStatus = true, resetSlots = true)
    }

    private fun cancelProfileStatusPoll() {
        profileStatusRunnable?.let { handler.removeCallbacks(it) }
        profileStatusRunnable = null
    }

    private fun cancelProfileOps(clearStatus: Boolean, resetSlots: Boolean) {
        cancelProfileStatusPoll()
        profileFetchToken++
        profilesFetching = false
        profileOpToken++
        profileBusy = false
        profileApplying = false
        profileApplySlot = null
        profileStatusInFlight = false
        if (clearStatus) {
            profileStatusText = null
            profileStatusIsError = false
        }
        if (resetSlots) {
            profilesLoaded = false
            profileSlots = List(ProfilesCodec.SLOT_COUNT) { ProfileSlotInfo(false, 0, 0, "") }
        }
    }

    private fun maybeFetchProfiles(force: Boolean = false) {
        if (destroyed || bleState != BleState.READY) return
        if (!authenticated || currentMode != 1 || !moduleSupportsProfiles()) return
        if (profilesFetching) return
        if (profilesLoaded && !force) return
        val token = ++profileFetchToken
        profilesFetching = true
        controller.request(Opcodes.GET_PROFILES, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || token != profileFetchToken) return@request
            profilesFetching = false
            if (bleState != BleState.READY || !authenticated || currentMode != 1) {
                updateProfileUi()
                return@request
            }
            if (outcome is RequestOutcome.Success) {
                val parsed = ProfilesCodec.parseList(outcome.payload)
                if (parsed is ProfilesResponse.Ok) {
                    profileSlots = parsed.slots
                    profilesLoaded = true
                }
            }
            updateProfileUi()
        }
    }

    private fun profileSlotSubtitle(info: ProfileSlotInfo): String {
        if (!info.occupied) return "空"
        val parts = ArrayList<String>()
        val device = info.deviceName.trim()
        if (device.isNotEmpty()) parts.add(device)
        parts.add("Model ${info.modelId}")
        parts.add("${info.paramCount} 项")
        return parts.joinToString(" · ")
    }

    private fun readyForProfileAction(): Boolean {
        if (bleState != BleState.READY) {
            toast("请先连接设备")
            return false
        }
        if (!moduleSupportsProfiles()) {
            toast("当前固件不支持槽位")
            return false
        }
        if (!authenticated) {
            toast("请先认证")
            updateConfigUi()
            return false
        }
        if (currentMode != 1) {
            toast("请先进入配置模式")
            return false
        }
        if (profileOperationActive()) {
            toast("正在处理槽位，请稍候")
            return false
        }
        return true
    }

    private fun profileParamsReady(): Boolean =
        paramsLoadedFlag && paramsState == ParamsState.LOADED

    private fun confirmSaveProfile(slot: Int) {
        if (!readyForProfileAction()) return
        if (!profilesLoaded) {
            toast("正在读取槽位信息，请稍候")
            return
        }
        val info = profileSlots.getOrNull(slot)
        val occupied = info?.occupied == true
        val message = if (occupied) {
            "槽位 ${slot + 1} 已保存参数（${profileSlotSubtitle(info!!)}），覆盖吗？"
        } else {
            "将当前模块参数保存到槽位 ${slot + 1}？"
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle("保存槽位 ${slot + 1}")
            .setMessage(message)
            .setPositiveButton("保存") { _, _ -> sendSaveProfile(slot) }
            .setNegativeButton("取消", null)
            .show()
        Ui.styleDialogButtons(dialog)
    }

    private fun confirmApplyProfile(slot: Int) {
        if (!readyForProfileAction()) return
        val info = profileSlots.getOrNull(slot)
        if (info == null || !info.occupied) {
            toast("槽位 ${slot + 1} 为空")
            return
        }
        if (!profileParamsReady()) {
            toast("参数尚未加载完成")
            return
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle("应用槽位 ${slot + 1}")
            .setMessage("将槽位 ${slot + 1}（${profileSlotSubtitle(info)}）的参数写入模块当前配置？")
            .setPositiveButton("应用") { _, _ -> sendApplyProfile(slot) }
            .setNegativeButton("取消", null)
            .show()
        Ui.styleDialogButtons(dialog)
    }

    private fun setProfileStatus(text: String, isError: Boolean) {
        profileStatusText = text
        profileStatusIsError = isError
        updateProfileUi()
    }

    private fun sendSaveProfile(slot: Int) {
        if (destroyed || bleState != BleState.READY || !authenticated || currentMode != 1) return
        if (profileOperationActive()) return
        val token = ++profileOpToken
        profileBusy = true
        profileStatusText = "正在保存到槽位 ${slot + 1}…"
        profileStatusIsError = false
        updateProfileUi()
        controller.request(Opcodes.SAVE_PROFILE, ProfilesCodec.encodeSlot(slot)) { outcome ->
            if (destroyed || token != profileOpToken) return@request
            profileBusy = false
            if (bleState != BleState.READY || !authenticated || currentMode != 1) {
                profileStatusText = "保存已取消"
                profileStatusIsError = true
                updateProfileUi()
                return@request
            }
            if (outcome is RequestOutcome.Success) {
                when (val status = ProfilesCodec.parseSaveStatus(outcome.payload)) {
                    ProfileSaveStatus.OK -> {
                        profileStatusText = "已保存到槽位 ${slot + 1}"
                        profileStatusIsError = false
                        updateProfileUi()
                        toast("已保存到槽位 ${slot + 1}")
                        profilesLoaded = false
                        maybeFetchProfiles(force = true)
                    }
                    ProfileSaveStatus.AUTH_REQUIRED -> failSaveProfile("保存失败：需要认证")
                    ProfileSaveStatus.NOT_CONFIG -> failSaveProfile("保存失败：未进入配置模式")
                    ProfileSaveStatus.BAD_ARGS -> failSaveProfile("保存失败：槽位无效")
                    ProfileSaveStatus.NOT_LOADED -> failSaveProfile("保存失败：模块参数未加载")
                    ProfileSaveStatus.EMPTY -> failSaveProfile("保存失败：没有可保存的参数")
                    ProfileSaveStatus.STORAGE_ERROR -> failSaveProfile("保存失败：模块存储写入失败")
                    ProfileSaveStatus.BUSY -> failSaveProfile("保存失败：模块正忙")
                    null -> failSaveProfile("保存失败：响应异常")
                }
            } else if (outcome is RequestOutcome.Failure) {
                failSaveProfile("保存失败：${failureText(outcome.reason)}")
            }
        }
    }

    private fun failSaveProfile(message: String) {
        profileStatusText = message
        profileStatusIsError = true
        updateProfileUi()
        toast(message)
    }

    private fun sendApplyProfile(slot: Int) {
        if (destroyed || bleState != BleState.READY || !authenticated || currentMode != 1) return
        if (profileOperationActive()) return
        val token = ++profileOpToken
        profileBusy = true
        profileApplying = false
        profileApplySlot = slot
        profileStatusText = "正在应用槽位 ${slot + 1}…"
        profileStatusIsError = false
        updateProfileUi()
        controller.request(Opcodes.APPLY_PROFILE, ProfilesCodec.encodeSlot(slot)) { outcome ->
            if (destroyed || token != profileOpToken) return@request
            profileBusy = false
            if (bleState != BleState.READY || !authenticated || currentMode != 1) {
                profileApplying = false
                profileApplySlot = null
                profileStatusText = "应用已取消"
                profileStatusIsError = true
                updateProfileUi()
                return@request
            }
            if (outcome is RequestOutcome.Success) {
                when (val status = ProfilesCodec.parseApplyStartStatus(outcome.payload)) {
                    ProfileApplyStartStatus.OK -> {
                        profileApplying = true
                        profileApplyStartedAt = now()
                        invalidateFetch()
                        cancelPendingRefetch()
                        profileStatusText = "正在应用槽位 ${slot + 1}…"
                        profileStatusIsError = false
                        updateProfileUi()
                        scheduleProfileStatusPoll(token, 120L)
                    }
                    ProfileApplyStartStatus.AUTH_REQUIRED -> failApplyStart("应用失败：需要认证")
                    ProfileApplyStartStatus.NOT_CONFIG -> failApplyStart("应用失败：未进入配置模式")
                    ProfileApplyStartStatus.BAD_ARGS -> failApplyStart("应用失败：槽位无效")
                    ProfileApplyStartStatus.NOT_LOADED -> failApplyStart("应用失败：模块参数未加载")
                    ProfileApplyStartStatus.EMPTY -> failApplyStart("应用失败：槽位为空")
                    ProfileApplyStartStatus.BUSY -> failApplyStart("应用失败：模块正忙")
                    ProfileApplyStartStatus.FAILED -> failApplyStart("应用失败：模块拒绝应用")
                    null -> failApplyStart("应用失败：响应异常")
                }
            } else if (outcome is RequestOutcome.Failure) {
                failApplyStart("应用失败：${failureText(outcome.reason)}")
            }
        }
    }

    private fun failApplyStart(message: String) {
        profileBusy = false
        profileApplying = false
        profileApplySlot = null
        profileStatusText = message
        profileStatusIsError = true
        updateProfileUi()
        toast(message)
    }

    private fun scheduleProfileStatusPoll(token: Int, delayMs: Long) {
        if (destroyed) return
        profileStatusRunnable?.let { handler.removeCallbacks(it) }
        val runnable = Runnable {
            profileStatusRunnable = null
            pollProfileStatus(token)
        }
        profileStatusRunnable = runnable
        handler.postDelayed(runnable, delayMs)
    }

    private fun pollProfileStatus(token: Int) {
        if (destroyed || token != profileOpToken || !profileApplying) return
        if (bleState != BleState.READY || !authenticated || currentMode != 1) {
            failProfileApply("应用已取消", reload = false)
            return
        }
        if (profileStatusInFlight) {
            scheduleProfileStatusPoll(token, PROFILE_POLL_MS)
            return
        }
        if (now() - profileApplyStartedAt > PROFILE_APPLY_TIMEOUT_MS) {
            failProfileApply("应用失败：等待模块响应超时", reload = true)
            return
        }
        profileStatusInFlight = true
        controller.request(Opcodes.PROFILE_STATUS, RequestPayloads.EMPTY) { outcome ->
            if (destroyed || token != profileOpToken) return@request
            profileStatusInFlight = false
            if (!profileApplying) return@request
            if (outcome is RequestOutcome.Success) {
                when (val parsed = ProfilesCodec.parseStatus(outcome.payload)) {
                    is ProfileStatusResponse.Ok -> handleProfileApplyStatus(token, parsed.status)
                    is ProfileStatusResponse.Error -> when (parsed.status) {
                        ProfileRequestStatus.AUTH_REQUIRED ->
                            failProfileApply("应用失败：需要认证", reload = true)
                        ProfileRequestStatus.NOT_CONFIG ->
                            failProfileApply("应用已取消：配置模式已退出", reload = false)
                        ProfileRequestStatus.BAD_ARGS, ProfileRequestStatus.OK ->
                            scheduleProfileStatusPoll(token, PROFILE_POLL_MS)
                    }
                    null -> scheduleProfileStatusPoll(token, PROFILE_POLL_MS)
                }
            } else if (outcome is RequestOutcome.Failure) {
                if (outcome.reason == RequestOutcome.FailureReason.DISCONNECTED) {
                    failProfileApply("应用已取消：连接已断开", reload = false)
                } else {
                    scheduleProfileStatusPoll(token, PROFILE_POLL_MS)
                }
            }
        }
    }

    private fun handleProfileApplyStatus(token: Int, status: ProfileApplyStatus) {
        val slot = profileApplySlot ?: 0
        when (status.state) {
            ProfileApplyState.IDLE, ProfileApplyState.RUNNING -> {
                if (status.state == ProfileApplyState.RUNNING && status.total > 0) {
                    val processed = status.processed.coerceAtMost(status.total)
                    profileStatusText = "正在应用槽位 ${slot + 1}… $processed/${status.total}"
                } else {
                    profileStatusText = "正在应用槽位 ${slot + 1}…"
                }
                profileStatusIsError = false
                updateProfileUi()
                scheduleProfileStatusPoll(token, PROFILE_POLL_MS)
            }
            ProfileApplyState.DONE -> {
                cancelProfileStatusPoll()
                profileStatusInFlight = false
                profileApplying = false
                profileBusy = false
                profileApplySlot = null
                profileStatusText = "已应用槽位 ${slot + 1}"
                profileStatusIsError = false
                // Force a full parameter refetch once the firmware's post-apply
                // reload lands; its revision bump will trigger any follow-up.
                loadedRevision = -1L
                fastPollUntil = maxOf(fastPollUntil, now() + 8_000L)
                updateProfileUi()
                toast("已应用槽位 ${slot + 1}")
                schedulePoll(150L)
            }
            ProfileApplyState.FAILED -> {
                val message = if (status.error == ProfileApplyError.CANCELLED) {
                    "应用已取消"
                } else {
                    "应用失败：${profileApplyErrorText(status.error)}"
                }
                failProfileApply(message, reload = true)
            }
        }
    }

    private fun profileApplyErrorText(error: ProfileApplyError): String = when (error) {
        ProfileApplyError.NONE -> "未知错误"
        ProfileApplyError.EMPTY -> "槽位为空"
        ProfileApplyError.NOT_LOADED -> "模块参数未加载"
        ProfileApplyError.DISCONNECTED -> "高频头未连接"
        ProfileApplyError.RELOAD_TIMEOUT -> "参数重载超时"
        ProfileApplyError.APPLY_ERROR -> "参数写入失败"
        ProfileApplyError.CANCELLED -> "应用已取消"
        ProfileApplyError.BUSY -> "已有槽位应用正在运行"
    }

    private fun failProfileApply(message: String, reload: Boolean) {
        cancelProfileStatusPoll()
        profileStatusInFlight = false
        profileApplying = false
        profileBusy = false
        profileApplySlot = null
        profileStatusText = message
        profileStatusIsError = true
        if (reload) {
            loadedRevision = -1L
            fastPollUntil = maxOf(fastPollUntil, now() + 5_000L)
            schedulePoll(250L)
        }
        updateProfileUi()
        toast(message)
    }

    private fun updateProfileUi() {
        val visible = bleState == BleState.READY && moduleSupportsProfiles() && currentMode == 1
        profileSection.visibility = if (visible) View.VISIBLE else View.GONE
        if (!visible) {
            profileStatusRow.visibility = View.GONE
            pbProfile.visibility = View.GONE
            return
        }
        val ready = authenticated && !profileOperationActive()
        val canSave = ready && profilesLoaded && profileParamsReady()
        for (i in 0 until ProfilesCodec.SLOT_COUNT) {
            val info = profileSlots.getOrNull(i) ?: ProfileSlotInfo(false, 0, 0, "")
            val tv = profileSlotViews[i]
            tv.text = if (!profilesLoaded) "读取中…" else profileSlotSubtitle(info)
            tv.setTextColor(getColor(if (info.occupied) R.color.text_secondary else R.color.text_muted))
            profileSaveButtons[i].isEnabled = canSave
            profileApplyButtons[i].isEnabled =
                ready && profilesLoaded && profileParamsReady() && info.occupied
        }
        val status = profileStatusText
        if (status == null) {
            profileStatusRow.visibility = View.GONE
            pbProfile.visibility = View.GONE
        } else {
            profileStatusRow.visibility = View.VISIBLE
            pbProfile.visibility = if (profileOperationActive()) View.VISIBLE else View.GONE
            tvProfileStatus.text = status
            tvProfileStatus.setTextColor(
                getColor(if (profileStatusIsError) R.color.danger else R.color.text_secondary)
            )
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
            if (authenticated && currentMode == 1 && paramsLoadedFlag && paramsState == ParamsState.LOADED &&
                paramsRevision != loadedRevision && !profileOperationActive()
            ) {
                startFetchParams()
            }
        }
        refetchRunnable = runnable
        handler.postDelayed(runnable, 450L)
    }

    private fun startFetchParams() {
        if (destroyed || bleState != BleState.READY || !authenticated || currentMode != 1 || !paramsLoadedFlag || fetchingParams) return
        if (profileOperationActive()) return
        cancelPendingRefetch()
        fetchingParams = true
        fetchToken++
        fetchCount = (paramCount - 1).coerceIn(0, MAX_PARAMS - 1)
        fetchEndField = fetchCount
        fetchDeviceId = deviceId
        fetchNextField = 1 // field 0 is the ELRS root folder; real fields are 1..paramCount-1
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
                            if (fetchRetryPending.isEmpty()) {
                                paramOverrideText = null
                                paramOverrideIsError = false
                            }
                            pumpFetchParams(token)
                        } else if (isRetryableParamError(response.status)) {
                            retryFetchField(token, fieldId, paramErrorText(response.status))
                        } else {
                            failFetch(token, "读取参数失败：${paramErrorText(response.status)}")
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
                        failFetch(token, "读取参数失败：${failureText(outcome.reason)}")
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
            failFetch(token, "读取参数失败：$reason")
            return
        }
        val nextAttempt = attempts + 1
        fetchRetryCounts[fieldId] = nextAttempt
        fetchRetryPending.add(fieldId)
        setParamOverride("重试中…", false)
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
            setParamOverride("重载失败：需要认证", true)
            toast("请先认证")
            return
        }
        if (currentMode != 1) {
            setParamOverride("重载失败：未进入配置模式", true)
            toast("请先进入配置模式")
            return
        }
        if (profileOperationActive()) {
            setParamOverride("正在处理槽位，请稍候", true)
            toast("正在处理槽位，请稍候")
            return
        }
        cancelPendingRefetch()
        invalidateFetch()
        setParamOverride("正在重载参数…", false)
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
                    ReloadStatus.AUTH_REQUIRED -> setParamOverride("重载失败：需要认证", true)
                    ReloadStatus.NOT_CONFIG -> setParamOverride("重载失败：未进入配置模式", true)
                    ReloadStatus.FAILED -> setParamOverride("重载失败：固件错误", true)
                    null -> setParamOverride("重载失败：响应异常", true)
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
        onFailure: (() -> Unit)? = null
    ) {
        if (bleState != BleState.READY) {
            setParamOverride("写入失败：未连接", true)
            toast("未连接")
            onFailure?.invoke()
            return
        }
        if (!authenticated) {
            setParamOverride("写入失败：需要认证", true)
            toast("请先认证")
            onFailure?.invoke()
            return
        }
        if (currentMode != 1) {
            setParamOverride("写入失败：未进入配置模式", true)
            toast("请先进入配置模式")
            onFailure?.invoke()
            return
        }
        if (profileOperationActive()) {
            setParamOverride("正在处理槽位，暂不能修改参数", true)
            toast("正在处理槽位，请稍候")
            onFailure?.invoke()
            return
        }
        if (paramsState != ParamsState.LOADED || !paramsLoadedFlag) {
            setParamOverride("写入失败：参数未加载", true)
            toast("参数未加载")
            onFailure?.invoke()
            return
        }
        val payload = try {
            ParamCodec.writeParamPayload(deviceId, d.fieldId, valueBytes)
        } catch (e: IllegalArgumentException) {
            setParamOverride("写入失败：${e.message ?: "参数值无效"}", true)
            onFailure?.invoke()
            return
        }
        setParamOverride("正在写入 ${d.name}…", false)
        controller.request(Opcodes.WRITE_PARAM, payload) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val status = StatusByteCodec.write(outcome.payload)) {
                    WriteStatus.QUEUED -> {
                        setParamOverride("已发送", false)
                        scheduleFieldRefresh(d.fieldId, 350L)
                        scheduleFieldRefresh(d.fieldId, 1500L)
                    }
                    WriteStatus.AUTH_REQUIRED -> { setParamOverride("写入失败：需要认证", true); onFailure?.invoke() }
                    WriteStatus.NOT_CONFIG -> { setParamOverride("写入失败：未进入配置模式", true); onFailure?.invoke() }
                    WriteStatus.NOT_LOADED -> { setParamOverride("写入失败：参数未加载", true); onFailure?.invoke() }
                    WriteStatus.NOT_FOUND -> { setParamOverride("写入失败：字段不存在", true); onFailure?.invoke() }
                    WriteStatus.BAD_VALUE -> { setParamOverride("写入失败：值无效或超出范围", true); toast("值无效或超出范围"); onFailure?.invoke() }
                    WriteStatus.TX_QUEUE_FULL -> { setParamOverride("写入失败：发送队列已满", true); toast("发送队列已满"); onFailure?.invoke() }
                    WriteStatus.BAD_ARGS -> { setParamOverride("写入失败：参数错误", true); onFailure?.invoke() }
                    null -> { setParamOverride("写入失败：响应异常", true); onFailure?.invoke() }
                }
                is RequestOutcome.Failure -> {
                    setParamOverride("写入失败：${failureText(outcome.reason)}", true)
                    toast("写入失败：${failureText(outcome.reason)}")
                    onFailure?.invoke()
                }
            }
        }
    }

    private fun scheduleFieldRefresh(fieldId: Int, delayMs: Long) {
        handler.postDelayed({
            if (destroyed || bleState != BleState.READY) return@postDelayed
            if (authenticated && currentMode == 1 && paramsLoadedFlag && paramsState == ParamsState.LOADED &&
                !profileOperationActive()
            ) {
                refreshField(fieldId)
            }
        }, delayMs)
    }

    private fun refreshField(fieldId: Int) {
        controller.request(Opcodes.GET_PARAM, ParamCodec.getParamPayload(deviceId, fieldId)) { outcome ->
            if (destroyed || bleState != BleState.READY) return@request
            if (!authenticated || currentMode != 1) return@request
            if (profileOperationActive()) return@request
            when (outcome) {
                is RequestOutcome.Success -> when (val response = ParamResponseCodec.parse(outcome.payload)) {
                    is ParamResponse.Ok -> applyUpdatedDescriptor(response.descriptor)
                    is ParamResponse.Error -> {
                        if (paramsState == ParamsState.LOADED && paramsLoadedFlag &&
                            response.status != ParamStatus.NOT_LOADED.code && response.status != ParamStatus.NOT_CONFIG.code
                        ) {
                            setParamOverride("回读失败：${paramErrorText(response.status)}", true)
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
        if (paramOverrideText != null && !paramOverrideIsError) {
            paramOverrideText = null
            updateParamsStatusUi()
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
            setPadding(dp(8 + depth * 12), dp(8), dp(4), dp(8))
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
            setBackgroundResource(if (isFolder) R.drawable.bg_folder_row else R.drawable.bg_param_row)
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
                    writeParam(cur, ParamCodec.encodeSelect(cur, wireIndex), onFailure = { syncSpinnerRow(h) })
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
                writeParam(cur, ParamCodec.encodeSelect(cur, wireIndex), onFailure = { syncSpinnerRow(h) })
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
            ParamType.COMMAND -> ""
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
        !moduleSupportsBindingPhrase() -> "UID: 需 ELRS 4.1+"
        uidValid && uidHex.isNotEmpty() -> "UID: $uidHex"
        uidRebootPending -> "UID: 重启中…"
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
            currentMode != 1 || !paramsLoadedFlag || profileOperationActive()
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
        if (profileOperationActive()) {
            scheduleUidPoll(UID_POLL_RETRY_MS)
            return
        }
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
            toast("请先认证")
            return
        }
        if (currentMode != 1) {
            toast("请先进入配置模式")
            return
        }
        if (profileOperationActive()) {
            toast("正在处理槽位，请稍候")
            return
        }
        if (pong?.supportsModelIdWrite != true) {
            toast("当前固件不支持 Model ID")
            return
        }
        val current = modelIdOverride
            ?: descriptors.values.firstOrNull { isModelMatchDescriptor(it) }?.let { parseModelIdValue(it) }
            ?: 0
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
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
            ).apply { topMargin = dp(2) }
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
        Ui.styleDialogButtons(dialog)
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    private fun sendModelId(value: Int) {
        if (bleState != BleState.READY || !authenticated || currentMode != 1) {
            toast("请先进入配置模式")
            return
        }
        if (profileOperationActive()) {
            toast("正在处理槽位，请稍候")
            return
        }
        if (value !in 0..ModelIdCodec.MAX_MODEL_ID) {
            toast("Model ID 范围 0–${ModelIdCodec.MAX_MODEL_ID}")
            return
        }
        setParamOverride("正在设置 Model ID…", false)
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
                        setParamOverride("已设置 Model ID：$value", false)
                        toast("已设置 Model ID：$value")
                        // Firmware reloads the CRSF tree right after the module
                        // accepts the command; poll fast for the revision bump.
                        fastPollUntil = now() + 4_000L
                        schedulePoll(150L)
                    }
                    ModelIdStatus.AUTH_REQUIRED -> setParamOverride("设置失败：需要认证", true)
                    ModelIdStatus.NOT_CONFIG -> setParamOverride("设置失败：未进入配置模式", true)
                    ModelIdStatus.BAD_ARGS -> setParamOverride("设置失败：参数无效", true)
                    ModelIdStatus.FAILED -> setParamOverride("设置失败：固件错误", true)
                    null -> setParamOverride("设置失败：响应异常", true)
                }
                is RequestOutcome.Failure -> {
                    setParamOverride("设置失败：${failureText(outcome.reason)}", true)
                    toast("设置失败：${failureText(outcome.reason)}")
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
            toast("请先认证")
            return
        }
        if (currentMode != 1) {
            toast("请先进入配置模式")
            return
        }
        if (profileOperationActive()) {
            toast("正在处理槽位，请稍候")
            return
        }
        if (!moduleSupportsBindingPhrase()) {
            toast("需要 ELRS 4.1+ 模块固件")
            return
        }
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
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
            ).apply { topMargin = dp(2) }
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
        Ui.styleDialogButtons(dialog)
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    }

    private fun sendBindPhrase(phrase: String, bytes: ByteArray) {
        if (bleState != BleState.READY || !authenticated || currentMode != 1) {
            toast("请先进入配置模式")
            return
        }
        if (profileOperationActive()) {
            toast("正在处理槽位，请稍候")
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
                        val doneText = if (phrase.isEmpty()) "已清除绑定短语" else "已设置绑定短语"
                        setParamOverride(doneText, false)
                        toast(doneText)
                    }
                    BindingStatus.AUTH_REQUIRED -> setParamOverride("设置失败：需要认证", true)
                    BindingStatus.NOT_CONFIG -> setParamOverride("设置失败：未进入配置模式", true)
                    BindingStatus.BAD_ARGS -> {
                        setParamOverride("设置失败：短语过长", true)
                        toast("绑定短语最多 16 字节")
                    }
                    BindingStatus.QUEUE_FULL -> {
                        setParamOverride("设置失败：发送队列已满", true)
                        toast("发送队列已满")
                    }
                    null -> setParamOverride("设置失败：响应异常", true)
                }
                is RequestOutcome.Failure -> {
                    setParamOverride("设置失败：${failureText(outcome.reason)}", true)
                    toast("设置失败：${failureText(outcome.reason)}")
                }
            }
        }
    }

    private fun confirmCommand(d: ParamDescriptor) {
        if (profileOperationActive()) {
            toast("正在处理槽位，请稍候")
            return
        }
        val builder = AlertDialog.Builder(this)
            .setTitle("执行：${d.name}")
            .setPositiveButton("执行") { _, _ ->
                val cur = rowHolders[d.fieldId]?.descriptor ?: d
                writeParam(cur, ParamCodec.encodeCommand())
            }
            .setNegativeButton("取消", null)
        if (d.text.isNotEmpty()) builder.setMessage(d.text)
        val dialog = builder.show()
        Ui.styleDialogButtons(dialog)
    }

    private fun showEditDialog(d: ParamDescriptor) {
        val type = d.type ?: return
        if (!d.isEditable || type == ParamType.SELECT || type == ParamType.COMMAND) return
        if (profileOperationActive()) {
            toast("正在处理槽位，请稍候")
            return
        }

        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(4))
        }
        val hint = buildEditHint(d)
        if (hint.isNotEmpty()) {
            container.addView(TextView(this).apply {
                textSize = 12f
                setTextColor(getColor(R.color.text_secondary))
                text = hint
            })
        }
        val edit = EditText(this).apply {
            setBackgroundResource(R.drawable.bg_input)
            setTextColor(getColor(R.color.text_primary))
            setHintTextColor(getColor(R.color.text_muted))
            textSize = 17f
            setPadding(dp(12), 0, dp(12), 0)
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(48)
            ).apply { topMargin = dp(if (hint.isEmpty()) 2 else 8) }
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
            .setTitle("编辑 ${d.name}")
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
                writeParam(latest, bytes)
            }
        }
        dialog.show()
        Ui.styleDialogButtons(dialog)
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
                if (range != null) {
                    "范围 ${ParamCodec.formatFloat(range.start, d.decimals)} ~ ${ParamCodec.formatFloat(range.endInclusive, d.decimals)}$unit"
                } else {
                    ""
                }
            }
            ParamType.STRING -> {
                val limit = ParamCodec.stringWireLimit(d.stringMaxLen)
                "最多 ${(limit - 1).coerceAtLeast(0)} 字节"
            }
            else -> {
                val range = ParamCodec.intRange(d)
                if (range != null) "范围 ${range.first} ~ ${range.last}$unit" else ""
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
        lastRenderedStale = false
        renderTelemetryFull(false, now)
        handleAlerts(engine.feed(now, telemetry))
        handleFcModeTelemetry(telemetry)
        updateFcModeLiveIndicators(telemetry)
    }

    private fun resetTelemetryUi() {
        lastTelemetry = null
        lastTelemetryAtMs = 0L
        lastRenderedStale = false
        channelBars.setChannels(null)
        applyFcModeLiveChannels(null)
        renderTelemetryFull(false, now())
        updateTelemetryAgeChip(false)
    }

    private fun setMetric(tv: TextView, value: String, shown: Boolean, color: Int? = null) {
        val text = if (shown) value else "--"
        val textColor = if (shown) {
            color ?: getColor(R.color.text_value)
        } else {
            getColor(R.color.text_muted)
        }
        val previous = metricStates[tv]
        if (previous != null && previous.first == text && previous.second == textColor) {
            return
        }
        metricStates[tv] = text to textColor
        tv.text = text
        tv.setTextColor(textColor)
    }

    /** Wire RSSI is a positive dBm magnitude (0 = no signal); display it with the dBm minus sign. */
    private fun fmtRssiDbmValue(magnitude: Int): String =
        if (magnitude > 0) "-$magnitude" else "--"

    private fun lqColor(lq: Int): Int = when {
        lq == 0 -> getColor(R.color.danger)
        lq < engine.thresholds.lowLq -> getColor(R.color.warn)
        else -> getColor(R.color.text_value)
    }

    private fun lqBarColor(lq: Int): Int = when {
        lq == 0 -> getColor(R.color.danger)
        lq < engine.thresholds.lowLq -> getColor(R.color.warn)
        else -> getColor(R.color.accent)
    }

    private fun renderTelemetryFull(stale: Boolean, now: Long) {
        val t = lastTelemetry
        val show = t != null && !stale
        val thresholds = engine.thresholds
        val rfModeMajor = lastStatus?.moduleFwMajor ?: 0
        if (stale == lastRenderWasStale && t == lastRenderedTelemetry &&
            thresholds == lastRenderedThresholds &&
            rfModeMajor == lastRenderedRfModeMajor) {
            return
        }
        lastRenderWasStale = stale
        lastRenderedStale = stale
        lastRenderedTelemetry = t
        lastRenderedThresholds = thresholds
        lastRenderedRfModeMajor = rfModeMajor

        // Link
        val linkOk = show && t != null && t.linkValid
        if (linkOk && t != null) {
            setMetric(tvRssi1, fmtRssiDbmValue(t.uplinkRssi1), true)
            setMetric(tvRssi2, fmtRssiDbmValue(t.uplinkRssi2), true)
            setMetric(tvLq, t.uplinkLq.toString(), true, lqColor(t.uplinkLq))
            setMetric(tvDownlinkLq, t.downlinkLq.toString(), true, lqColor(t.downlinkLq))
            upLqBar.setProgress(t.uplinkLq, lqBarColor(t.uplinkLq))
            downLqBar.setProgress(t.downlinkLq, lqBarColor(t.downlinkLq))
            setMetric(tvSnr, t.uplinkSnr.toString(), true)
            setMetric(tvAntenna, if (t.activeAntenna == 0) "A1" else "A2", true)
            setMetric(tvRfMode, RfModeCodec.display(t.rfMode, rfModeMajor), true)
            setMetric(tvTxPower, t.txPower.toString(), true)
            setMetric(tvDownlinkRssi, fmtRssiDbmValue(t.downlinkRssi), true)
            setMetric(tvDownlinkSnr, t.downlinkSnr.toString(), true)
        } else {
            setMetric(tvRssi1, "", false)
            setMetric(tvRssi2, "", false)
            setMetric(tvLq, "", false)
            setMetric(tvDownlinkLq, "", false)
            upLqBar.setProgress(null)
            downLqBar.setProgress(null)
            setMetric(tvSnr, "", false)
            setMetric(tvAntenna, "", false)
            setMetric(tvRfMode, "", false)
            setMetric(tvTxPower, "", false)
            setMetric(tvDownlinkRssi, "", false)
            setMetric(tvDownlinkSnr, "", false)
        }

        // ELRS model mismatch is the only status line worth surfacing.
        if (show && t != null && t.elrsValid && t.elrsModelMismatch) {
            val text = "型号不匹配 · RX ID ${t.rxModelIdText ?: "未知"}"
            if (tvElrsLine.visibility != View.VISIBLE || tvElrsLine.text.toString() != text) {
                tvElrsLine.visibility = View.VISIBLE
                tvElrsLine.text = text
                tvElrsLine.setTextColor(getColor(R.color.danger))
            }
        } else if (tvElrsLine.visibility != View.GONE) {
            tvElrsLine.visibility = View.GONE
        }

        // Battery
        val batteryOk = show && t != null && t.batteryValid
        if (batteryOk && t != null) {
            val warning = getColor(R.color.warn)
            val danger = getColor(R.color.danger)
            setMetric(tvBatteryVoltage, fmt1(t.batteryVoltageV), true)
            setMetric(tvBatteryCurrent, fmt1(t.batteryCurrentA), true)
            val perCellMv = if (t.batteryCellCount > 0) {
                t.batteryVoltageDv.toLong() * 100L / t.batteryCellCount
            } else {
                null
            }
            val remainingColor = when {
                perCellMv != null && perCellMv <= engine.thresholds.criticalBatteryCellMv.toLong() -> danger
                perCellMv != null && perCellMv <= engine.thresholds.lowBatteryCellMv.toLong() -> warning
                else -> getColor(R.color.text_value)
            }
            setMetric(tvBatteryRemaining, t.batteryRemainingPct.toString(), true, remainingColor)
            setMetric(tvBatteryCells, if (t.batteryCellCount > 0) "${t.batteryCellCount}S" else "--", true)
            val perCell = t.batteryPerCellV
            if (perCell != null) setMetric(tvBatteryPerCell, fmt2(perCell), true)
            else setMetric(tvBatteryPerCell, "", false)
            setMetric(tvBatteryCapacity, t.batteryCapacityMah.toString(), true)
            val barPct = t.batteryRemainingPct.takeIf { it in 0..100 }
            val barColor = when {
                perCellMv != null && perCellMv <= engine.thresholds.criticalBatteryCellMv.toLong() -> danger
                barPct != null && barPct <= 20 -> danger
                perCellMv != null && perCellMv <= engine.thresholds.lowBatteryCellMv.toLong() -> warning
                else -> getColor(R.color.accent)
            }
            batteryBar.setProgress(barPct, barColor)
        } else {
            setMetric(tvBatteryVoltage, "", false)
            setMetric(tvBatteryCurrent, "", false)
            setMetric(tvBatteryRemaining, "", false)
            setMetric(tvBatteryCells, "", false)
            setMetric(tvBatteryPerCell, "", false)
            setMetric(tvBatteryCapacity, "", false)
            batteryBar.setProgress(null)
        }

        // GPS
        val gpsOk = show && t != null && t.gpsValid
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

        // Channels
        val channelsOk = show && t != null && t.channelsValid
        channelBars.setChannels(if (channelsOk && t != null) t.channels else null)

        updateTelemetryAgeChip(stale)
    }

    private fun updateTelemetryAgeChip(stale: Boolean) {
        val t = lastTelemetry
        when {
            t == null -> Ui.applyChip(tvTelemetryChip, "等待", Ui.Tone.NEUTRAL)
            stale -> Ui.applyChip(tvTelemetryChip, "过期", Ui.Tone.DANGER)
            else -> Ui.applyChip(tvTelemetryChip, "实时", Ui.Tone.OK)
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
        val scheduledToken = ++fcFetchToken
        handler.removeCallbacks(fcPollRunnable)
        fcPolling = false
        fcFetching = true
        fcDownloading = false
        fcDownloadCollected.clear()
        fcRequestRetries = 0
        fcErrorText = null
        fcSessionInfo = FcFetchInfo(status = FcStatus.OK, state = FcFetchState.RUNNING, progress = 0)
        fcRetryHint = "重试中…"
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
            toast("请先认证")
            return
        }
        if (currentMode == 1) {
            toast("请先退出配置模式")
            return
        }
        if (pong?.supportsFcModes != true) {
            toast("当前固件不支持 FC 读取")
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
                        failFcFetch("读取失败：${failureText(outcome.reason)}", retryable = transient)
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
                        failFcFetch("读取失败：${failureText(outcome.reason)}", retryable = transient)
                    }
                }
                is RequestOutcome.Success -> {
                    val info = FcFetchStatusCodec.decode(outcome.payload)
                    if (info == null) {
                        if (fcRequestRetries < FC_REQUEST_RETRIES) {
                            fcRequestRetries++
                            retryFcAfter(token, 250L) { pollFcFetchStatus(token) }
                        } else {
                            failFcFetch("读取失败：响应异常", retryable = true)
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
                            failFcFetch("读取失败：${fcFetchErrorLabel(info.error)}", retryable = retryable)
                        }
                        FcFetchState.IDLE -> {
                            failFcFetch("读取未启动", retryable = true)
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
                            "读取失败：${failureText(outcome.reason)}",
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
                            failFcFetch("读取失败：响应异常", retryable = true)
                        }
                    } else if (decoded.status != FcStatus.OK || decoded.mode == null) {
                        val transient = decoded.status == FcStatus.NOT_READY || decoded.status == FcStatus.BUSY
                        if (transient && fcRequestRetries < FC_REQUEST_RETRIES) {
                            fcRequestRetries++
                            retryFcAfter(token, 250L) { downloadNextFcMode(token) }
                        } else {
                            failFcFetch(
                                "读取失败：" + fcStatusText(decoded.status, decoded.status.code),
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
        toast("已读取通道功能")
    }

    private fun fcStatusText(status: FcStatus?, rawCode: Int?): String = when (status) {
        FcStatus.OK -> "成功"
        FcStatus.AUTH_REQUIRED -> "需要认证"
        FcStatus.BAD_ARGS -> "请求错误"
        FcStatus.NOT_MONITOR -> "请先进入监控模式"
        FcStatus.NO_MODULE -> "模块未连接"
        FcStatus.NO_LINK -> "接收机未连接"
        FcStatus.BUSY -> "正在读取"
        FcStatus.NOT_READY -> "FC 配置未就绪"
        FcStatus.BAD_INDEX -> "模式索引无效"
        FcStatus.FAILED -> "启动读取失败"
        null -> "未知错误"
    }

    private fun fcFetchErrorLabel(error: FcFetchError): String = when (error) {
        FcFetchError.NONE -> "未知错误"
        FcFetchError.TIMEOUT -> "FC 无响应"
        FcFetchError.BAD_RESPONSE -> "FC 响应异常"
        FcFetchError.CANCELLED -> "读取已取消"
        FcFetchError.LINK_LOST -> "链路断开"
    }

    private fun updateFcUi() {
        if (!::tvFcChip.isInitialized) return
        when {
            fcFetching -> Ui.applyChip(tvFcChip, "读取中", Ui.Tone.INFO)
            fcErrorText != null -> Ui.applyChip(tvFcChip, "失败", Ui.Tone.DANGER)
            fcMeta != null && fcRules.isEmpty() -> Ui.applyChip(tvFcChip, "无模式", Ui.Tone.WARN)
            fcMeta != null -> Ui.applyChip(tvFcChip, "已读取", Ui.Tone.OK)
            else -> Ui.applyChip(tvFcChip, "未读取", Ui.Tone.NEUTRAL)
        }
        pbFc.visibility = if (fcFetching) View.VISIBLE else View.GONE

        val statusText = when {
            fcFetching -> if (fcRetryHint != null) "重试中…" else "读取中…"
            fcErrorText != null -> fcErrorText
            fcMeta != null && fcRules.isEmpty() -> "未读取到通道功能"
            else -> null
        }
        if (statusText == null) {
            fcStatusRow.visibility = View.GONE
        } else {
            fcStatusRow.visibility = View.VISIBLE
            tvFcStatus.text = statusText
            tvFcStatus.setTextColor(
                if (fcErrorText != null) getColor(R.color.danger) else getColor(R.color.text_secondary)
            )
        }

        btnFcFetch.isEnabled = bleState == BleState.READY && authenticated && currentMode == 0 &&
            !fcFetching && pong?.supportsFcModes == true

        val hasRows = fcRules.isNotEmpty()
        btnFcModeOnly.isEnabled = hasRows
        btnFcModeOnOff.isEnabled = hasRows
        btnFcDefault.isEnabled = hasRows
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
                background = roundedBg(getColor(R.color.bg_input), dp(2).toFloat(), getColor(R.color.border))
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
                infoBg = getColor(R.color.fc_disabled_bg)
                nameColor = getColor(R.color.text_primary)
                stateColor = getColor(R.color.fc_disabled_fg)
                stateText = "禁用"
            }
            active == true -> {
                infoBg = getColor(R.color.accent)
                nameColor = getColor(R.color.on_accent)
                stateColor = getColor(R.color.fc_active_fg)
                stateText = "ON"
            }
            else -> {
                infoBg = getColor(R.color.folder_bg)
                nameColor = getColor(R.color.text_primary)
                stateColor = getColor(R.color.text_muted)
                stateText = if (active == false) "OFF" else "—"
            }
        }
        holder.info.background = roundedTopBg(infoBg, dp(2).toFloat())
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
        toast("已应用：${preset.label}")
    }

    /** One-shot restore of every draggable trigger range to the values read from the FC. */
    private fun resetFcRangesToDefault() {
        if (fcRules.isEmpty()) {
            toast("请先读取 FC 功能")
            return
        }
        if (fcRules.all { it.isRangeDefault }) {
            toast("范围已与 FC 一致")
            return
        }
        fcRules = FcModeRule.resetRangesToFc(fcRules)
        fcPrefs.saveRules(fcRules)
        applyFcRulesToEngine()
        renderFcModeRows()
        updateFcUi()
        toast("已恢复 FC 范围")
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
        val active = engine.activeAlertIds()
        if (active.isEmpty()) {
            tvAlertLine.visibility = View.GONE
        } else {
            tvAlertLine.visibility = View.VISIBLE
            tvAlertLine.text = "告警 · ${active.joinToString(" / ") { alertLabel(it) }}"
            tvAlertLine.setTextColor(getColor(if (muted) R.color.warn else R.color.danger))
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
            BleState.IDLE, BleState.DISCONNECTED -> "未连接" to Ui.Tone.NEUTRAL
            BleState.SCANNING -> "扫描中" to Ui.Tone.INFO
            BleState.CONNECTING, BleState.DISCOVERING, BleState.CONFIGURING -> "连接中" to Ui.Tone.INFO
            BleState.READY -> "已连接" to Ui.Tone.OK
            BleState.RETRY_WAIT -> "重连中" to Ui.Tone.WARN
        }
        Ui.applyChip(tvBleState, stateText, tone)

        val connectedLike = bleState == BleState.CONNECTING || bleState == BleState.DISCOVERING ||
            bleState == BleState.CONFIGURING || bleState == BleState.READY || bleState == BleState.RETRY_WAIT
        if (bleState == BleState.READY) {
            btnScan.text = "断开"
            btnScan.isEnabled = true
            when {
                authenticated && paired && pairingSupported -> {
                    btnConnect.text = "取消配对"
                    btnConnect.isEnabled = true
                }
                pairingSupported && !paired -> {
                    // Read-only / unpaired connection can start pairing directly.
                    btnConnect.text = "配对"
                    btnConnect.isEnabled = true
                }
                else -> {
                    btnConnect.text = "取消配对"
                    btnConnect.isEnabled = false
                }
            }
        } else {
            btnScan.text = if (bleState == BleState.SCANNING) "停止" else "扫描"
            btnScan.isEnabled = true
            btnConnect.text = if (connectedLike) "断开" else "连接"
            btnConnect.isEnabled = connectedLike || scanEntries.isNotEmpty()
        }

        btnConnectionManage.isEnabled = bleState == BleState.READY && manageSupported && !clearInFlight
        updateConnectionInfoUi()
        updateConfigUi()
    }

    private fun updateConnectionInfoUi() {
        val status = lastStatus
        tvModuleInfo.text = when {
            bleState == BleState.READY && status != null &&
                (status.deviceInfoReady || status.moduleName.isNotEmpty()) -> {
                val name = status.moduleName.ifEmpty { "未命名模块" }
                "$name · FW ${status.moduleFwVersion}"
            }
            else -> "—"
        }

        when {
            bleState != BleState.READY -> Ui.applyChip(tvModeChip, "未知模式", Ui.Tone.NEUTRAL)
            currentMode == 1 -> Ui.applyChip(tvModeChip, "配置模式", Ui.Tone.ACCENT)
            else -> Ui.applyChip(tvModeChip, "监控模式", Ui.Tone.OK)
        }
        when {
            bleState != BleState.READY -> Ui.applyChip(tvAuthChip, "未配对", Ui.Tone.NEUTRAL)
            paired && authenticated -> Ui.applyChip(tvAuthChip, "已配对", Ui.Tone.OK)
            readOnlyMode -> Ui.applyChip(tvAuthChip, "只读", Ui.Tone.INFO)
            else -> Ui.applyChip(tvAuthChip, "未配对", Ui.Tone.WARN)
        }
        updateFcUi()
    }

    private fun updateConfigUi() {
        when {
            bleState != BleState.READY -> Ui.applyChip(tvConfigModeChip, "未连接", Ui.Tone.NEUTRAL)
            currentMode == 1 -> Ui.applyChip(tvConfigModeChip, "配置模式", Ui.Tone.ACCENT)
            else -> Ui.applyChip(tvConfigModeChip, "监控模式", Ui.Tone.OK)
        }
        val overrideText = configOverride
        if (overrideText == null) {
            tvConfigStatus.visibility = View.GONE
        } else {
            tvConfigStatus.visibility = View.VISIBLE
            tvConfigStatus.text = overrideText
            tvConfigStatus.setTextColor(
                getColor(if (configOverrideIsError) R.color.danger else R.color.text_secondary)
            )
        }
        btnEnterConfig.isEnabled = bleState == BleState.READY && authenticated && currentMode == 0
        btnExitConfig.isEnabled = bleState == BleState.READY && authenticated && currentMode == 1
        btnReloadParams.isEnabled = bleState == BleState.READY && authenticated && currentMode == 1 &&
            paramsLoadedFlag && !profileOperationActive()
        updateProfileUi()
    }

    private fun updateParamsStatusUi() {
        val loading = paramsState == ParamsState.LOADING && fetchingParams
        pbParams.visibility = if (loading) View.VISIBLE else View.GONE

        val overrideText = paramOverrideText
        var text: String? = null
        var isError = false
        if (overrideText != null) {
            text = overrideText
            isError = paramOverrideIsError
        } else {
            when (paramsState) {
                ParamsState.LOADING -> text = "读取中…"
                ParamsState.ERROR -> {
                    text = paramsError ?: "读取参数失败"
                    isError = true
                }
                ParamsState.LOADED -> if (descriptors.isEmpty()) text = "参数为空"
                ParamsState.NOT_LOADED -> when {
                    reloadRequested -> text = "正在重载参数…"
                    currentMode == 1 && authenticated && bleState == BleState.READY && !paramsLoadedFlag ->
                        text = "等待参数…"
                    else -> {}
                }
            }
        }
        if (text == null) {
            paramStatusRow.visibility = View.GONE
        } else {
            paramStatusRow.visibility = View.VISIBLE
            tvParamStatus.text = text
            tvParamStatus.setTextColor(
                getColor(if (isError) R.color.danger else R.color.text_secondary)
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

    private fun setConnMessage(text: String?, error: Boolean = false) {
        if (text == null) {
            tvConnMessage.visibility = View.GONE
            tvConnMessage.text = ""
        } else {
            tvConnMessage.visibility = View.VISIBLE
            tvConnMessage.text = text
            tvConnMessage.setTextColor(getColor(if (error) R.color.danger else R.color.text_secondary))
        }
    }

    private fun fmt1(v: Double): String = String.format(Locale.US, "%.1f", v)

    private fun fmt2(v: Double): String = String.format(Locale.US, "%.2f", v)

    private fun failureText(reason: RequestOutcome.FailureReason): String = when (reason) {
        RequestOutcome.FailureReason.TIMEOUT -> "请求超时"
        RequestOutcome.FailureReason.DISCONNECTED -> "连接断开"
        RequestOutcome.FailureReason.SEND_FAILED -> "写入失败"
    }

    private fun paramErrorText(status: Int): String = when (ParamStatus.fromCode(status)) {
        ParamStatus.AUTH_REQUIRED -> "需要认证"
        ParamStatus.NOT_CONFIG -> "未进入配置模式"
        ParamStatus.NOT_LOADED -> "参数未加载"
        ParamStatus.NOT_FOUND -> "字段不存在"
        ParamStatus.BAD_ARGS -> "参数错误"
        ParamStatus.OK -> "状态异常"
        null -> "未知错误"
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
        private const val PROFILE_APPLY_TIMEOUT_MS = 30_000L
        private const val PROFILE_POLL_MS = 250L
        private const val PAIR_PREFS_NAME = "elrs_helper_pair_tokens"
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
