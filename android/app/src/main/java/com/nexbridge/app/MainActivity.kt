package com.nexbridge.app

import android.app.Activity
import android.app.AlertDialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.net.ConnectivityManager
import android.net.LinkProperties
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.InputFilter
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.net.Inet4Address
import java.text.DateFormat
import java.util.Date
import java.util.LinkedHashMap
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

class MainActivity : Activity() {
    private data class EthernetState(
        var capabilities: NetworkCapabilities? = null,
        var linkProperties: LinkProperties? = null
    )

    private val ethernetNetworks = LinkedHashMap<Network, EthernetState>()
    private val mainHandler = Handler(Looper.getMainLooper())
    private val ioExecutor: ExecutorService = Executors.newSingleThreadExecutor()
    private lateinit var connectivityManager: ConnectivityManager
    private lateinit var statusTitle: TextView
    private lateinit var statusBody: TextView
    private lateinit var ethernetValue: TextView
    private lateinit var internetValue: TextView
    private lateinit var wifiValue: TextView
    private lateinit var signalValue: TextView
    private lateinit var usbDhcpValue: TextView
    private lateinit var usbIpValue: TextView
    private lateinit var upstreamIpValue: TextView
    private lateinit var upstreamGatewayValue: TextView
    private lateinit var interfaceValue: TextView
    private lateinit var addressValue: TextView
    private lateinit var gatewayValue: TextView
    private lateinit var updatedValue: TextView
    private lateinit var deviceValue: TextView
    private lateinit var firmwareValue: TextView
    private lateinit var uptimeValue: TextView
    private lateinit var usbDnsValue: TextView
    private lateinit var rxTotalValue: TextView
    private lateinit var txTotalValue: TextView
    private lateinit var rxRateValue: TextView
    private lateinit var txRateValue: TextView
    private lateinit var firmwareErrorValue: TextView
    private lateinit var diagnosticText: TextView
    private lateinit var scanButton: Button
    private lateinit var disconnectButton: Button
    private lateinit var sharingButton: Button
    private lateinit var sharingValue: TextView
    private lateinit var sharingHelp: TextView
    private lateinit var identityPreferenceValue: TextView
    private lateinit var identityModeValue: TextView
    private lateinit var currentMacValue: TextView
    private lateinit var currentManufacturerValue: TextView
    private lateinit var currentHostnameValue: TextView
    private lateinit var previousMacValue: TextView
    private lateinit var previousManufacturerValue: TextView
    private lateinit var previousHostnameValue: TextView
    private lateinit var identityHelp: TextView
    private lateinit var manufacturerButton: Button
    private lateinit var identityModeButton: Button
    private lateinit var savedNetworksButton: Button
    private lateinit var savedNetworksHelp: TextView

    private var activeNetwork: Network? = null
    private var apiStatus: BridgeApi.Status? = null
    private var apiError: String? = null
    private var wifiError: String? = null
    private var sharingError: String? = null
    private var identityError: String? = null
    private var scanInProgress = false
    private var commandInProgress = false
    private var connecting = false
    private var disconnecting = false
    private var pendingSsid: String? = null
    private var statusInFlight = false
    private var registered = false
    private var resumed = false
    private var generation = 0
    private var connectDeadlineElapsed = 0L
    private var disconnectDeadlineElapsed = 0L
    private var lastChanged = "Waiting for Android network status"
    private var scanResults: List<BridgeApi.WifiNetwork> = emptyList()
    private var rateBaselineAt = 0L
    private var rateBaselineRx: Long? = null
    private var rateBaselineTx: Long? = null
    private var rxBytesPerSecond: Long? = null
    private var txBytesPerSecond: Long? = null

    private val statusPoll = object : Runnable {
        override fun run() {
            if (!resumed) return
            pollStatus()
            val delay = if (connecting || disconnecting) 1_500L else 5_000L
            mainHandler.postDelayed(this, delay)
        }
    }

