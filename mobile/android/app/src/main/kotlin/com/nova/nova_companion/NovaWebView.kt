package com.nova.nova_companion

import android.app.Activity
import android.app.AlertDialog
import android.Manifest
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.View
import android.webkit.JavascriptInterface
import android.webkit.WebView
import android.webkit.WebViewClient
import io.flutter.plugin.platform.PlatformView
import io.flutter.plugin.platform.PlatformViewFactory
import io.flutter.plugin.common.StandardMessageCodec
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.UUID

class NovaWebViewFactory(private val activity: Activity) : PlatformViewFactory(StandardMessageCodec.INSTANCE) {
    override fun create(context: Context, viewId: Int, args: Any?): PlatformView = NovaWebView(activity).also {
        if (activity is MainActivity) activity.novaWebView = it
    }
}

class NovaWebView(private val activity: Activity) : PlatformView {
    private val main = Handler(Looper.getMainLooper())
    private val serviceId = UUID.fromString("7e400001-b5a3-f393-e0a9-e50e24dcca9e")
    private val writeId = UUID.fromString("7e400002-b5a3-f393-e0a9-e50e24dcca9e")
    private val devices = linkedMapOf<String, BluetoothDevice>()
    private var gatt: BluetoothGatt? = null
    private var characteristic: BluetoothGattCharacteristic? = null
    private var disposed = false
    private var desiredConnection = false
    private var reconnectAttempt = 0
    private var pendingScan = false
    private var reconnectTask: Runnable? = null
    private val preferences = activity.getSharedPreferences("nova_ble", Context.MODE_PRIVATE)
    private val web = WebView(activity)
    private val permissions get() = if (Build.VERSION.SDK_INT >= 31) arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT) else arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)

    init {
        web.setBackgroundColor(android.graphics.Color.rgb(5, 7, 10))
        web.settings.javaScriptEnabled = true
        web.settings.domStorageEnabled = true
        web.addJavascriptInterface(Bridge(), "NovaNative")
        web.webViewClient = WebViewClient()
        val html = activity.assets.open("Nova.html").bufferedReader(Charsets.UTF_8).use { it.readText() }
        val style = """<style>
          html,body{width:100%;height:100%;min-height:0;overflow:hidden}
          body{padding:0;gap:0;display:block;background:#05070a}
          body>h1,body>.sub,body>#c,body>nav,body>.hint{display:none!important}
          .phone{width:100vw;height:100dvh;max-width:none;border:0;border-radius:0;box-shadow:none}
          .notch{display:none}.bar{padding:12px 16px 6px;align-items:center}
          .bar b{display:none}.bar button{padding:6px 12px;font-size:13px}
          .screen{padding:4px 12px 12px}.tabs button{font-size:12px}
          #mini{width:84px;height:84px}
        </style>"""
        web.loadDataWithBaseURL("https://nova.local/", html.replace("</head>", "$style</head>"), "text/html", "UTF-8", null)
        web.postDelayed({ reconnectSaved() }, 1200)
    }

    override fun getView(): View = web
    override fun dispose() {
        disposed = true; desiredConnection = false
        reconnectTask?.let { main.removeCallbacks(it) }
        gatt?.close(); gatt = null
        if (activity is MainActivity && activity.novaWebView === this) activity.novaWebView = null
        web.removeJavascriptInterface("NovaNative"); web.destroy()
    }

    inner class Bridge {
        @JavascriptInterface fun send(command: String) { sendCommand(command) }
        @JavascriptInterface fun connect() { main.post { startScan() } }
    }

    private fun jsStatus(message: String) {
        val safe = message.replace("\\", "\\\\").replace("'", "\\'")
        main.post { web.evaluateJavascript("document.getElementById('bleStatus').textContent='$safe'", null) }
    }
    private fun hasPermissions() = permissions.all { Build.VERSION.SDK_INT < 23 || activity.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }
    private fun startScan() {
        if (!hasPermissions()) {
            pendingScan = true
            if (activity is MainActivity) activity.requestNovaPermissions()
            jsStatus("Allow Nearby devices to connect"); return
        }
        val adapter = (activity.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter
        if (adapter == null || !adapter.isEnabled) { jsStatus("Turn on Bluetooth first"); return }
        devices.clear(); jsStatus("Searching for Nova…")
        try { adapter.bluetoothLeScanner.startScan(scanCallback) } catch (_: SecurityException) { jsStatus("Bluetooth permission is needed") ; return }
        main.postDelayed({ try { adapter.bluetoothLeScanner.stopScan(scanCallback) } catch (_: Exception) {}; showDevices() }, 7000)
    }

    fun onPermissionsGranted() {
        if (pendingScan) { pendingScan = false; startScan() } else reconnectSaved()
    }

    fun reconnectSaved() {
        if (disposed || desiredConnection) return
        val address = preferences.getString("device_address", null) ?: return
        if (!hasPermissions()) {
            jsStatus("Allow Nearby devices to reconnect")
            if (activity is MainActivity) activity.requestNovaPermissions()
            return
        }
        val adapter = (activity.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter
        if (adapter == null || !adapter.isEnabled) { jsStatus("Turn on Bluetooth to reconnect"); return }
        try {
            desiredConnection = true
            jsStatus("Reconnecting to Nova…")
            connect(adapter.getRemoteDevice(address), remember = false)
        } catch (_: SecurityException) { desiredConnection = false; jsStatus("Bluetooth permission is needed") }
        catch (_: IllegalArgumentException) { desiredConnection = false; jsStatus("Saved Nova device is unavailable") }
    }
    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(type: Int, result: ScanResult) {
            try { val name = result.device.name ?: result.scanRecord?.deviceName; if (name == "Nova") devices[result.device.address] = result.device } catch (_: SecurityException) { }
        }
        override fun onScanFailed(errorCode: Int) { jsStatus("Bluetooth scan failed ($errorCode)") }
    }
    private fun showDevices() {
        if (devices.isEmpty()) { jsStatus("Nova not found · wake the display and try again"); return }
        val list = devices.values.toList()
        AlertDialog.Builder(activity).setTitle("Choose your Nova")
            .setItems(list.map { "Nova · ${it.address.takeLast(5)}" }.toTypedArray()) { _, index -> connect(list[index], remember = true) }
            .setNegativeButton("Cancel", null).show()
    }
    private fun connect(device: BluetoothDevice, remember: Boolean) {
        desiredConnection = true
        reconnectTask?.let { main.removeCallbacks(it) }; reconnectTask = null
        if (remember) preferences.edit().putString("device_address", device.address).apply()
        jsStatus("Connecting to Nova…"); gatt?.close()
        try { gatt = device.connectGatt(activity, false, callback, BluetoothDevice.TRANSPORT_LE) }
        catch (_: SecurityException) { desiredConnection = false; jsStatus("Bluetooth permission is needed") }
    }
    private fun scheduleReconnect() {
        if (disposed || !desiredConnection || preferences.getString("device_address", null) == null) return
        reconnectTask?.let { main.removeCallbacks(it) }
        val delay = (2000L shl reconnectAttempt.coerceAtMost(4)).coerceAtMost(30000L)
        reconnectAttempt++
        jsStatus("Connection lost · retrying shortly")
        val task = Runnable { reconnectTask = null; desiredConnection = false; reconnectSaved() }
        reconnectTask = task
        main.postDelayed(task, delay)
    }
    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, state: Int) {
            if (state == BluetoothProfile.STATE_CONNECTED) {
                reconnectAttempt = 0
                try { g.discoverServices() } catch (_: SecurityException) { jsStatus("Bluetooth permission is needed") }
            } else {
                characteristic = null
                if (gatt === g) gatt = null
                g.close()
                if (desiredConnection) scheduleReconnect() else jsStatus("Disconnected")
            }
        }
        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            characteristic = g.getService(serviceId)?.getCharacteristic(writeId)
            if (characteristic == null) jsStatus("Nova control service not found")
            else { jsStatus("Connected to Nova"); sendCommand("TIME:${LocalDateTime.now().format(DateTimeFormatter.ISO_LOCAL_DATE_TIME)}") }
        }
    }
    private fun sendCommand(text: String) {
        val g = gatt ?: return
        val c = characteristic ?: return
        val bytes = (text + "\n").toByteArray(Charsets.UTF_8)
        main.post {
            try {
                if (Build.VERSION.SDK_INT >= 33) g.writeCharacteristic(c, bytes, BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE)
                else { @Suppress("DEPRECATION") c.value = bytes; @Suppress("DEPRECATION") c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE; @Suppress("DEPRECATION") g.writeCharacteristic(c) }
            } catch (_: SecurityException) { jsStatus("Bluetooth permission is needed") }
        }
    }
}
