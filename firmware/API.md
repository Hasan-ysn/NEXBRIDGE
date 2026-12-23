# USB control API

The ESP32 exposes a routed USB CDC-NCM network at `192.168.7.1/24`. The USB link and DHCP server stay up when upstream Wi-Fi is disconnected. DHCP leases are served to the phone; the Wi-Fi STA gets its address separately from the upstream access point. IPv4 forwarding and NAPT are enabled on the USB interface. DHCP advertises the upstream Wi-Fi resolver once the STA obtains an IP, with `1.1.1.1` as a fallback resolver for earlier leases.

The HTTP server binds only to the USB NCM network interface and checks that requests target the USB address, including IPv4-mapped IPv6 sockets. Base URL: `http://192.168.7.1/api`. It uses plain HTTP and is intended only for the local USB link.

## Endpoints

| Request | Purpose |
| --- | --- |
| `GET /status` | Returns USB, upstream Wi-Fi, manufacturer preference, and current/previous STA identity state. |
| `POST /identity/preference` | JSON body `{"manufacturer":"All"}` or one of the ten canonical manufacturer labels. Saves the choice for future connection attempts; it does not disconnect an active connection. |
| `POST /identity/mode` | JSON body `{"mode":"original"}` or `{"mode":"rotate"}`. Original uses the ESP32 factory Wi-Fi MAC on future attempts and after reboot; rotate generates a new identity on the next attempt. Neither choice changes an active connection. |
| `GET /networks` | Lists up to eight saved SSID profiles as `{networks:[{ssid,active}]}`. `active` means selected for retries, not necessarily connected. Passwords are never returned. |
| `POST /networks/connect` | JSON body `{"ssid":"network"}`. Selects a saved profile and starts a new Wi-Fi connection attempt; returns HTTP 202. |
| `POST /networks/forget` | JSON body `{"ssid":"network"}`. Deletes a saved profile; forgetting the selected profile stops retries. |
| `GET /scan` | Starts a scan when none is pending; poll until `scanning` is false. Results are capped at 20 networks. |
| `POST /connect` | JSON body `{"ssid":"network","password":"secret"}`. Creates or updates a saved profile, selects it, and starts/restarts station connection. Empty password is allowed for open networks. |
| `POST /disconnect` | Stops station reconnect and disconnects while retaining the saved credentials. |
| `POST /sharing` | JSON body `{"enabled":true}` or `{"enabled":false}`. Enables or disables USB-to-Wi-Fi IPv4 NAPT while keeping the USB management API and Wi-Fi station available. The choice is stored in NVS. |

Illustrative status response with fictional network and identity values:

```json
{"device":{"name":"NEXBRIDGE","chip":"ESP32-S3","firmware":"1.1-original-preview"},"features":{"saved_networks":true},"uptime_ms":123456,"sharing":{"enabled":true,"active":true},"usb":{"ip":"192.168.7.1","mask":"255.255.255.0","dhcp":true,"dns":"192.168.1.1","rx_bytes":123456,"tx_bytes":234567},"wifi":{"enabled":true,"connected":true,"has_ip":true,"ssid":"network","ip":"192.168.1.20","gw":"192.168.1.1","rssi":-48,"last_error":null},"identity":{"mode":"rotate","preference":"All","current":{"mac":"02:00:00:00:00:01","manufacturer":"Apple","hostname":"NB-Apple-01"},"previous":{"mac":"02:00:00:00:00:02","manufacturer":"Samsung","hostname":"NB-Samsung-01"}}}
```

`firmware` is the ESP-IDF application version string. `features.saved_networks` is true when the saved-profile routes are available. `uptime_ms` is milliseconds since boot. USB byte counters are cumulative since boot: `rx_bytes` counts frames received from the phone and `tx_bytes` counts frames successfully submitted to the phone. `usb.dns` is the DNS resolver currently offered by USB DHCP, or `null` if unavailable. `wifi.last_error` is a short Wi-Fi disconnect reason, or `null`; it clears after the station obtains an IP address. These fields contain no credentials.

`sharing.enabled` is the persisted NAPT setting. `sharing.active` means sharing is enabled and the station has an IP address; it does not independently prove internet access. The Android app reports Android's internet validation separately. A successful `POST /sharing` returns HTTP 200 and `{"ok":true,"enabled":true}` or `{"ok":true,"enabled":false}`.

`identity.current` is the selected identity for the latest Wi-Fi connection attempt in this boot, even if that attempt has not connected. Use `wifi.connected` and `wifi.has_ip` for link state. `identity.previous` is the immediately preceding generated identity; when Wi-Fi is disabled at boot, `current` is `null` and `previous` shows the last saved identity if available. The manufacturer label indicates the generated MAC's selected OUI group, not ownership of the complete address. `POST /identity/preference` accepts `All`, `Samsung`, `Apple`, `Huawei`, `Xiaomi`, `Sony`, `Google`, `OnePlus`, `OPPO`, `Infinix`, or `Nokia`. It returns `{"ok":true,"manufacturer":"Apple","applies_on":"next_connection"}` on success. Invalid values return HTTP 400; a failed NVS save returns HTTP 500. The existing preference remains effective on error.

`identity.mode` is `rotate` by default or `original` when MAC spoofing is disabled and the ESP32 factory STA MAC is used. `POST /identity/mode` accepts only `{"mode":"original"}` or `{"mode":"rotate"}` and returns `{"ok":true,"mode":"original","applies_on":"next_connection"}` on success. The saved manufacturer preference applies when rotation resumes. Both choices are stored in NVS and leave the active connection unchanged. Original mode restores the default station hostname behavior used in version 1.

Scan response:

```json
{"scanning":false,"networks":[{"ssid":"network","rssi":-48,"auth":3}]}
```

Successful connect returns HTTP `202` and `{"ok":true,"state":"connecting"}`. Disconnect returns HTTP `200` and `{"ok":true,"state":"disconnected"}`. Errors return `{"ok":false,"error":"..."}`.

The saved-network store uses SSID-unique entries and migrates the prior single saved credential. A new ninth SSID returns HTTP 409 `network_limit_reached`; unknown saved SSID returns HTTP 404 `network_not_found`. The list API never includes passwords. The browser page at `http://192.168.7.1/` uses these same controls and places the Android APK download link at the end.

Credentials are never logged or returned by the API. Mutating API requests require `Content-Type: application/json` and reject a present `Origin` other than `http://192.168.7.1`. A bodyless, Origin-free legacy Android `/disconnect` request remains supported. Requests use unencrypted HTTP, so the password is visible on the local USB network to software able to capture that traffic; do not expose this API over a routed or shared network.

