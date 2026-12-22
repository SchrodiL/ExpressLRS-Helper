package com.elrshelper.remote.ble

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import com.elrshelper.remote.protocol.ChunkReassembler
import com.elrshelper.remote.protocol.FrameTransport
import com.elrshelper.remote.protocol.ProtocolConstants
import java.util.UUID

enum class BleState {
    UNAVAILABLE, BLUETOOTH_OFF, IDLE, SCANNING, CONNECTING, DISCOVERING, CONFIGURING,
    READY, RETRY_WAIT, DISCONNECTED
}

data class ScanEntry(
    val name: String,
    val address: String,
    val rssi: Int,
    val device: BluetoothDevice
)

/**
 * BLE GATT client for the ELRS Helper v1 protocol using only Android framework APIs.
 *
 *  - scans for the full 128-bit service UUID or the advertised name "ELRS-Helper"
 *  - connects with connectGatt(..., TRANSPORT_LE), discovers services by full UUID
 *  - sequentially: request MTU 247 (best effort), enable notifications on Response + Telemetry CCCDs
 *  - serializes every GATT operation (one outstanding op, 2.5 s per-op timeout)
 *  - sends frames as chunks (16-byte default or negotiated large chunks) with
 *    WRITE_TYPE_DEFAULT, waiting for each write callback
 *  - reassembles incoming Response and Telemetry notifications with separate reassemblers
 *  - retries unexpected disconnects up to 3 times with a 1.5 s backoff
 *
 * All public methods must be called on the main thread. Listener callbacks are dispatched
 * on the main thread. Requires BLUETOOTH_SCAN + BLUETOOTH_CONNECT (API 31+) or
 * ACCESS_FINE_LOCATION (API 26..30) to be granted by the caller.
 */
@SuppressLint("MissingPermission", "InlinedApi")
class BleClient(context: Context, private val listener: Listener) : FrameTransport {

    interface Listener {
        fun onBleStateChanged(state: BleState, detail: String)
        fun onScanResults(entries: List<ScanEntry>, scanning: Boolean)
        fun onServiceReady(mtu: Int)
        fun onDisconnected(reason: String, willRetry: Boolean)
        fun onResponseFrame(frame: ByteArray)
        fun onTelemetryFrame(frame: ByteArray)
    }

    private sealed class GattOp {
        class EnableNotify(val charUuid: UUID, val cccdUuid: UUID, val onResult: (Boolean) -> Unit) : GattOp()
        class RequestMtu(val mtu: Int, val onResult: (Boolean) -> Unit) : GattOp()
        class WriteChunk(val value: ByteArray, val onResult: (Boolean) -> Unit) : GattOp()
    }

    private class SendToken(val chunks: List<ByteArray>, val callback: (Boolean) -> Unit) {
        var finished = false
    }