    private val ethernetCallback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) {
            ethernetNetworks.getOrPut(network) { EthernetState() }
            lastChanged = currentTime()
            selectActiveNetwork()
        }

        override fun onCapabilitiesChanged(network: Network, capabilities: NetworkCapabilities) {
            val state = ethernetNetworks[network] ?: EthernetState().also { ethernetNetworks[network] = it }
            state.capabilities = capabilities
            lastChanged = currentTime()
            selectActiveNetwork()
        }

        override fun onLinkPropertiesChanged(network: Network, linkProperties: LinkProperties) {
            val state = ethernetNetworks[network] ?: EthernetState().also { ethernetNetworks[network] = it }
            state.linkProperties = linkProperties
            lastChanged = currentTime()
            selectActiveNetwork()
        }

        override fun onLost(network: Network) {
            ethernetNetworks.remove(network)
            lastChanged = currentTime()
            selectActiveNetwork()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        connectivityManager = getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            window.decorView.systemUiVisibility = 0
        }
        window.statusBarColor = Color.rgb(10, 16, 29)
        window.navigationBarColor = Color.rgb(10, 16, 29)
        buildDashboard()
        render()
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        if (!registered) {
            val request = NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_ETHERNET)
                .build()
            connectivityManager.registerNetworkCallback(request, ethernetCallback, mainHandler)
            registered = true
            refreshCurrentNetworks()
        }
        mainHandler.removeCallbacks(statusPoll)
        mainHandler.post(statusPoll)
    }

    override fun onPause() {
        resumed = false
        mainHandler.removeCallbacks(statusPoll)
        if (registered) {
            connectivityManager.unregisterNetworkCallback(ethernetCallback)
            registered = false
        }
        super.onPause()
    }

    override fun onDestroy() {
        resumed = false
        mainHandler.removeCallbacks(statusPoll)
        ioExecutor.shutdownNow()
        super.onDestroy()
    }

    private fun buildDashboard() {
        val scroll = ScrollView(this).apply {
            setBackgroundColor(Color.rgb(10, 16, 29))
            clipToPadding = false
            setPadding(dp(20), dp(18), dp(20), dp(28))
        }
        val column = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        scroll.setOnApplyWindowInsetsListener { view, insets ->
            val cutout = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) insets.displayCutout else null
            view.setPadding(
                maxOf(dp(20), insets.systemWindowInsetLeft, cutout?.safeInsetLeft ?: 0),
                dp(18) + maxOf(insets.systemWindowInsetTop, cutout?.safeInsetTop ?: 0),
                maxOf(dp(20), insets.systemWindowInsetRight, cutout?.safeInsetRight ?: 0),
                dp(28) + maxOf(insets.systemWindowInsetBottom, cutout?.safeInsetBottom ?: 0)
            )
            insets
        }
        scroll.addView(column)

        val brandRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, 0, 0, dp(18))
        }
        val mark = text("N", 20f, Color.WHITE, true).apply {
            gravity = Gravity.CENTER
            background = rounded(Color.rgb(37, 99, 235), 15)
        }
        brandRow.addView(mark, LinearLayout.LayoutParams(dp(46), dp(46)))
        val brand = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(12), 0, 0, 0)
        }
        brand.addView(text("NEXBRIDGE", 18f, Color.WHITE, true))
        brand.addView(text("USB INTERNET BRIDGE", 10f, Color.rgb(148, 163, 184), true).apply {
            letterSpacing = 0.12f
            setPadding(0, dp(2), 0, 0)
        })
        brandRow.addView(brand)
        column.addView(brandRow)

        val hero = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = rounded(Color.rgb(15, 29, 54), 24)
            setPadding(dp(22), dp(22), dp(22), dp(22))
        }
        hero.addView(text("DEVICE AND NETWORK", 11f, Color.rgb(160, 180, 211), true).apply {
            letterSpacing = 0.12f
        })
        statusTitle = text("Checking USB Ethernet…", 23f, Color.WHITE, true).apply {
            setPadding(0, dp(14), 0, dp(8))
        }
        hero.addView(statusTitle)
        statusBody = text("Connect the phone to the board’s USB-OTG port.", 14f, Color.rgb(100, 116, 139), false).apply {
            setLineSpacing(dp(3).toFloat(), 1f)
        }
        hero.addView(statusBody)
        column.addView(hero, verticalParams(bottom = 16))

        val sharingCard = card(column, "INTERNET SHARING")
        sharingValue = text("Checking…", 19f, Color.WHITE, true)
        sharingCard.addView(sharingValue, verticalParams(bottom = 6))
        sharingHelp = text("The USB management connection and upstream Wi-Fi remain available when sharing is off.", 13f, Color.rgb(148, 163, 184), false).apply {
            setLineSpacing(dp(3).toFloat(), 1f)
        }
        sharingCard.addView(sharingHelp, verticalParams(bottom = 12))
        sharingButton = button("Activate sharing").apply { setOnClickListener { toggleSharing() } }
        sharingCard.addView(sharingButton, verticalParams(bottom = 10))

        val statusCard = card(column, "CONNECTION STATUS")
        ethernetValue = text("Checking…", 14f, Color.rgb(226, 232, 240), true)
        internetValue = text("Checking…", 14f, Color.rgb(226, 232, 240), true)
        wifiValue = text("Waiting…", 14f, Color.rgb(226, 232, 240), true)
        signalValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        addInfoRow(statusCard, "USB Ethernet", ethernetValue)
        addDivider(statusCard)
        addInfoRow(statusCard, "Internet", internetValue)
        addDivider(statusCard)
        addInfoRow(statusCard, "Upstream Wi-Fi", wifiValue)
        addDivider(statusCard)
        addInfoRow(statusCard, "Signal", signalValue)

        val identityCard = card(column, "WI-FI IDENTITY")
        identityPreferenceValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        identityModeValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        currentMacValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        currentManufacturerValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        currentHostnameValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        previousMacValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        previousManufacturerValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        previousHostnameValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        addInfoRow(identityCard, "Manufacturer when rotating", identityPreferenceValue)
        addDivider(identityCard)
        addInfoRow(identityCard, "MAC behavior", identityModeValue)
        addDivider(identityCard)
        addInfoRow(identityCard, "Current MAC", currentMacValue)
        addInfoRow(identityCard, "Manufacturer", currentManufacturerValue)
        addInfoRow(identityCard, "Hostname", currentHostnameValue)
        addDivider(identityCard)
        addInfoRow(identityCard, "Previous MAC", previousMacValue)
        addInfoRow(identityCard, "Manufacturer", previousManufacturerValue)
        addInfoRow(identityCard, "Hostname", previousHostnameValue)
        identityHelp = text("A new Wi-Fi identity is chosen before each connection attempt. The preference applies on the next attempt.",
            13f, Color.rgb(148, 163, 184), false).apply { setPadding(0, dp(8), 0, dp(10)) }
        identityCard.addView(identityHelp)
        manufacturerButton = button("Choose manufacturer").apply {
            setOnClickListener { chooseManufacturer() }
        }
        identityCard.addView(manufacturerButton, verticalParams(bottom = 10))
        identityModeButton = button("Use original MAC").apply {
            setOnClickListener { toggleIdentityMode() }
        }
        identityCard.addView(identityModeButton, verticalParams(bottom = 10))

        val deviceCard = card(column, "DEVICE")
        deviceValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        firmwareValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        uptimeValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        addInfoRow(deviceCard, "Name / chip", deviceValue)
        addDivider(deviceCard)
        addInfoRow(deviceCard, "Firmware", firmwareValue)
        addDivider(deviceCard)
        addInfoRow(deviceCard, "Uptime", uptimeValue)

        val trafficCard = card(column, "USB TRAFFIC · NOT INTERNET SPEED")
        rxTotalValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        txTotalValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        rxRateValue = text("Waiting for 5-second sample", 14f, Color.rgb(226, 232, 240), true)
        txRateValue = text("Waiting for 5-second sample", 14f, Color.rgb(226, 232, 240), true)
        addInfoRow(trafficCard, "Phone → ESP32 RX total", rxTotalValue)
        addDivider(trafficCard)
        addInfoRow(trafficCard, "ESP32 → phone TX total", txTotalValue)
        addDivider(trafficCard)
        addInfoRow(trafficCard, "RX rate (5 s USB)", rxRateValue)
        addDivider(trafficCard)
        addInfoRow(trafficCard, "TX rate (5 s USB)", txRateValue)

        val wifiCard = card(column, "UPSTREAM WI-FI")
        wifiCard.addView(text(
            "Choose the router the ESP32 should join. Credentials travel over USB Ethernet and are saved on the ESP32, not in this app. Disconnect keeps the saved credentials.",
            13f, Color.rgb(148, 163, 184), false
        ).apply { setLineSpacing(dp(3).toFloat(), 1f); setPadding(0, 0, 0, dp(10)) })
        val actionRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        scanButton = button("Scan Wi-Fi")
        scanButton.setOnClickListener { scanWifi() }
        actionRow.addView(scanButton, LinearLayout.LayoutParams(0, dp(50), 1f))
        val gap = View(this)
        actionRow.addView(gap, LinearLayout.LayoutParams(dp(10), 1))
        disconnectButton = button("Disconnect").apply {
            background = rounded(Color.rgb(30, 41, 59), 14, Color.rgb(71, 85, 105))
            setTextColor(Color.rgb(100, 116, 139))
        }
        disconnectButton.setOnClickListener { disconnectWifi() }
        actionRow.addView(disconnectButton, LinearLayout.LayoutParams(0, dp(50), 1f))
        wifiCard.addView(actionRow)
        savedNetworksButton = button("Saved networks").apply {
            background = rounded(Color.rgb(30, 41, 59), 14, Color.rgb(71, 85, 105))
            setOnClickListener { showSavedNetworks() }
        }
        wifiCard.addView(savedNetworksButton, verticalParams(bottom = 10))
        savedNetworksHelp = text("Saved networks are available with the updated 1.1 firmware.",
            12f, Color.rgb(148, 163, 184), false)
        wifiCard.addView(savedNetworksHelp, verticalParams(bottom = 8))

        val detailCard = card(column, "NETWORK DETAILS")
        interfaceValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        addressValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        upstreamIpValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        upstreamGatewayValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        usbDhcpValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        usbIpValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        usbDnsValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        gatewayValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        updatedValue = text("—", 14f, Color.rgb(226, 232, 240), true)
        addInfoRow(detailCard, "Interface", interfaceValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "Phone IPv4", addressValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "ESP32 USB IP", usbIpValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "USB DHCP", usbDhcpValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "USB DNS", usbDnsValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "ESP32 upstream IP", upstreamIpValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "Upstream gateway", upstreamGatewayValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "Phone default route", gatewayValue)
        addDivider(detailCard)
        addInfoRow(detailCard, "Last update", updatedValue)
        addDivider(detailCard)
        firmwareErrorValue = text("None", 14f, Color.rgb(226, 232, 240), true)
        addInfoRow(detailCard, "Firmware Wi-Fi error", firmwareErrorValue)

        val guide = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = rounded(Color.rgb(23, 37, 62), 18)
            setPadding(dp(18), dp(17), dp(18), dp(17))
        }
        guide.addView(text("QUICK CHECK", 11f, Color.rgb(37, 99, 235), true).apply { letterSpacing = 0.1f })
        guide.addView(text(
            "For a clean path check, turn off phone Wi-Fi and mobile data, connect to the ESP32 USB-OTG port, then open a website.",
            14f, Color.rgb(100, 116, 139), false
        ).apply { setLineSpacing(dp(4).toFloat(), 1f); setPadding(0, dp(8), 0, 0) })
        column.addView(guide, verticalParams(bottom = 16))

        val copyButton = button("Copy diagnostics").apply {
            background = rounded(Color.rgb(30, 41, 59), 14, Color.rgb(71, 85, 105))
            setTextColor(Color.rgb(100, 116, 139))
            setOnClickListener { copyDiagnostics() }
        }
        column.addView(copyButton, verticalParams(bottom = 12))
        diagnosticText = text(
            "Connect to the board’s USB-OTG network. The app does not use the COM serial port.",
            12f, Color.rgb(148, 163, 184), false
        ).apply { gravity = Gravity.CENTER; setPadding(dp(8), dp(4), dp(8), dp(4)); setLineSpacing(dp(3).toFloat(), 1f) }
        column.addView(diagnosticText)
        setContentView(scroll)
    }

    private fun scanWifi() {
        val network = activeNetwork
        if (network == null) {
            render()
            return
        }
        scanInProgress = true
        wifiError = null
        scanResults = emptyList()
        render()
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { BridgeApi(network).scan() }
            mainHandler.post {
                if (requestGeneration != generation || network != activeNetwork) return@post
                scanInProgress = false
                result.onSuccess {
                    scanResults = it
                    wifiError = if (it.isEmpty()) "No Wi-Fi networks were returned." else null
                    if (resumed) {
                        render()
                        if (it.isNotEmpty()) showNetworkPicker(it)
                    }
                }.onFailure {
                    wifiError = it.message ?: "Wi-Fi scan failed."
                    if (resumed) render()
                }
            }
        }
    }

    private fun toggleSharing() {
        val network = activeNetwork ?: return
        val enabled = apiStatus?.sharingEnabled ?: return
        if (commandInProgress) return
        commandInProgress = true
        sharingError = null
        render()
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { BridgeApi(network).setSharingEnabled(!enabled) }
            mainHandler.post {
                if (requestGeneration != generation || network != activeNetwork) return@post
                commandInProgress = false
                result.onSuccess { actual ->
                    sharingError = if (actual != !enabled) "The device did not change sharing as requested." else null
                    apiStatus = apiStatus?.copy(sharingEnabled = actual)
                    pollStatus()
                }.onFailure {
                    sharingError = it.message ?: "Could not change internet sharing."
                }
                if (resumed) render()
            }
        }
    }

    private fun chooseManufacturer() {
        val network = activeNetwork ?: return
        val current = apiStatus?.identity?.preference ?: return
        if (commandInProgress) return
        val names = BridgeApi.MANUFACTURERS
        AlertDialog.Builder(this)
            .setTitle("Manufacturer when rotating")
            .setSingleChoiceItems(names.toTypedArray(), names.indexOf(current).coerceAtLeast(0)) { dialog, which ->
                dialog.dismiss()
                val selected = names[which]
                if (selected == current) return@setSingleChoiceItems
                commandInProgress = true
                identityError = null
                render()
                val requestGeneration = generation
                ioExecutor.execute {
                    val result = runCatching { BridgeApi(network).setManufacturer(selected) }
                    mainHandler.post {
                        if (requestGeneration != generation || network != activeNetwork) return@post
                        commandInProgress = false
                        result.onSuccess { saved ->
                            apiStatus = apiStatus?.copy(identity = apiStatus?.identity?.copy(preference = saved))
                            pollStatus()
                        }.onFailure { identityError = it.message ?: "Could not save manufacturer choice." }
                        if (resumed) render()
                    }
                }
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun toggleIdentityMode() {
        val network = activeNetwork ?: return
        val current = apiStatus?.identity?.mode ?: return
        if (commandInProgress) return
        val requested = if (current == "original") "rotate" else "original"
        commandInProgress = true
        identityError = null
        render()
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { BridgeApi(network).setIdentityMode(requested) }
            mainHandler.post {
                if (requestGeneration != generation || network != activeNetwork) return@post
                commandInProgress = false
                result.onSuccess { saved ->
                    apiStatus = apiStatus?.copy(identity = apiStatus?.identity?.copy(mode = saved))
                    pollStatus()
                }.onFailure { identityError = it.message ?: "Could not save MAC behavior." }
                if (resumed) render()
            }
        }
    }

    private fun showSavedNetworks() {
        val network = activeNetwork ?: return
        if (commandInProgress) return
        commandInProgress = true
        wifiError = null
        render()
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { BridgeApi(network).savedNetworks() }
            mainHandler.post {
                if (requestGeneration != generation || network != activeNetwork) return@post
                commandInProgress = false
                result.onSuccess { records ->
                    if (resumed) {
                        if (records.isEmpty()) {
                            AlertDialog.Builder(this)
                                .setTitle("Saved networks")
                                .setMessage("No networks saved yet. Scan Wi-Fi to add one.")
                                .setPositiveButton("Close", null)
                                .show()
                        } else {
                            val labels = records.map { item ->
                                item.ssid + if (item.active) " · selected" else ""
                            }.toTypedArray()
                            AlertDialog.Builder(this)
                                .setTitle("Saved networks")
                                .setItems(labels) { _, which -> showSavedNetworkActions(records[which]) }
                                .setNegativeButton("Close", null)
                                .show()
                        }
                    }
                }.onFailure { wifiError = it.message ?: "Could not load saved networks." }
                if (resumed) render()
            }
        }
    }

    private fun showSavedNetworkActions(record: BridgeApi.SavedNetwork) {
        AlertDialog.Builder(this)
            .setTitle(record.ssid)
            .setItems(arrayOf("Connect using saved password", "Forget network")) { _, which ->
                if (which == 0) connectSavedNetwork(record.ssid)
                else AlertDialog.Builder(this)
                    .setTitle("Forget ${record.ssid}?")
                    .setMessage("The saved password will be removed from NEXBRIDGE.")
                    .setNegativeButton("Cancel", null)
                    .setPositiveButton("Forget") { _, _ -> forgetSavedNetwork(record.ssid) }
                    .show()
            }
            .setNegativeButton("Close", null)
            .show()
    }

    private fun connectSavedNetwork(ssid: String) {
        startConnection(ssid) { api -> api.connectSaved(ssid) }
    }

    private fun forgetSavedNetwork(ssid: String) {
        val network = activeNetwork ?: return
        if (commandInProgress) return
        commandInProgress = true
        wifiError = null
        render()
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { BridgeApi(network).forgetSaved(ssid) }
            mainHandler.post {
                if (requestGeneration != generation || network != activeNetwork) return@post
                commandInProgress = false
                result.onSuccess {
                    if (pendingSsid == ssid) {
                        connecting = false
                        pendingSsid = null
                    }
                    Toast.makeText(this, "Network forgotten", Toast.LENGTH_SHORT).show()
                    pollStatus()
                }.onFailure { wifiError = it.message ?: "Could not forget saved network." }
                if (resumed) render()
            }
        }
    }

    private fun showNetworkPicker(networks: List<BridgeApi.WifiNetwork>) {
        lateinit var picker: AlertDialog
        val list = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(20), dp(8), dp(20), dp(8)) }
        networks.forEach { item ->
            val suffix = buildString {
                append(if (item.secure) "Secured" else "Open")
                if (item.rssi != null) append("  ·  ${item.rssi} dBm")
            }
            val choice = button("${item.ssid}\n$suffix").apply {
                gravity = Gravity.START or Gravity.CENTER_VERTICAL
                textSize = 14f
                setPadding(dp(14), dp(8), dp(14), dp(8))
                setOnClickListener {
                    picker.dismiss()
                    promptForPassword(item)
                }
            }
            list.addView(choice, verticalParams(bottom = 8))
        }
        val scroll = ScrollView(this).apply {
            addView(list)
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(360))
        }
        picker = AlertDialog.Builder(this)
            .setTitle("Choose a Wi-Fi network")
            .setView(scroll)
            .setNegativeButton("Close", null)
            .create()
        picker.show()
    }

    private fun promptForPassword(network: BridgeApi.WifiNetwork) {
        val content = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(24), dp(8), dp(24), 0)
        }
        content.addView(text(network.ssid, 14f, Color.rgb(226, 232, 240), true))
        val passwordField = if (network.secure) EditText(this).apply {
            hint = "Wi-Fi password"
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
            filters = arrayOf(InputFilter.LengthFilter(63))
            setSingleLine(true)
            content.addView(this, verticalParams(bottom = 4))
        } else null
        if (!network.secure) content.addView(text("This is an open network.", 13f, Color.rgb(148, 163, 184), false))

        val dialog = AlertDialog.Builder(this)
            .setTitle("Connect to Wi-Fi")
            .setView(content)
            .setNegativeButton("Cancel", null)
            .setPositiveButton("Connect", null)
            .create()
        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val password = passwordField?.text?.toString().orEmpty()
                if (network.secure && password.isEmpty()) {
                    passwordField?.error = "Enter the Wi-Fi password"
                    return@setOnClickListener
                }
                passwordField?.text?.clear()
                dialog.dismiss()
                connectWifi(network.ssid, password)
            }
        }
        dialog.setOnDismissListener { passwordField?.text?.clear() }
        dialog.show()
    }

    private fun connectWifi(ssid: String, password: String) {
        startConnection(ssid) { api -> api.connect(ssid, password) }
    }

    private fun startConnection(ssid: String, request: (BridgeApi) -> Unit) {
        val network = activeNetwork ?: return
        commandInProgress = true
        connecting = true
        pendingSsid = ssid
        connectDeadlineElapsed = SystemClock.elapsedRealtime() + CONNECT_TIMEOUT_MS
        disconnecting = false
        apiError = null
        wifiError = null
        render()
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { request(BridgeApi(network)) }
            mainHandler.post {
                if (requestGeneration != generation || network != activeNetwork) return@post
                commandInProgress = false
                result.onSuccess {
                    apiError = null
                    pollStatus()
                }.onFailure {
                    connecting = false
                    pendingSsid = null
                    wifiError = it.message ?: "Could not send the connect request."
                }
                if (resumed) render()
            }
        }
    }

    private fun disconnectWifi() {
        val network = activeNetwork ?: return
        commandInProgress = true
        disconnecting = true
        disconnectDeadlineElapsed = SystemClock.elapsedRealtime() + DISCONNECT_TIMEOUT_MS
        connecting = false
        wifiError = null
        render()
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { BridgeApi(network).disconnect() }
            mainHandler.post {
                if (requestGeneration != generation || network != activeNetwork) return@post
                commandInProgress = false
                result.onSuccess { pollStatus() }
                    .onFailure { wifiError = it.message ?: "Could not send the disconnect request." }
                if (resumed) render()
            }
        }
    }

    private fun pollStatus() {
        val network = activeNetwork ?: return
        if (statusInFlight || !resumed) return
        statusInFlight = true
        val requestGeneration = generation
        ioExecutor.execute {
            val result = runCatching { BridgeApi(network).status() }
            mainHandler.post {
                statusInFlight = false
                if (requestGeneration != generation || network != activeNetwork) return@post
                result.onSuccess { status ->
                    updateTrafficRates(status)
                    apiStatus = status
                    apiError = null
                    if (connecting) {
                        if (status.connected && status.hasIp && status.ssid == pendingSsid) {
                            connecting = false
                            pendingSsid = null
                            wifiError = null
                        } else if (SystemClock.elapsedRealtime() >= connectDeadlineElapsed) {
                            connecting = false
                            pendingSsid = null
                            wifiError = "Timed out waiting for the ESP32 to connect to the selected Wi-Fi network."
                        }
                    }
                    if (disconnecting) {
                        if (!status.connected) {
                            disconnecting = false
                        } else if (SystemClock.elapsedRealtime() >= disconnectDeadlineElapsed) {
                            disconnecting = false
                            wifiError = "Timed out waiting for the ESP32 to disconnect from Wi-Fi."
                        }
                    }
                }.onFailure {
                    apiStatus = null
                    resetTrafficRates()
                    apiError = it.message ?: "The NEXBRIDGE API did not respond."
                    connecting = false
                    pendingSsid = null
                    disconnecting = false
                }
                if (resumed) render()
            }
        }
    }

    private fun selectActiveNetwork() {
        val selected = ethernetNetworks.entries
            .sortedByDescending { it.value.capabilities?.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) == true }
            .firstOrNull()?.key
        if (selected != activeNetwork) {
            activeNetwork = selected
            generation++
            apiStatus = null
            apiError = null
            wifiError = null
            sharingError = null
            identityError = null
            scanResults = emptyList()
            scanInProgress = false
            connecting = false
            disconnecting = false
            pendingSsid = null
            commandInProgress = false
            if (selected == null) lastChanged = currentTime()
            statusInFlight = false
            resetTrafficRates()
            render()
            if (selected != null) pollStatus()
        } else {
            render()
        }
    }

    private fun refreshCurrentNetworks() {
        val current = connectivityManager.allNetworks.filter {
            connectivityManager.getNetworkCapabilities(it)?.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET) == true
        }
        val refreshed = LinkedHashMap<Network, EthernetState>()
        current.forEach { network ->
            refreshed[network] = EthernetState(
                connectivityManager.getNetworkCapabilities(network),
                connectivityManager.getLinkProperties(network)
            )
        }
        ethernetNetworks.clear()
        ethernetNetworks.putAll(refreshed)
        lastChanged = currentTime()
        selectActiveNetwork()
    }

    private fun render() {
        if (!::statusTitle.isInitialized) return
        val selectedEntry = ethernetNetworks.entries
            .sortedByDescending { it.value.capabilities?.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) == true }
            .firstOrNull()
        val ethernetState = selectedEntry?.value
        val properties = ethernetState?.linkProperties
        val validated = ethernetState?.capabilities
            ?.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) == true

        when {
            activeNetwork == null -> {
                statusTitle.text = "USB Ethernet not found"
                statusBody.text = "Connect the phone to the board’s USB-OTG port. Android has not reported an Ethernet network yet."
                ethernetValue.text = "Not detected"
                ethernetValue.setTextColor(Color.rgb(185, 28, 28))
                internetValue.text = "Unavailable"
                internetValue.setTextColor(Color.rgb(148, 163, 184))
                wifiValue.text = "Unavailable"
                signalValue.text = "—"
            }
            apiStatus == null -> {
                statusTitle.text = "NEXBRIDGE API unreachable"
                statusBody.text = apiError ?: "USB Ethernet is present, but the device API has not responded yet."
                ethernetValue.text = "Connected"
                ethernetValue.setTextColor(Color.rgb(21, 128, 61))
                internetValue.text = if (validated) "Validated by Android" else "Not validated"
                internetValue.setTextColor(if (validated) Color.rgb(21, 128, 61) else Color.rgb(180, 83, 9))
                wifiValue.text = "Unknown"
                signalValue.text = "—"
            }
            disconnecting -> {
                statusTitle.text = "Disconnecting Wi-Fi…"
                statusBody.text = "The request was sent to NEXBRIDGE. Waiting for its updated status."
                setNormalEthernetValues(validated)
                wifiValue.text = "Disconnecting"
                signalValue.text = "—"
            }
            connecting && (apiStatus!!.ssid != pendingSsid || !apiStatus!!.connected || !apiStatus!!.hasIp) -> {
                statusTitle.text = "Connecting to Wi-Fi…"
                statusBody.text = "Waiting for NEXBRIDGE to join the selected router and obtain an IP address."
                setNormalEthernetValues(validated)
                wifiValue.text = pendingSsid ?: "Connecting"
                signalValue.text = "—"
            }
            apiStatus!!.connected && !apiStatus!!.hasIp -> {
                statusTitle.text = "Wi-Fi connected, waiting for IP"
                statusBody.text = "The ESP32 reports a Wi-Fi association but has not reported an upstream IP address yet."
                setNormalEthernetValues(validated)
                wifiValue.text = apiStatus!!.ssid ?: "Connected"
                signalValue.text = apiStatus!!.rssi?.let { "$it dBm" } ?: "—"
            }
            apiStatus!!.connected -> {
                statusTitle.text = if (validated) "Internet validated" else "Wi-Fi connected"
                statusBody.text = if (validated)
                    "NEXBRIDGE is connected upstream and Android reports validated internet on Ethernet."
                else
                    "NEXBRIDGE reports upstream Wi-Fi connected. Android has not validated internet on Ethernet yet."
                setNormalEthernetValues(validated)
                wifiValue.text = apiStatus!!.ssid ?: "Connected"
                signalValue.text = apiStatus!!.rssi?.let { "$it dBm" } ?: "—"
            }
            else -> {
                val noSavedNetwork = apiStatus?.ssid == null
                val wifiDisabled = apiStatus?.wifiEnabled == false
                statusTitle.text = when {
                    noSavedNetwork -> "Choose an upstream Wi-Fi network"
                    wifiDisabled -> "Upstream Wi-Fi disabled"
                    else -> "Upstream Wi-Fi offline"
                }
                statusBody.text = when {
                    noSavedNetwork -> "USB Ethernet and NEXBRIDGE controls are ready. Scan for your router and enter its password to configure the upstream connection."
                    wifiDisabled -> "USB Ethernet and NEXBRIDGE controls are ready. Scan for a router when you want to connect."
                    else -> "The ESP32 is still available over USB. Its Wi-Fi credentials remain stored; it can reconnect when the router is back, or scan to select another network."
                }
                setNormalEthernetValues(validated)
                wifiValue.text = when {
                    noSavedNetwork -> "Not configured"
                    wifiDisabled -> "Disabled"
                    else -> "Not connected"
                }
                signalValue.text = "—"
            }
        }

        val canConfigure = activeNetwork != null && apiStatus != null && !commandInProgress && !scanInProgress
        val sharingEnabled = apiStatus?.sharingEnabled
        sharingValue.text = when {
            activeNetwork == null -> "USB device unavailable"
            apiStatus == null -> "Device status unavailable"
            sharingEnabled == true -> "Sharing enabled"
            sharingEnabled == false -> "Sharing disabled"
            else -> "Sharing status unknown"
        }
        sharingValue.setTextColor(if (sharingEnabled == true) Color.rgb(74, 222, 128) else Color.WHITE)
        sharingHelp.text = sharingError ?: "Controls IPv4 internet sharing. USB management and upstream Wi-Fi remain available when inactive."
        sharingHelp.setTextColor(if (sharingError != null) Color.rgb(248, 113, 113) else Color.rgb(148, 163, 184))
        sharingButton.text = when {
            commandInProgress -> "Updating…"
            sharingEnabled == true -> "Deactivate sharing"
            else -> "Activate sharing"
        }
        sharingButton.isEnabled = canConfigure && sharingEnabled != null
        sharingButton.alpha = if (sharingButton.isEnabled) 1f else 0.55f
        val identity = apiStatus?.identity
        identityPreferenceValue.text = identity?.preference ?: "Unavailable"
        identityModeValue.text = when (identity?.mode) {
            "original" -> "Original ESP32 MAC"
            "rotate" -> "Rotate every connection"
            else -> "Unavailable"
        }
        currentMacValue.text = identity?.current?.mac ?: "—"
        currentManufacturerValue.text = identity?.current?.manufacturer ?: "—"
        currentHostnameValue.text = identity?.current?.hostname ?: "—"
        previousMacValue.text = identity?.previous?.mac ?: "—"
        previousManufacturerValue.text = identity?.previous?.manufacturer ?: "—"
        previousHostnameValue.text = identity?.previous?.hostname ?: "—"
        identityHelp.text = identityError ?: when {
            identity == null -> "Identity details require NEXBRIDGE 1.1 firmware."
            identity.mode == null -> "MAC behavior requires the matching NEXBRIDGE firmware."
            identity.mode == "original" -> "The ESP32 factory MAC will be used on future connections, including after reboot. The active connection stays unchanged until reconnect. Manufacturer preference applies only when randomization is enabled."
            identity.current == null -> "No new Wi-Fi attempt has started since this boot. The previous identity may be saved from before restart."
            else -> "This MAC stays unchanged during an active connection. A new identity and your manufacturer choice apply on the next attempt."
        }
        identityHelp.setTextColor(if (identityError != null) Color.rgb(248, 113, 113) else Color.rgb(148, 163, 184))
        manufacturerButton.isEnabled = canConfigure && identity != null
        manufacturerButton.alpha = if (manufacturerButton.isEnabled) 1f else 0.55f
        identityModeButton.text = when {
            commandInProgress -> "Updating…"
            identity?.mode == "original" -> "Enable MAC randomization"
            else -> "Use original MAC"
        }
        identityModeButton.isEnabled = canConfigure && identity?.mode != null
        identityModeButton.alpha = if (identityModeButton.isEnabled) 1f else 0.55f
        scanButton.isEnabled = canConfigure
        scanButton.alpha = if (canConfigure) 1f else 0.55f
        savedNetworksButton.isEnabled = canConfigure && apiStatus?.savedNetworksSupported == true
        savedNetworksButton.alpha = if (savedNetworksButton.isEnabled) 1f else 0.55f
        savedNetworksHelp.text = if (apiStatus?.savedNetworksSupported == true)
            "Up to eight saved routers. Select one to reconnect or forget its password."
        else "Saved networks require the updated 1.1 firmware."
        disconnectButton.text = if (apiStatus?.connected == true) "Disconnect" else "Stop retrying"
        disconnectButton.isEnabled = canConfigure &&
            (apiStatus?.wifiEnabled == true || apiStatus?.connected == true || disconnecting)
        disconnectButton.alpha = if (disconnectButton.isEnabled) 1f else 0.55f
        updatedValue.text = lastChanged
        interfaceValue.text = properties?.interfaceName ?: "—"
        addressValue.text = properties?.linkAddresses
            ?.map { it.address }
            ?.filterIsInstance<Inet4Address>()
            ?.firstOrNull()?.hostAddress ?: "Not assigned"
        upstreamIpValue.text = apiStatus?.ip ?: "—"
        upstreamGatewayValue.text = apiStatus?.gateway ?: "—"
        usbIpValue.text = apiStatus?.usbIp ?: "—"
        usbDhcpValue.text = apiStatus?.usbDhcp?.let { if (it) "Enabled" else "Disabled" } ?: "Unknown"
        usbDnsValue.text = apiStatus?.usbDns ?: "—"
        deviceValue.text = listOfNotNull(apiStatus?.deviceName, apiStatus?.chip).joinToString(" / ").ifBlank { "—" }
        firmwareValue.text = apiStatus?.firmware ?: "—"
        uptimeValue.text = apiStatus?.uptimeMs?.let(::formatUptime) ?: "—"
        rxTotalValue.text = apiStatus?.rxBytes?.let(::formatBytes) ?: "—"
        txTotalValue.text = apiStatus?.txBytes?.let(::formatBytes) ?: "—"
        rxRateValue.text = rxBytesPerSecond?.let { "${formatRate(it)} · USB" } ?: "Waiting for 5-second sample"
        txRateValue.text = txBytesPerSecond?.let { "${formatRate(it)} · USB" } ?: "Waiting for 5-second sample"
        firmwareErrorValue.text = if (apiStatus?.connected == false) apiStatus?.lastError ?: "None" else "—"
        firmwareErrorValue.setTextColor(if (apiStatus?.connected == false && apiStatus?.lastError != null) Color.rgb(185, 28, 28) else Color.rgb(226, 232, 240))
        gatewayValue.text = properties?.routes
            ?.firstOrNull { it.isDefaultRoute && it.gateway?.isAnyLocalAddress == false }
            ?.gateway?.hostAddress ?: "Not reported"
        diagnosticText.text = when {
            activeNetwork == null -> "Use the USB-OTG connector. The separate COM connector is for serial programming, not this network API."
            apiStatus == null -> "Android sees Ethernet, but the USB-side API at 192.168.7.1 did not respond. Check NCM routing and the firmware API."
            wifiError != null -> wifiError!!
            else -> "Wi-Fi credentials are sent to 192.168.7.1 over the detected Ethernet network and saved on the ESP32, not in this app."
        }
    }

    private fun setNormalEthernetValues(validated: Boolean) {
        ethernetValue.text = "Connected"
        ethernetValue.setTextColor(Color.rgb(21, 128, 61))
        internetValue.text = if (validated) "Validated by Android" else "Not validated"
        internetValue.setTextColor(if (validated) Color.rgb(21, 128, 61) else Color.rgb(180, 83, 9))
    }

    private fun copyDiagnostics() {
        val selected = ethernetNetworks.entries
            .sortedByDescending { it.value.capabilities?.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) == true }
            .firstOrNull()?.value
        val properties = selected?.linkProperties
        val ipv4 = properties?.linkAddresses
            ?.map { it.address }
            ?.filterIsInstance<Inet4Address>()
            ?.firstOrNull()?.hostAddress ?: "none"
        val gateway = properties?.routes
            ?.firstOrNull { it.isDefaultRoute && it.gateway?.isAnyLocalAddress == false }
            ?.gateway?.hostAddress ?: "none"
        val report = "NEXBRIDGE diagnostics\n" +
            "Device: ${Build.MANUFACTURER} ${Build.MODEL}\n" +
            "Android: ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})\n" +
            "USB Ethernet: ${if (activeNetwork == null) "not detected" else "connected"}\n" +
            "API: ${if (apiStatus == null) (apiError ?: "unreachable") else "reachable"}\n" +
            "Wi-Fi connected: ${apiStatus?.connected ?: "unknown"}\n" +
            "IPv4 sharing enabled: ${apiStatus?.sharingEnabled ?: "unknown"}\n" +
            "Manufacturer preference: ${apiStatus?.identity?.preference ?: "unknown"}\n" +
            "MAC behavior: ${apiStatus?.identity?.mode ?: "unknown"}\n" +
            "Current STA MAC: ${apiStatus?.identity?.current?.mac ?: "none"}\n" +
            "Current manufacturer: ${apiStatus?.identity?.current?.manufacturer ?: "none"}\n" +
            "Current hostname: ${apiStatus?.identity?.current?.hostname ?: "none"}\n" +
            "Previous STA MAC: ${apiStatus?.identity?.previous?.mac ?: "none"}\n" +
            "Previous manufacturer: ${apiStatus?.identity?.previous?.manufacturer ?: "none"}\n" +
            "Previous hostname: ${apiStatus?.identity?.previous?.hostname ?: "none"}\n" +
            "Upstream SSID: ${apiStatus?.ssid ?: "none"}\n" +
            "ESP32 USB IP: ${apiStatus?.usbIp ?: "none"}\n" +
            "ESP32 USB mask: ${apiStatus?.usbMask ?: "none"}\n" +
            "USB DHCP: ${apiStatus?.usbDhcp ?: "unknown"}\n" +
            "USB DNS: ${apiStatus?.usbDns ?: "none"}\n" +
            "USB RX bytes (phone to ESP32): ${apiStatus?.rxBytes ?: "unknown"}\n" +
            "USB TX bytes (ESP32 to phone): ${apiStatus?.txBytes ?: "unknown"}\n" +
            "Firmware: ${apiStatus?.firmware ?: "unknown"}\n" +
            "Device: ${apiStatus?.deviceName ?: "unknown"} (${apiStatus?.chip ?: "unknown"})\n" +
            "Uptime ms: ${apiStatus?.uptimeMs ?: "unknown"}\n" +
            "Firmware Wi-Fi error: ${apiStatus?.lastError ?: "none"}\n" +
            "ESP32 upstream IP: ${apiStatus?.ip ?: "none"}\n" +
            "ESP32 upstream gateway: ${apiStatus?.gateway ?: "none"}\n" +
            "Internet validated: ${selected?.capabilities?.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) == true}\n" +
            "Interface: ${properties?.interfaceName ?: "none"}\n" +
            "Phone IPv4: $ipv4\n" +
            "Gateway: $gateway\n" +
            "Last update: $lastChanged"
        val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clipboard.setPrimaryClip(ClipData.newPlainText("NEXBRIDGE diagnostics", report))
        Toast.makeText(this, "Diagnostics copied", Toast.LENGTH_SHORT).show()
    }

    private fun card(parent: LinearLayout, heading: String): LinearLayout {
        val card = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = rounded(Color.rgb(22, 32, 49), 20)
            setPadding(dp(18), dp(17), dp(18), dp(8))
        }
        card.addView(text(heading, 11f, Color.rgb(148, 163, 184), true).apply {
            letterSpacing = 0.1f
            setPadding(0, 0, 0, dp(4))
        })
        parent.addView(card, verticalParams(bottom = 14))
        return card
    }

    private fun addInfoRow(parent: LinearLayout, label: String, value: TextView) {
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, dp(12), 0, dp(12))
        }
        row.addView(text(label, 13f, Color.rgb(148, 163, 184), false),
            LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        value.gravity = Gravity.END or Gravity.CENTER_VERTICAL
        row.addView(value, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.15f))
        parent.addView(row)
    }

    private fun addDivider(parent: LinearLayout) {
        val divider = View(this).apply { setBackgroundColor(Color.rgb(51, 65, 85)) }
        parent.addView(divider, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(1)))
    }

    private fun button(label: String): Button = Button(this).apply {
        text = label
        isAllCaps = false
        textSize = 13f
        typeface = Typeface.DEFAULT_BOLD
        setTextColor(Color.WHITE)
        background = rounded(Color.rgb(37, 99, 235), 14)
        stateListAnimator = null
        minHeight = dp(48)
        setPadding(dp(8), 0, dp(8), 0)
    }

    private fun text(value: String, size: Float, color: Int, bold: Boolean): TextView =
        TextView(this).apply {
            text = value
            textSize = size
            setTextColor(color)
            if (bold) typeface = Typeface.DEFAULT_BOLD
        }

    private fun rounded(color: Int, radiusDp: Int, stroke: Int? = null): GradientDrawable =
        GradientDrawable().apply {
            setColor(color)
            cornerRadius = dp(radiusDp).toFloat()
            if (stroke != null) setStroke(dp(1), stroke)
        }

    private fun verticalParams(bottom: Int) =
        LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT)
            .apply { bottomMargin = dp(bottom) }

    private fun currentTime(): String = DateFormat.getTimeInstance(DateFormat.MEDIUM).format(Date())

    private fun resetTrafficRates() {
        rateBaselineAt = 0L
        rateBaselineRx = null
        rateBaselineTx = null
        rxBytesPerSecond = null
        txBytesPerSecond = null
    }

    private fun updateTrafficRates(status: BridgeApi.Status) {
        val now = SystemClock.elapsedRealtime()
        val rx = status.rxBytes
        val tx = status.txBytes
        if (rx == null || tx == null) {
            resetTrafficRates()
            return
        }
        if (rateBaselineAt == 0L || rateBaselineRx == null || rateBaselineTx == null || rx < rateBaselineRx!! || tx < rateBaselineTx!!) {
            rateBaselineAt = now
            rateBaselineRx = rx
            rateBaselineTx = tx
            rxBytesPerSecond = null
            txBytesPerSecond = null
            return
        }
        val elapsed = now - rateBaselineAt
        if (elapsed >= RATE_WINDOW_MS) {
            rxBytesPerSecond = (((rx - rateBaselineRx!!).toDouble() * 1_000.0) / elapsed).toLong().coerceAtLeast(0)
            txBytesPerSecond = (((tx - rateBaselineTx!!).toDouble() * 1_000.0) / elapsed).toLong().coerceAtLeast(0)
            rateBaselineAt = now
            rateBaselineRx = rx
            rateBaselineTx = tx
        }
    }

    private fun formatBytes(bytes: Long): String = when {
        bytes >= 1_000_000_000L -> "%.2f GB (%d B)".format(bytes / 1_000_000_000.0, bytes)
        bytes >= 1_000_000L -> "%.2f MB (%d B)".format(bytes / 1_000_000.0, bytes)
        bytes >= 1_000L -> "%.2f kB (%d B)".format(bytes / 1_000.0, bytes)
        else -> "$bytes B"
    }

    private fun formatRate(bytesPerSecond: Long): String = when {
        bytesPerSecond >= 1_000_000L -> "%.2f MB/s".format(bytesPerSecond / 1_000_000.0)
        bytesPerSecond >= 1_000L -> "%.2f kB/s".format(bytesPerSecond / 1_000.0)
        else -> "$bytesPerSecond B/s"
    }

    private fun formatUptime(uptimeMs: Long): String {
        val totalSeconds = uptimeMs.coerceAtLeast(0L) / 1_000L
        val days = totalSeconds / 86_400
        val hours = totalSeconds / 3_600 % 24
        val minutes = totalSeconds / 60 % 60
        val seconds = totalSeconds % 60
        return if (days > 0) "${days}d ${hours}h ${minutes}m" else "%02d:%02d:%02d".format(hours, minutes, seconds)
    }

    private fun dp(value: Int): Int = (value * resources.displayMetrics.density).toInt()

    private companion object {
        const val CONNECT_TIMEOUT_MS = 30_000L
        const val DISCONNECT_TIMEOUT_MS = 15_000L
        const val RATE_WINDOW_MS = 5_000L
    }
}


