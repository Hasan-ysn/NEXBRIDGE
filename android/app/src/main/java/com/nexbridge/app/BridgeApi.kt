package com.nexbridge.app

import android.net.Network
import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedReader
import java.io.InputStreamReader
import java.net.HttpURLConnection
import java.net.URL
import android.os.SystemClock

internal class BridgeApi(private val network: Network) {
    data class IdentityRecord(val mac: String, val manufacturer: String, val hostname: String)
    data class IdentityState(
        val preference: String,
        val mode: String?,
        val current: IdentityRecord?,
        val previous: IdentityRecord?
    )

    data class Status(
        val deviceName: String?,
        val chip: String?,
        val firmware: String?,
        val uptimeMs: Long?,
        val usbIp: String?,
        val usbMask: String?,
        val usbDhcp: Boolean?,
        val usbDns: String?,
        val rxBytes: Long?,
        val txBytes: Long?,
        val wifiEnabled: Boolean?,
        val sharingEnabled: Boolean?,
        val connected: Boolean,
        val hasIp: Boolean,
        val ssid: String?,
        val ip: String?,
        val gateway: String?,
        val rssi: Int?,
        val lastError: String?,
        val identity: IdentityState?,
        val savedNetworksSupported: Boolean
    )

    data class WifiNetwork(
        val ssid: String,
        val rssi: Int?,
        val secure: Boolean
    )

    data class SavedNetwork(val ssid: String, val active: Boolean)

    fun status(): Status {
        val json = request("GET", "/api/status", null, STATUS_TIMEOUT_MS)
        json.throwIfApiError()
        val wifi = json.optJSONObject("wifi")
            ?: throw ApiException("The status response is missing 'wifi'.")
        val usb = json.optJSONObject("usb")
        val device = json.optJSONObject("device")
        if (!wifi.has("connected")) throw ApiException("The status response is missing 'wifi.connected'.")
        return Status(
            deviceName = device?.optStringOrNull("name"),
            chip = device?.optStringOrNull("chip"),
            firmware = device?.optStringOrNull("firmware"),
            uptimeMs = json.optLongOrNull("uptime_ms"),
            usbIp = usb?.optStringOrNull("ip"),
            usbMask = usb?.optStringOrNull("mask"),
            usbDhcp = usb?.optBooleanOrNull("dhcp"),
            usbDns = usb?.optStringOrNull("dns"),
            rxBytes = usb?.optLongOrNull("rx_bytes"),
            txBytes = usb?.optLongOrNull("tx_bytes"),
            wifiEnabled = wifi.optBooleanOrNull("enabled"),
            sharingEnabled = json.optJSONObject("sharing")?.optBooleanOrNull("enabled"),
            connected = wifi.optBoolean("connected", false),
            hasIp = wifi.optBoolean("has_ip", false),
            ssid = wifi.optStringOrNull("ssid"),
            ip = wifi.optStringOrNull("ip"),
            gateway = wifi.optStringOrNull("gw"),
            rssi = wifi.optIntOrNull("rssi"),
            lastError = wifi.optStringOrNull("last_error"),
            identity = json.optJSONObject("identity")?.let { identity ->
                IdentityState(
                    preference = identity.optStringOrNull("preference") ?: "All",
                    mode = identity.optStringOrNull("mode")?.takeIf { it in IDENTITY_MODES },
                    current = identity.optJSONObject("current")?.toIdentityRecord(),
                    previous = identity.optJSONObject("previous")?.toIdentityRecord()
                )
            },
            savedNetworksSupported = json.optJSONObject("features")?.optBoolean("saved_networks", false) == true
        )
    }

    fun setManufacturer(manufacturer: String): String {
        if (manufacturer !in MANUFACTURERS) throw ApiException("Choose a supported manufacturer.")
        val json = request("POST", "/api/identity/preference",
            JSONObject().put("manufacturer", manufacturer), STATUS_TIMEOUT_MS)
        json.throwIfApiError()
        if (!json.optBoolean("ok", false)) throw ApiException("The device did not save the preference.")
        return json.optStringOrNull("manufacturer")
            ?: throw ApiException("The preference response is incomplete.")
    }

    fun setIdentityMode(mode: String): String {
        if (mode !in IDENTITY_MODES) throw ApiException("Choose a supported MAC behavior.")
        val json = request("POST", "/api/identity/mode",
            JSONObject().put("mode", mode), STATUS_TIMEOUT_MS)
        json.throwIfApiError()
        if (!json.optBoolean("ok", false)) throw ApiException("The device did not save the MAC behavior.")
        return json.optStringOrNull("mode")?.takeIf { it in IDENTITY_MODES }
            ?: throw ApiException("The MAC behavior response is incomplete.")
    }

