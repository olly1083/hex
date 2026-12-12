package com.nova.nova_companion

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.bluetooth.*
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.net.Uri
import android.view.View
import android.webkit.JavascriptInterface
import android.webkit.WebView
import android.webkit.WebViewClient
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import io.flutter.plugin.common.StandardMessageCodec
import io.flutter.plugin.platform.PlatformView
import io.flutter.plugin.platform.PlatformViewFactory
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.util.UUID
import java.util.ArrayDeque

class HexMobileFactory(private val activity: MainActivity, private val games: Boolean) : PlatformViewFactory(StandardMessageCodec.INSTANCE) {
    override fun create(context: Context, viewId: Int, args: Any?): PlatformView = HexMobileView(activity, games).also { activity.activeHexView = it }
}

class HexMobileView(private val activity: MainActivity, private val games: Boolean) : PlatformView {
    private val ui = Handler(Looper.getMainLooper())
    private val prefs = activity.getSharedPreferences("hex_mobile_ble", Context.MODE_PRIVATE)
    private val web = WebView(activity)
    private val service = UUID.fromString("8e7a0001-4e2b-4c61-9a3b-4845582d5045")
    private val inbox = UUID.fromString("8e7a0002-4e2b-4c61-9a3b-4845582d5045")
    private val outbox = UUID.fromString("8e7a0003-4e2b-4c61-9a3b-4845582d5045")
    private val cccd = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
    private val found = linkedMapOf<String, BluetoothDevice>()
    private var gatt: BluetoothGatt? = null
    private var tx: BluetoothGattCharacteristic? = null
    private var out: BluetoothGattCharacteristic? = null
    private val rx = StringBuilder()
    private val writeQueue = ArrayDeque<ByteArray>()
    private var writeBusy = false
    @Volatile private var connected = false
    @Volatile private var gameState = "clear"
    private var pendingConnect = false
    private var disposed = false
    private val perms get() = if (Build.VERSION.SDK_INT >= 31) arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT) else arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)

    init {
        web.settings.javaScriptEnabled = true
        web.settings.domStorageEnabled = true
        web.settings.allowFileAccess = true
        web.settings.allowFileAccessFromFileURLs = true
        web.settings.allowUniversalAccessFromFileURLs = true
        val bridge = Bridge()
        web.addJavascriptInterface(bridge, "HexMobile")
        web.addJavascriptInterface(bridge, "NovaNative")
        web.webViewClient = object : WebViewClient() {
            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? {
                val uri: Uri = request.url
                if (uri.scheme != "https" || uri.host != "nova.local") return null
                val relative = uri.path.orEmpty().trimStart('/')
                return try {
                    val ext = relative.substringAfterLast('.', "").lowercase()
                    val mime = when (ext) {
                        "html" -> "text/html"; "js" -> "text/javascript"; "css" -> "text/css"
                        "wasm" -> "application/wasm"; "svg" -> "image/svg+xml"; "json" -> "application/json"
                        "png" -> "image/png"; "woff" -> "font/woff"; "woff2" -> "font/woff2"
                        else -> "application/octet-stream"
                    }
                    WebResourceResponse(mime, if (mime.startsWith("text/") || ext == "json" || ext == "svg") "UTF-8" else null, activity.assets.open(relative))
                } catch (_: Exception) { WebResourceResponse("text/plain", "UTF-8", 404, "Not Found", emptyMap(), ByteArrayInputStream(ByteArray(0))) }
            }
        }
        if (games) loadGames() else loadCustomizer()
    }

    override fun getView(): View = web
    override fun dispose() {
        disposed = true
        if (activity.activeHexView === this) activity.activeHexView = null
        gatt?.close(); gatt = null
        web.removeJavascriptInterface("NovaNative")
        web.removeJavascriptInterface("HexMobile")
        web.destroy()
    }

    inner class Bridge {
        @JavascriptInterface fun connect() { ui.post { scan() } }
        @JavascriptInterface fun openGames() { ui.post { loadGames() } }
        @JavascriptInterface fun openCustomizer(mode: String) { ui.post { sendFrame("@game clear"); loadCustomizer(mode) } }
        @JavascriptInterface fun gameState(state: String): Boolean {
            ui.post { sendGameState(state) }
            return connected
        }
        @JavascriptInterface fun invoke(command: String, json: String): String {
            val args = try { JSONObject(json) } catch (_: Exception) { JSONObject() }
            when (command) {
                "link_send" -> sendLine(args.optString("line"))
                "log" -> android.util.Log.d("HexMobile", args.optString("text"))
                "save_download", "update_check", "update_install" -> Unit
            }
            return when (command) {
                "link_status" -> JSONObject().put("connected", connected).put("port", if (connected) "Bluetooth" else JSONObject.NULL).toString()
                "local_clock" -> JSONObject().put("tz", JSONObject.NULL).put("h24", JSONObject.NULL).toString()
                "link_send" -> if (connected) "null" else JSONObject.quote("__ERR__:Hex is not connected")
                else -> "null"
            }
        }
    }

    private fun emit(event: String, value: Any) {
        val json = when (value) { is JSONObject -> value.toString(); else -> JSONObject.quote(value.toString()) }
        ui.post { web.evaluateJavascript("window.__hexMobileEvent&&window.__hexMobileEvent('$event',$json)", null) }
    }
    private fun status(message: String, up: Boolean = connected) {
        connected = up
        emit("link", JSONObject().put("connected", up).put("port", if (up) "Bluetooth" else JSONObject.NULL).put("problem", if (up) JSONObject.NULL else message))
    }
    private fun permissionsOk() = perms.all { Build.VERSION.SDK_INT < 23 || activity.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }
    private fun loadCustomizer(mode: String = "settings") {
        if (disposed) return
        web.loadUrl("https://nova.local/hex/index.html")
        web.postDelayed({
            autoReconnect()
            if (mode == "animate") web.evaluateJavascript("document.querySelector('#mode-animate')?.click()", null)
        }, 900)
    }
    private fun loadGames() {
        if (disposed) return
        val html = activity.assets.open("Nova.html").bufferedReader(Charsets.UTF_8).use { it.readText() }
        val css = """<style>
          html,body{height:100%;min-height:0;overflow:hidden}body{height:100%;min-height:0;padding:0;gap:0;display:block;background:var(--bench);color:var(--ink);font-family:var(--sans)}
          body>h1,body>.sub,body>#c,body>nav,body>.hint{display:none!important}
          .top{height:auto;min-height:88px;box-sizing:border-box;align-content:center;padding:10px 12px 8px}
          .top .tag{display:none!important}.top .theme,.top .update{display:none!important}
          .phone{width:100vw;height:calc(100% - 90px);border:0;border-radius:0;box-shadow:none;background:transparent}
          .notch,.bar,.tabs,#mini{display:none!important}.screen{height:100%;overflow:auto;padding:8px 16px 24px;background:transparent}
          .top .title{font-size:20px}.top .wordmark{font-size:24px}.link{cursor:pointer}
          #v-games{display:block!important}#gtabs{margin:0 0 12px}.wrap{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:8px}
          #gtabs .chip{width:100%;min-height:42px;border:1px solid var(--ink-3);border-radius:12px;background:var(--card);color:var(--ink);font:500 12px var(--mono);padding:8px 5px}
          #gtabs .chip.on{background:var(--accent);border-color:var(--accent);color:#fff}
          .seg{justify-content:flex-start;margin:8px 0 12px}.seg .chip,.gArea .chip{border:0;background:rgba(var(--tint),.07);color:var(--ink);font:500 11px var(--mono)}
          .seg .chip.on{background:var(--accent);color:#fff}.gArea{padding:12px 8px;background:var(--card);border:1px solid var(--ink-3);border-radius:16px}
          .st{color:var(--ink-2);font:11px var(--mono)}.st.big{color:var(--ink);font:500 15px var(--sans)}.cap{color:var(--accent);font:500 11px var(--mono)}
          .g3{grid-template-columns:repeat(3,minmax(64px,82px));gap:5px}.cell{height:76px;font-size:40px;border-radius:12px;background:rgba(var(--tint),.06)}
          .cell.X{color:var(--accent)}.cell.O{color:#558c75}.cell.win{background:var(--accent);color:#fff}
          .g7{grid-template-columns:repeat(7,minmax(30px,38px));gap:3px;padding:5px;border-radius:12px;background:#243039}.c4{height:36px}.c4.R{background:#e5484d!important;border:2px solid #fff!important}.c4.Y{background:#ffd43b!important;border:2px solid #263541!important}
          .chess{grid-template-columns:repeat(8,minmax(28px,38px));box-shadow:0 5px 22px #0002}.sq{height:38px;font-size:27px;background:#6e786e}.sq.l{background:#d9cfbd}.sq.sel{background:var(--accent)}
          .bsg{grid-template-columns:repeat(8,minmax(27px,32px));gap:2px}.bs{height:30px;border-radius:6px;background:#3f6a76}.bs.ship{background:#f2c65d;border:1px solid #fff;box-shadow:inset 0 0 0 1px #8f6e28}.bs.ship:after{content:"";display:block;width:52%;height:78%;margin:auto;background:#24343b;clip-path:polygon(50% 0,100% 34%,82% 100%,18% 100%,0 34%)}
          .bs.hit{background:#e45d4d}.bs.miss{background:#293840;box-shadow:inset 0 0 0 8px #526b70}
          .die{font-size:56px;color:var(--accent)}.rps{font-size:52px}.gArea .row{gap:8px}
          @media(max-width:360px){.screen{padding-left:10px;padding-right:10px}.g7{grid-template-columns:repeat(7,minmax(27px,34px))}.c4{height:32px}.chess{grid-template-columns:repeat(8,minmax(27px,34px))}.sq{height:34px}}
        </style>"""
        val themeLinks = "<script src='https://nova.local/hex/theme.js'></script><link rel='stylesheet' href='https://nova.local/hex/customise.css'><link rel='stylesheet' href='https://nova.local/hex/customiser.css'><link rel='stylesheet' href='https://nova.local/hex/animate/animate.css'><link rel='stylesheet' href='https://nova.local/hex/mobile.css'>"
        val linked = if (connected) "true" else "false"
        val linkLabel = if (connected) "connected · Bluetooth" else "tap to connect over Bluetooth"
        val head = """<header class="top"><p class="wordmark">nova</p><p class="title">Hex Customiser</p><div class="modes" role="tablist"><button aria-pressed="false" onclick="NovaNative.openCustomizer('settings')">Settings</button><button aria-pressed="false" onclick="NovaNative.openCustomizer('animate')">Animate</button><button aria-pressed="true">Games</button></div><p class="mono link" data-on="$linked" onclick="NovaNative.connect()"><i></i><span>$linkLabel</span></p></header>"""
        val openGames = "<script>setTimeout(()=>document.querySelector('.tabs button[data-t=games]')?.click(),250)</script>"
        val page = html.replace("</head>", "$themeLinks$css</head>").replace("<div class=\"phone\">", "<div class=\"phone\">").replace("<body>", "<body>$head").replace("</body>", "$openGames</body>")
        web.loadDataWithBaseURL("https://nova.local/", page, "text/html", "UTF-8", null)
    }
    private fun sendGameState(state: String) {
        val safe = state.filter { it.isLetterOrDigit() || it == '-' || it == '_' || it == ' ' }
        if (safe.length > 160) return
        if (safe != "APP STILL OPEN ON GAMES" && safe != "open Maze") gameState = safe
        if (connected) sendFrame("@game $safe")
    }
    fun permissionsGranted() { if (pendingConnect) { pendingConnect = false; scan() } else autoReconnect() }
    fun resumeReconnect() { autoReconnect() }
    private fun scan() {
        if (games) return
        if (!permissionsOk()) { pendingConnect = true; activity.requestBlePermissions(); return }
        val adapter = (activity.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter
        if (adapter == null || !adapter.isEnabled) { status("Turn on Bluetooth", false); return }
        found.clear(); status("Searching for Hex…", false)
        try { adapter.bluetoothLeScanner.startScan(scanner) }
        catch (_: SecurityException) { status("Bluetooth permission required", false); return }
        ui.postDelayed({ try { adapter.bluetoothLeScanner.stopScan(scanner) } catch (_: Exception) {}; chooseDevice() }, 6500)
    }
    private val scanner = object : ScanCallback() {
        override fun onScanResult(type: Int, result: ScanResult) {
            try {
                val name = result.scanRecord?.deviceName ?: result.device.name.orEmpty()
                if (name.startsWith("HexB-") || result.scanRecord?.serviceUuids?.any { it.uuid == service } == true) found[result.device.address] = result.device
            } catch (_: SecurityException) { }
        }
    }
    private fun chooseDevice() {
        if (found.isEmpty()) { status("Hex not found · wake the device and retry", false); return }
        val devices = found.values.toList()
        AlertDialog.Builder(activity).setTitle("Connect to Hex")
            .setItems(devices.map { "Hex · ${it.address.takeLast(5)}" }.toTypedArray()) { _, n ->
                prefs.edit().putString("address", devices[n].address).apply(); connectDevice(devices[n])
            }.setNegativeButton("Cancel", null).show()
    }
    private fun autoReconnect() {
        if (connected) return
        val address = prefs.getString("address", null) ?: return
        if (!permissionsOk()) { pendingConnect = false; activity.requestBlePermissions(); return }
        try {
            val adapter = (activity.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter
            if (adapter?.isEnabled == true) connectDevice(adapter.getRemoteDevice(address))
        } catch (_: Exception) { }
    }
    private fun connectDevice(device: BluetoothDevice) {
        status("Connecting to Hex…", false)
        try { gatt?.close(); gatt = null; tx = null; out = null; synchronized(writeQueue) { writeQueue.clear(); writeBusy = false }; gatt = device.connectGatt(activity, false, callback, BluetoothDevice.TRANSPORT_LE) }
        catch (_: SecurityException) { status("Bluetooth permission required", false) }
    }
    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, statusCode: Int, newState: Int) {
            if (gatt != null && gatt !== g) return
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                try { g.discoverServices() } catch (_: SecurityException) { status("Bluetooth permission required", false) }
            } else {
                tx = null; out = null; if (gatt === g) gatt = null; g.close(); status("Disconnected · reconnecting…", false)
                ui.postDelayed({ if (!disposed) autoReconnect() }, 2500)
            }
        }
        override fun onServicesDiscovered(g: BluetoothGatt, statusCode: Int) {
            if (g !== gatt) return
            if (statusCode != BluetoothGatt.GATT_SUCCESS) { status("Service discovery failed · $statusCode", false); return }
            val svc = g.getService(service); tx = svc?.getCharacteristic(inbox); out = svc?.getCharacteristic(outbox)
            val notify = out
            if (tx == null || notify == null) { status("Hex Bluetooth service missing", false); return }
            try {
                g.setCharacteristicNotification(notify, true)
                val d = notify.getDescriptor(cccd)
                if (Build.VERSION.SDK_INT >= 33) g.writeDescriptor(d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE)
                else { @Suppress("DEPRECATION") d.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE; @Suppress("DEPRECATION") g.writeDescriptor(d) }
            } catch (_: SecurityException) { status("Bluetooth permission required", false) }
        }
        override fun onDescriptorWrite(g: BluetoothGatt, descriptor: BluetoothGattDescriptor, statusCode: Int) {
            if (descriptor.uuid != cccd) return
            if (g !== gatt || statusCode != BluetoothGatt.GATT_SUCCESS) { status("Bluetooth notify setup failed · $statusCode", false); return }
            status("Connected over Bluetooth", true)
            sendFrame("@id ${System.currentTimeMillis() and 0x7fffffff}")
            ui.postDelayed({ sendGameState(gameState); sendLine("hello"); sendLine("get") }, 250)
        }
        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            @Suppress("DEPRECATION") val bytes = characteristic.value ?: return
            receiveFrame(bytes)
        }
        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic, value: ByteArray) { receiveFrame(value) }
    }
    private fun receiveFrame(bytes: ByteArray) {
        if (bytes.isEmpty()) return
        val mark = bytes[0].toInt().toChar()
        val part = String(bytes, 1, bytes.size - 1, Charsets.UTF_8)
        rx.append(part)
        if (mark == '.') {
            val message = rx.toString(); rx.setLength(0)
            when {
                message.startsWith("@hex ") -> emit("hex", message.removePrefix("@hex ").trim())
                message.startsWith("@log ") -> emit("log", message.removePrefix("@log ").trim())
                message == "@dice shake" -> ui.post { web.evaluateJavascript("window.__novaDeviceShake&&window.__novaDeviceShake()", null) }
                message.startsWith("@game open ") -> {
                    val game = message.removePrefix("@game open ").trim()
                    if (game in setOf("TTT", "C4", "BS", "Dice", "RPS", "Chess"))
                        ui.post { web.evaluateJavascript("window.__hexOpenGameFromDevice&&window.__hexOpenGameFromDevice('$game')", null) }
                }
            }
        }
    }
    private fun sendLine(line: String) { if (connected) sendFrame("@link ${line.replace("\n", " ").replace("\r", " ")}") }
    private fun sendFrame(text: String) {
        val data = text.toByteArray(Charsets.UTF_8)
        val payload = 18
        var offset = 0
        while (offset < data.size) {
            val end = minOf(data.size, offset + payload)
            val frame = ByteArray(end - offset + 1)
            frame[0] = if (end < data.size) '+'.code.toByte() else '.'.code.toByte()
            System.arraycopy(data, offset, frame, 1, end - offset)
            synchronized(writeQueue) { writeQueue.addLast(frame) }
            offset = end
        }
        drainWrites()
    }
    private fun drainWrites() {
        synchronized(writeQueue) {
            if (writeBusy || writeQueue.isEmpty() || !connected) return
            writeBusy = true
            writeFrame(writeQueue.removeFirst())
        }
        ui.postDelayed({ synchronized(writeQueue) { writeBusy = false }; drainWrites() }, 32)
    }
    private fun writeFrame(frame: ByteArray) {
        val g = gatt ?: return; val c = tx ?: return
        try {
            if (Build.VERSION.SDK_INT >= 33) g.writeCharacteristic(c, frame, BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE)
            else { @Suppress("DEPRECATION") c.value = frame; @Suppress("DEPRECATION") c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE; @Suppress("DEPRECATION") g.writeCharacteristic(c) }
        } catch (_: SecurityException) { status("Bluetooth permission required", false) }
    }
}