    private val appContext: Context = context.applicationContext
    private val mainHandler = Handler(Looper.getMainLooper())
    private val adapter: BluetoothAdapter? =
        (appContext.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter

    private val serviceUuid: UUID = UUID.fromString(ProtocolConstants.SERVICE_UUID)
    private val commandUuid: UUID = UUID.fromString(ProtocolConstants.CHAR_COMMAND_UUID)
    private val responseUuid: UUID = UUID.fromString(ProtocolConstants.CHAR_RESPONSE_UUID)
    private val telemetryUuid: UUID = UUID.fromString(ProtocolConstants.CHAR_TELEMETRY_UUID)
    private val cccdUuid: UUID = UUID.fromString(ProtocolConstants.CCCD_UUID)

    var state: BleState = BleState.IDLE
        private set
    var effectiveMtu: Int = ProtocolConstants.DEFAULT_MTU
        private set
    var lastDevice: BluetoothDevice? = null
        private set

    private var scanning = false
    private var scanCallback: ScanCallback? = null
    private val scanResults = LinkedHashMap<String, ScanEntry>()
    private var scanTimeout: Runnable? = null

    private var gatt: BluetoothGatt? = null
    private var wantConnection = false
    private var lastDeviceAddress: String? = null
    private var retryCount = 0
    private var retryRunnable: Runnable? = null
    private var connectTimeout: Runnable? = null

    private val reassemblerResponse = ChunkReassembler()
    private val reassemblerTelemetry = ChunkReassembler()

    // GATT operation queue (main thread only)
    private val opQueue = ArrayDeque<GattOp>()
    private var currentOp: GattOp? = null
    private var opTimeout: Runnable? = null
    private var opGeneration = 0

    private var activeSend: SendToken? = null

    // ---------------------------------------------------------------------------------------------
    // Scanning
    // ---------------------------------------------------------------------------------------------

    fun isBluetoothEnabled(): Boolean = adapter?.isEnabled == true

    @SuppressLint("MissingPermission")
    fun startScan() {
        if (!ensureBluetoothReady()) return
        if (scanning) return
        if (wantConnection || gatt != null) disconnect()
        val scanner = adapter?.bluetoothLeScanner
        if (scanner == null) {
            setState(BleState.BLUETOOTH_OFF, "蓝牙未开启")
            return
        }
        scanResults.clear()
        val callback = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult?) {
                if (result != null) mainHandler.post { handleScanResult(result) }
            }

            override fun onBatchScanResults(results: MutableList<ScanResult>?) {
                if (results != null) mainHandler.post { results.forEach { handleScanResult(it) } }
            }

            override fun onScanFailed(errorCode: Int) {
                mainHandler.post { handleScanFailed(errorCode) }
            }
        }
        scanCallback = callback
        try {
            val settings = ScanSettings.Builder()
                .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                .setCallbackType(ScanSettings.CALLBACK_TYPE_ALL_MATCHES)
                .build()
            // No hardware filter: we match the service UUID or the device name in software, so
            // devices that only advertise the name (or only the service UUID) are both found.
            scanner.startScan(null, settings, callback)
        } catch (e: SecurityException) {
            scanCallback = null
            listener.onBleStateChanged(state, "缺少蓝牙扫描权限")
            return
        } catch (e: Exception) {
            scanCallback = null
            setState(BleState.IDLE, "无法启动扫描：${e.message ?: "未知错误"}")
            listener.onScanResults(emptyList(), false)
            return
        }
        scanning = true
        setState(BleState.SCANNING, "正在扫描 ELRS-Helper…")
        listener.onScanResults(emptyList(), true)
        scheduleScanTimeout()
    }

    fun stopScan() {
        cancelScanTimeout()
        if (!scanning) return
        scanning = false
        val cb = scanCallback
        scanCallback = null
        if (cb != null) {
            try {
                adapter?.bluetoothLeScanner?.stopScan(cb)
            } catch (_: Exception) {
            }
        }
        if (state == BleState.SCANNING) setState(BleState.IDLE, "扫描已停止")
        listener.onScanResults(scanResults.values.toList(), false)
    }

    private fun scheduleScanTimeout() {
        cancelScanTimeout()
        val runnable = Runnable {
            scanTimeout = null
            if (scanning) stopScan()
        }
        scanTimeout = runnable
        mainHandler.postDelayed(runnable, SCAN_TIMEOUT_MS)
    }

    private fun cancelScanTimeout() {
        scanTimeout?.let { mainHandler.removeCallbacks(it) }
        scanTimeout = null
    }

    private fun handleScanResult(result: ScanResult) {
        if (!scanning) return
        val device = result.device ?: return
        val record = result.scanRecord
        var name: String? = record?.deviceName
        if (name == null) {
            try {
                name = device.name
            } catch (_: SecurityException) {
            }
        }
        val hasService = record?.serviceUuids?.any { it.uuid == serviceUuid } == true
        val familyName = name != null && name.startsWith(ProtocolConstants.DEVICE_NAME)
        if (!familyName && !hasService) return
        val address = try {
            device.address
        } catch (_: SecurityException) {
            null
        } ?: return
        val displayName = name?.takeIf { it.isNotEmpty() } ?: ProtocolConstants.DEVICE_NAME
        scanResults[address] = ScanEntry(displayName, address, result.rssi, device)
        listener.onScanResults(scanResults.values.toList(), true)
    }

    private fun handleScanFailed(errorCode: Int) {
        cancelScanTimeout()
        scanning = false
        scanCallback = null
        setState(BleState.IDLE, "扫描失败（错误码 $errorCode）")
        listener.onScanResults(scanResults.values.toList(), false)
    }

    // ---------------------------------------------------------------------------------------------
    // Connection
    // ---------------------------------------------------------------------------------------------

    @SuppressLint("MissingPermission")
    fun connect(device: BluetoothDevice) {
        stopScan()
        cancelRetry()
        retryCount = 0
        wantConnection = true
        lastDevice = device
        lastDeviceAddress = try {
            device.address
        } catch (_: SecurityException) {
            null
        }
        connectInternal(device)
    }

    /**
     * Reconnect to the last device (used by the "认证 / 重连" button when the link is down).
     * Returns false if there is no device or Bluetooth is unavailable (state is updated).
     */
    @SuppressLint("MissingPermission")
    fun reconnectLast(): Boolean {
        val a = adapter
        val address = lastDeviceAddress
        if (a == null) {
            setState(BleState.UNAVAILABLE, "设备不支持蓝牙")
            return false
        }
        if (!a.isEnabled) {
            setState(BleState.BLUETOOTH_OFF, "蓝牙未开启")
            return false
        }
        if (address == null) return false
        stopScan()
        cancelRetry()
        retryCount = 0
        wantConnection = true
        val device = try {
            a.getRemoteDevice(address)
        } catch (_: Exception) {
            null
        }
        if (device == null) return false
        lastDevice = device
        connectInternal(device)
        return true
    }

    @SuppressLint("MissingPermission")
    private fun connectInternal(device: BluetoothDevice) {
        if (!ensureBluetoothReady()) {
            wantConnection = false
            return
        }
        cleanupGatt()
        failActiveSend()
        reassemblerResponse.reset()
        reassemblerTelemetry.reset()
        effectiveMtu = ProtocolConstants.DEFAULT_MTU
        setState(BleState.CONNECTING, "正在连接 ${device.address}…")
        val newGatt: BluetoothGatt? = try {
            device.connectGatt(appContext, false, gattCallback, BluetoothDevice.TRANSPORT_LE)
        } catch (_: SecurityException) {
            null
        } catch (_: Exception) {
            null
        }
        if (newGatt == null) {
            handleUnexpectedDisconnect("无法发起 BLE 连接", retryable = true)
            return
        }
        gatt = newGatt
        scheduleConnectTimeout()
    }

    /** User-initiated disconnect. Safe to call in any state. */
    fun disconnect() {
        wantConnection = false
        cancelRetry()
        stopScan()
        cleanupGatt()
        reassemblerResponse.reset()
        reassemblerTelemetry.reset()
        effectiveMtu = ProtocolConstants.DEFAULT_MTU
        // Update state and let the listener fail protocol requests before
        // releasing the active send, so callbacks cannot be mistaken for
        // failures of a still-ready connection.
        setState(BleState.DISCONNECTED, "已断开连接")
        listener.onDisconnected("已断开连接", false)
        failActiveSend()
    }

    /** Stop scanning, timers and close the GATT connection. Call from Activity.onDestroy. */
    fun close() {
        wantConnection = false
        cancelRetry()
        stopScan()
        cleanupGatt()
        failActiveSend()
        reassemblerResponse.reset()
        reassemblerTelemetry.reset()
        mainHandler.removeCallbacksAndMessages(null)
    }

    private fun ensureBluetoothReady(): Boolean {
        val a = adapter
        if (a == null) {
            setState(BleState.UNAVAILABLE, "此设备不支持蓝牙")
            return false
        }
        if (!a.isEnabled) {
            setState(BleState.BLUETOOTH_OFF, "蓝牙未开启")
            return false
        }
        return true
    }

    private fun setState(newState: BleState, detail: String) {
        state = newState
        listener.onBleStateChanged(newState, detail)
    }

    private fun cleanupGatt() {
        cancelConnectTimeout()
        clearOps()
        val g = gatt
        gatt = null
        if (g != null) {
            try {
                g.disconnect()
            } catch (_: Exception) {
            }
            try {
                g.close()
            } catch (_: Exception) {
            }
        }
    }

    private fun scheduleConnectTimeout() {
        cancelConnectTimeout()
        val runnable = Runnable {
            connectTimeout = null
            if (gatt != null && (state == BleState.CONNECTING || state == BleState.DISCOVERING || state == BleState.CONFIGURING)) {
                handleUnexpectedDisconnect("连接超时", retryable = true)
            }
        }
        connectTimeout = runnable
        mainHandler.postDelayed(runnable, CONNECT_TIMEOUT_MS)
    }

    private fun cancelConnectTimeout() {
        connectTimeout?.let { mainHandler.removeCallbacks(it) }
        connectTimeout = null
    }

    private fun scheduleRetry() {
        cancelRetry()
        val runnable = Runnable {
            retryRunnable = null
            if (!wantConnection || state != BleState.RETRY_WAIT) return@Runnable
            val a = adapter
            val address = lastDeviceAddress
            if (a == null || !a.isEnabled || address == null) {
                wantConnection = false
                val st = if (a == null) BleState.UNAVAILABLE else BleState.BLUETOOTH_OFF
                setState(st, if (a == null) "无法重连：设备不支持蓝牙" else "无法重连：蓝牙未开启")
                return@Runnable
            }
            val device = try {
                a.getRemoteDevice(address)
            } catch (_: Exception) {
                null
            }
            if (device == null) {
                wantConnection = false
                setState(BleState.DISCONNECTED, "重连失败")
                listener.onDisconnected("重连失败", false)
            } else {
                connectInternal(device)
            }
        }
        retryRunnable = runnable
        mainHandler.postDelayed(runnable, RETRY_DELAY_MS)
    }

    private fun cancelRetry() {
        retryRunnable?.let { mainHandler.removeCallbacks(it) }
        retryRunnable = null
    }

    private fun handleUnexpectedDisconnect(detail: String, retryable: Boolean) {
        cleanupGatt()
        reassemblerResponse.reset()
        reassemblerTelemetry.reset()
        effectiveMtu = ProtocolConstants.DEFAULT_MTU
        val canRetry = retryable && wantConnection && retryCount < MAX_RETRIES && adapter?.isEnabled == true
        if (canRetry) {
            retryCount++
            setState(BleState.RETRY_WAIT, "连接中断，正在重连（$retryCount/$MAX_RETRIES）…")
            listener.onDisconnected(detail, true)
            failActiveSend()
            scheduleRetry()
        } else {
            wantConnection = false
            setState(BleState.DISCONNECTED, detail)
            listener.onDisconnected(detail, false)
            failActiveSend()
        }
    }

    // ---------------------------------------------------------------------------------------------
    // GATT callbacks (posted to the main thread)
    // ---------------------------------------------------------------------------------------------

    private val gattCallback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            mainHandler.post { handleConnectionStateChange(g, status, newState) }
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            mainHandler.post { handleServicesDiscovered(g, status) }
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
            mainHandler.post { handleMtuChanged(g, mtu, status) }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) {
            mainHandler.post { handleDescriptorWrite(g, status) }
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic, status: Int) {
            mainHandler.post { handleCharacteristicWrite(g, status) }
        }

        @Deprecated("Deprecated in API 33; the byte[] overload is also handled for Android 13+")
        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            // On Android 8..12 the platform calls this overload. Some vendor stacks on 13+ may too;
            // duplicate delivery is harmless because ChunkReassembler drops repeated chunks and
            // exact repeats of the last completed single-chunk frame.
            val value = try {
                characteristic.value?.copyOf()
            } catch (_: Exception) {
                null
            } ?: return
            val uuid = characteristic.uuid
            mainHandler.post { handleNotification(g, uuid, value) }
        }

        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic, value: ByteArray) {
            val copy = value.copyOf()
            val uuid = characteristic.uuid
            mainHandler.post { handleNotification(g, uuid, copy) }
        }
    }

    private fun handleConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
        if (g !== gatt) return
        when (newState) {
            BluetoothProfile.STATE_CONNECTED -> {
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    handleUnexpectedDisconnect("连接失败（status=$status）", retryable = true)
                    return
                }
                setState(BleState.DISCOVERING, "已连接，正在发现 GATT 服务…")
                // Keep/re-arm the watchdog through service discovery and setup; it
                // is cancelled once READY or on cleanup/disconnect.
                scheduleConnectTimeout()
                val ok = try {
                    g.discoverServices()
                } catch (_: Exception) {
                    false
                }
                if (!ok) handleUnexpectedDisconnect("无法发现 GATT 服务", retryable = true)
            }

            BluetoothProfile.STATE_DISCONNECTED -> {
                val detail = if (status == BluetoothGatt.GATT_SUCCESS) "连接已断开" else "连接断开（status=$status）"
                handleUnexpectedDisconnect(detail, retryable = true)
            }
        }
    }

    private fun handleServicesDiscovered(g: BluetoothGatt, status: Int) {
        if (g !== gatt) return
        if (status != BluetoothGatt.GATT_SUCCESS) {
            handleUnexpectedDisconnect("发现服务失败（status=$status）", retryable = true)
            return
        }
        val service = g.getService(serviceUuid)
        if (service == null) {
            handleUnexpectedDisconnect("未找到 ELRS Helper 服务", retryable = false)
            return
        }
        val cmd = service.getCharacteristic(commandUuid)
        val rsp = service.getCharacteristic(responseUuid)
        val tlm = service.getCharacteristic(telemetryUuid)
        if (cmd == null || rsp == null || tlm == null) {
            handleUnexpectedDisconnect("GATT 特征不完整", retryable = false)
            return
        }
        if (rsp.getDescriptor(cccdUuid) == null || tlm.getDescriptor(cccdUuid) == null) {
            handleUnexpectedDisconnect("缺少通知描述符（CCCD）", retryable = false)
            return
        }
        setState(BleState.CONFIGURING, "正在启用通知并协商 MTU…")

        fun finishSetup() {
            if (g !== gatt) return
            cancelConnectTimeout()
            retryCount = 0
            try {
                g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH)
            } catch (_: Exception) {
            }
            setState(BleState.READY, "已连接")
            listener.onServiceReady(effectiveMtu)
        }

        fun enableTelemetryNotify() {
            if (g !== gatt) return
            enqueueOp(GattOp.EnableNotify(telemetryUuid, cccdUuid) { ok ->
                if (g === gatt) {
                    if (!ok) {
                        handleUnexpectedDisconnect("启用 Telemetry 通知失败", retryable = true)
                    } else {
                        // MTU 247 is best effort; 16-byte chunks already fit the default MTU 23.
                        enqueueOp(GattOp.RequestMtu(ProtocolConstants.REQUESTED_MTU) { _ -> finishSetup() })
                    }
                }
            })
        }

        enqueueOp(GattOp.EnableNotify(responseUuid, cccdUuid) { ok ->
            if (g === gatt) {
                if (ok) {
                    enableTelemetryNotify()
                } else {
                    handleUnexpectedDisconnect("启用 Response 通知失败", retryable = true)
                }
            }
        })
    }

    private fun handleMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
        if (g !== gatt) return
        if (status == BluetoothGatt.GATT_SUCCESS && mtu > 0) {
            effectiveMtu = maxOf(ProtocolConstants.DEFAULT_MTU, mtu)
        }
        if (currentOp is GattOp.RequestMtu) {
            finishOp(status == BluetoothGatt.GATT_SUCCESS)
        }
    }

    private fun handleDescriptorWrite(g: BluetoothGatt, status: Int) {
        if (g !== gatt) return
        if (currentOp is GattOp.EnableNotify) {
            finishOp(status == BluetoothGatt.GATT_SUCCESS)
        }
    }

    private fun handleCharacteristicWrite(g: BluetoothGatt, status: Int) {
        if (g !== gatt) return
        if (currentOp is GattOp.WriteChunk) {
            finishOp(status == BluetoothGatt.GATT_SUCCESS)
        }
    }

    private fun handleNotification(g: BluetoothGatt, uuid: UUID, value: ByteArray) {
        if (g !== gatt) return
        when (uuid) {
            responseUuid -> {
                val frame = reassemblerResponse.add(value) ?: return
                listener.onResponseFrame(frame)
            }
            telemetryUuid -> {
                val frame = reassemblerTelemetry.add(value) ?: return
                listener.onTelemetryFrame(frame)
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Serialized GATT operation queue
    // ---------------------------------------------------------------------------------------------

    private fun enqueueOp(op: GattOp) {
        opQueue.addLast(op)
        processNextOp()
    }

    private fun processNextOp() {
        if (currentOp != null) return
        val g = gatt ?: return
        val op = opQueue.removeFirstOrNull() ?: return
        currentOp = op
        val gen = opGeneration
        val timeout = Runnable {
            if (gen == opGeneration && currentOp === op) finishOp(false)
        }
        opTimeout = timeout
        mainHandler.postDelayed(timeout, OP_TIMEOUT_MS)
        // Start the GATT call on the next loop iteration so the previous operation's callback
        // (onDescriptorWrite / onCharacteristicWrite / ...) has fully returned first. Issuing a
        // new GATT call directly inside a callback can be rejected as busy on some stacks.
        mainHandler.post {
            if (gen != opGeneration || currentOp !== op) return@post
            val started: Boolean = try {
                when (op) {
                    is GattOp.EnableNotify -> startEnableNotify(g, op)
                    is GattOp.RequestMtu -> g.requestMtu(op.mtu)
                    is GattOp.WriteChunk -> startWriteChunk(g, op)
                }
            } catch (_: SecurityException) {
                false
            } catch (_: Exception) {
                false
            }
            if (!started) {
                // Complete asynchronously to keep the queue processing loop flat.
                mainHandler.post {
                    if (gen == opGeneration && currentOp === op) finishOp(false)
                }
            }
        }
    }

    private fun finishOp(success: Boolean) {
        val op = currentOp ?: return
        currentOp = null
        opTimeout?.let { mainHandler.removeCallbacks(it) }
        opTimeout = null
        when (op) {
            is GattOp.EnableNotify -> op.onResult(success)
            is GattOp.RequestMtu -> op.onResult(success)
            is GattOp.WriteChunk -> op.onResult(success)
        }
        processNextOp()
    }

    private fun clearOps() {
        opGeneration++
        opTimeout?.let { mainHandler.removeCallbacks(it) }
        opTimeout = null
        opQueue.clear()
        currentOp = null
    }

    private fun startEnableNotify(g: BluetoothGatt, op: GattOp.EnableNotify): Boolean {
        val service = g.getService(serviceUuid) ?: return false
        val ch = service.getCharacteristic(op.charUuid) ?: return false
        val desc = ch.getDescriptor(op.cccdUuid) ?: return false
        if (!g.setCharacteristicNotification(ch, true)) return false
        val enableValue = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
        return if (Build.VERSION.SDK_INT >= 33) {
            // BluetoothStatusCodes.SUCCESS is a compile-time constant (inlined by kotlinc);
            // it is never resolved on API 26..30 devices at runtime.
            g.writeDescriptor(desc, enableValue) == BluetoothStatusCodes.SUCCESS
        } else {
            @Suppress("DEPRECATION")
            desc.value = enableValue
            @Suppress("DEPRECATION")
            g.writeDescriptor(desc)
        }
    }

    private fun startWriteChunk(g: BluetoothGatt, op: GattOp.WriteChunk): Boolean {
        val service = g.getService(serviceUuid) ?: return false
        val ch = service.getCharacteristic(commandUuid) ?: return false
        return if (Build.VERSION.SDK_INT >= 33) {
            g.writeCharacteristic(ch, op.value, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothStatusCodes.SUCCESS
        } else {
            @Suppress("DEPRECATION")
            ch.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
            @Suppress("DEPRECATION")
            ch.value = op.value
            @Suppress("DEPRECATION")
            g.writeCharacteristic(ch)
        }
    }

    // ---------------------------------------------------------------------------------------------
    // FrameTransport: send chunks one at a time with WRITE-with-response
    // ---------------------------------------------------------------------------------------------

    override fun sendFrame(msgId: Int, chunks: List<ByteArray>, onSent: (Boolean) -> Unit) {
        if (state != BleState.READY || gatt == null || chunks.isEmpty() || activeSend != null) {
            onSent(false)
            return
        }
        val token = SendToken(chunks, onSent)
        activeSend = token
        sendChunk(token, 0)
    }

    private fun sendChunk(token: SendToken, index: Int) {
        if (activeSend !== token || token.finished) return
        if (state != BleState.READY || gatt == null) {
            finishSend(token, false)
            return
        }
        enqueueOp(GattOp.WriteChunk(token.chunks[index]) { ok ->
            if (activeSend === token && !token.finished) {
                if (!ok) {
                    finishSend(token, false)
                } else if (index + 1 < token.chunks.size) {
                    sendChunk(token, index + 1)
                } else {
                    finishSend(token, true)
                }
            }
        })
    }

    private fun finishSend(token: SendToken, ok: Boolean) {
        if (token.finished) return
        token.finished = true
        if (activeSend === token) activeSend = null
        token.callback(ok)
    }

    private fun failActiveSend() {
        val token = activeSend ?: return
        activeSend = null
        if (!token.finished) {
            token.finished = true
            token.callback(false)
        }
    }

    companion object {
        private const val SCAN_TIMEOUT_MS = 12_000L
        private const val RETRY_DELAY_MS = 1_500L
        private const val MAX_RETRIES = 3
        private const val CONNECT_TIMEOUT_MS = 10_000L
        private const val OP_TIMEOUT_MS = 2_500L
    }
}