    fun savedNetworks(): List<SavedNetwork> {
        val json = request("GET", "/api/networks", null, STATUS_TIMEOUT_MS)
        json.throwIfApiError()
        val array = json.optJSONArray("networks")
            ?: throw ApiException("The saved-network response is incomplete.")
        return buildList {
            for (i in 0 until array.length()) {
                val item = array.optJSONObject(i) ?: continue
                val ssid = item.optStringOrNull("ssid") ?: continue
                add(SavedNetwork(ssid, item.optBoolean("active", false)))
            }
        }
    }

    fun connectSaved(ssid: String) {
        val json = request("POST", "/api/networks/connect", JSONObject().put("ssid", ssid), STATUS_TIMEOUT_MS)
        json.throwIfApiError()
        if (!json.optBoolean("ok", false)) throw ApiException("The saved-network connect response is incomplete.")
    }

    fun forgetSaved(ssid: String) {
        val json = request("POST", "/api/networks/forget", JSONObject().put("ssid", ssid), STATUS_TIMEOUT_MS)
        json.throwIfApiError()
        if (!json.optBoolean("ok", false)) throw ApiException("The network forget response is incomplete.")
    }

    fun scan(): List<WifiNetwork> {
        val deadline = SystemClock.elapsedRealtime() + SCAN_TIMEOUT_MS
        var json = request("GET", "/api/scan", null, REQUEST_TIMEOUT_MS)
        json.throwIfApiError()
        while (json.optBoolean("scanning", false)) {
            val remaining = deadline - SystemClock.elapsedRealtime()
            if (remaining <= 0) throw ApiException("Wi-Fi scan timed out.")
            Thread.sleep(minOf(SCAN_POLL_INTERVAL_MS, remaining))
            json = request("GET", "/api/scan", null, minOf(REQUEST_TIMEOUT_MS, remaining.toInt()))
            json.throwIfApiError()
        }
        val array = json.optJSONArray("networks")
            ?: throw ApiException("The scan response is missing 'networks'.")
        return array.toWifiNetworks()
    }

    fun connect(ssid: String, password: String) {
        if (ssid.toByteArray(Charsets.UTF_8).size !in 1..32) {
            throw ApiException("The selected Wi-Fi name must be 1–32 UTF-8 bytes.")
        }
        if (password.toByteArray(Charsets.UTF_8).size > 63) {
            throw ApiException("The Wi-Fi password must be no more than 63 UTF-8 bytes.")
        }
        request(
            "POST",
            "/api/connect",
            JSONObject().put("ssid", ssid).put("password", password),
            STATUS_TIMEOUT_MS
        ).throwIfApiError()
    }

    fun disconnect() {
        request("POST", "/api/disconnect", JSONObject(), STATUS_TIMEOUT_MS).throwIfApiError()
    }

    fun setSharingEnabled(enabled: Boolean): Boolean {
        val response = request("POST", "/api/sharing", JSONObject().put("enabled", enabled), STATUS_TIMEOUT_MS)
        response.throwIfApiError()
        if (!response.optBoolean("ok", false) || !response.has("enabled")) {
            throw ApiException("The sharing response is incomplete.")
        }
        return response.getBoolean("enabled")
    }

