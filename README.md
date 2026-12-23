# NEXBRIDGE

**ESP32-S3 Wi-Fi-to-USB Ethernet bridge with an Android control application**

NEXBRIDGE gives a compatible USB host an Ethernet connection to an ESP32-S3 that routes IPv4 traffic through its upstream Wi-Fi network. The board keeps a local management interface available when Wi-Fi is disconnected, so a phone or laptop can configure the bridge through Android or a browser.

**Status:** Version 1.1 presentation prototype, November 2026. The firmware and Android app retain their original-preview internal labels. Earlier versions were exercised on physical hardware and Android phones. The owner reported successful 1.1 operation except for direct association with one router.

## Implemented features

- USB CDC-NCM Ethernet interface, DHCP server, and IPv4 forwarding with NAPT.
- Wi-Fi scanning, connection, disconnection, automatic retry, and persistent saved profiles.
- USB-to-Wi-Fi sharing controls independent of the management API.
- Android dashboard with Ethernet/API/Wi-Fi and internet-validation status, traffic counters and diagnostics.
- Board-hosted browser controls and an offline Android APK download.
- Configurable Wi-Fi station identity policy with factory-MAC and generated MAC/hostname modes.

## Architecture

```mermaid
flowchart LR
    A["Android phone or laptop"] <-->|"USB CDC-NCM Ethernet"| B["ESP32-S3 USB netif<br/>DHCP + local HTTP"]
    B <-->|"IPv4 forwarding / NAPT"| C["ESP32-S3 Wi-Fi station"]
    C <-->|"802.11"| D["Upstream access point"]
    D <-->|"Internet"| E["Internet services"]
    B <-.-> F["Android / browser controls"]
    B <--> G["NVS profiles and preferences"]
```

USB management uses the device address `192.168.7.1` on a dedicated /24 network. The Android app selects the Ethernet `Network` for control requests. The firmware processes routed packets with lwIP and keeps the local USB DHCP/API path alive independently of upstream connectivity.

See [architecture](docs/architecture.md), [technical report](docs/technical-report.md), and [HTTP API](firmware/API.md).

## Browser interface

![NEXBRIDGE browser configuration panel](assets/screenshots/browser-offline.png)

Actual firmware web HTML rendered offline for visual inspection. Device status is awaiting hardware connectivity.

## Technologies

| Component | Technology |
| --- | --- |
| Firmware | ESP-IDF 6.1, C, FreeRTOS, ESP-NETIF, lwIP, TinyUSB, cJSON, NVS |
| Android | Kotlin, native Android UI, Android connectivity APIs, Gradle |
| Browser controls | Embedded HTML, CSS, JavaScript, JSON requests |
| Transport | USB CDC-NCM Ethernet, Wi-Fi STA, DHCP, DNS, IPv4 NAPT |

## Hardware and development requirements

- ESP32-S3 with native USB-OTG and a separate UART/USB programming connector. The tested ESP32-S3-N16R8 configuration uses 16 MB Quad DIO flash at 40 MHz, with PSRAM disabled.
- USB data cable and USB-host/OTG client supporting CDC-NCM in its system software.
- ESP-IDF 6.1 and the component versions pinned in `firmware/dependencies.lock`.
- Android Studio with JDK 25, Android SDK 37, and its Gradle wrapper. App minimum Android API 26, target API 35.

## Build from source

In an activated ESP-IDF terminal:

```sh
cd firmware
idf.py set-target esp32s3
idf.py build
```

In a terminal configured with the Android SDK and JDK 25:

```powershell
cd android
.\gradlew.bat :app:assembleDebug
```

The debug APK is written to `android/app/build/outputs/apk/debug/app-debug.apk`. The two projects can be built independently. The portfolio source replaces the legacy identity sample table with synthetic values. A fresh firmware build and hardware regression are required before release binaries can be offered. See [build and use](docs/build-and-use.md) for partition layout, board setup, validation, and optional APK packaging.

## Repository structure

```text
firmware/         ESP-IDF build, C firmware, embedded web interface
android/          Gradle project and native Kotlin application
tools/            APK partition packaging
docs/             Architecture, build guide, testing, technical report
```

## Testing and compatibility

The project records firmware and Android build success, development-board initialization, USB DHCP and HTTP service startup, Android 15 emulator launch, and owner-confirmed phone internet use on the 1.0 routed system. The 1.1 package was flashed with write verification and serial boot evidence. The owner subsequently reported its successful live use except with one router.

See [testing evidence](docs/testing.md) for the distinction between instrumented results, user-reported outcomes, and remaining tests.

## Limitations and future work

- Android support depends on the handset's USB host and CDC-NCM driver support. Broad device certification and throughput testing are pending.
- A specific router produced an unresolved Wi-Fi authentication failure.
- The API uses plain HTTP over the local USB link. Credentials are stored in unencrypted NVS, so authenticated encrypted provisioning is future work.
- The firmware implements IPv4 NAPT. IPv6 forwarding is outside the current prototype.
- Generated MAC/hostname identities require a controlled, authorized network environment and can collide with other network devices. They do not guarantee anonymity.
- The historical tested APK is debug-signed. Production signing and release validation are outstanding. The original firmware binary is retained privately because it contains legacy identity samples.

## Author

Hasan Yassin — Computer Engineering student.

## Technical report (PDF)

[Download the technical report](docs/technical-report.pdf).

## License

Project-owned source code is available under the [MIT License](LICENSE). Third-party components and dependencies retain their respective licenses.