    private fun request(method: String, path: String, body: JSONObject?, timeoutMs: Int): JSONObject {
        val connection = network.openConnection(URL("$BASE_URL$path")) as HttpURLConnection
        try {
            connection.requestMethod = method
            connection.connectTimeout = timeoutMs
            connection.readTimeout = timeoutMs
            connection.useCaches = false
            connection.instanceFollowRedirects = false
            connection.setRequestProperty("Accept", "application/json")
            connection.setRequestProperty("Connection", "close")
            if (body != null) {
                val bytes = body.toString().toByteArray(Charsets.UTF_8)
                connection.doOutput = true
                connection.setRequestProperty("Content-Type", "application/json; charset=utf-8")
                connection.setFixedLengthStreamingMode(bytes.size)
                connection.outputStream.use { it.write(bytes) }
            }

            val responseCode = connection.responseCode
            if (responseCode !in 200..299) {
                val errorJson = runCatching {
                    connection.errorStream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() }
                        ?.let { JSONObject(it) }
                }.getOrNull()
                val serverError = errorJson?.optStringOrNull("error")
                val message = when (serverError) {
                    "scan_unavailable" -> "The Wi-Fi radio is busy. Try scanning again in a few seconds."
                    "network_limit_reached" -> "NEXBRIDGE has eight saved networks. Forget one before adding another."
                    "network_not_found" -> "That saved network is no longer on NEXBRIDGE. Refresh the list."
                    "invalid_manufacturer" -> "Choose a supported manufacturer."
                    "invalid_mode" -> "Choose a supported MAC behavior."
                    "wifi_busy", "scan_busy" -> "The Wi-Fi radio is busy. Try again in a few seconds."
                    else -> when {
                        responseCode == 404 && path.startsWith("/api/networks") ->
                            "Saved networks require the updated NEXBRIDGE 1.1 firmware."
                        responseCode == 404 && path == "/api/identity/mode" ->
                            "MAC mode control requires the matching NEXBRIDGE firmware."
                        else -> serverError ?: "NEXBRIDGE returned HTTP $responseCode for $path."
                    }
                }
                throw ApiException(message)
            }
            val responseText = connection.inputStream.use { input ->
                val reader = BufferedReader(InputStreamReader(input, Charsets.UTF_8))
                val result = StringBuilder()
                val buffer = CharArray(2048)
                while (true) {
                    val read = reader.read(buffer)
                    if (read < 0) break
                    if (result.length + read > MAX_RESPONSE_CHARS) {
                        throw ApiException("NEXBRIDGE response is too large.")
                    }
                    result.append(buffer, 0, read)
                }
                result.toString()
            }
            if (responseText.isBlank()) return JSONObject()
            return try {
                JSONObject(responseText)
            } catch (_: Exception) {
                throw ApiException("NEXBRIDGE returned invalid JSON for $path.")
            }
        } catch (e: ApiException) {
            throw e
        } catch (e: Exception) {
            throw ApiException("Could not reach NEXBRIDGE at $API_ADDRESS (${e.javaClass.simpleName}).")
        } finally {
            connection.disconnect()
        }
    }

    private fun JSONArray.toWifiNetworks(): List<WifiNetwork> {
        val result = ArrayList<WifiNetwork>(length())
        for (index in 0 until length()) {
            val item = optJSONObject(index) ?: continue
            val ssid = item.optStringOrNull("ssid") ?: continue
            val auth = item.opt("auth")
            val secure = when (auth) {
                is Number -> auth.toInt() != 0
                is String -> !auth.equals("open", ignoreCase = true) && auth != "0"
                else -> item.optBoolean("secure", false)
            }
            result.add(
                WifiNetwork(
                    ssid = ssid,
                    rssi = item.optIntOrNull("rssi"),
                    secure = secure
                )
            )
        }
        return result.sortedByDescending { it.rssi ?: Int.MIN_VALUE }
    }

    private fun JSONObject.toIdentityRecord(): IdentityRecord? {
        val mac = optStringOrNull("mac") ?: return null
        val manufacturer = optStringOrNull("manufacturer") ?: return null
        val hostname = optStringOrNull("hostname") ?: return null
        return IdentityRecord(mac, manufacturer, hostname)
    }

    private fun JSONObject.optStringOrNull(name: String): String? =
        if (!has(name) || isNull(name)) null else optString(name).takeIf { it.isNotBlank() }

    private fun JSONObject.optIntOrNull(name: String): Int? =
        if (!has(name) || isNull(name)) null else optInt(name)

    private fun JSONObject.optLongOrNull(name: String): Long? =
        if (!has(name) || isNull(name)) null else optLong(name)

    private fun JSONObject.optBooleanOrNull(name: String): Boolean? =
        if (!has(name) || isNull(name)) null else optBoolean(name)

    private fun JSONObject.throwIfApiError() {
        if (has("ok") && !optBoolean("ok", true)) {
            throw ApiException(optStringOrNull("error") ?: "The device rejected the request.")
        }
    }

    class ApiException(message: String) : Exception(message)

    companion object {
        const val API_ADDRESS = "http://192.168.7.1"
        val MANUFACTURERS = listOf("All", "Samsung", "Apple", "Huawei", "Xiaomi", "Sony",
            "Google", "OnePlus", "OPPO", "Infinix", "Nokia")
        val IDENTITY_MODES = setOf("rotate", "original")
        private const val BASE_URL = API_ADDRESS
        private const val STATUS_TIMEOUT_MS = 5_000
        private const val REQUEST_TIMEOUT_MS = 5_000
        private const val SCAN_TIMEOUT_MS = 15_000L
        private const val SCAN_POLL_INTERVAL_MS = 400L
        private const val MAX_RESPONSE_CHARS = 64 * 1024
    }
}
