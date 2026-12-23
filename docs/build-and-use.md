# Build and use

## Firmware

Install ESP-IDF 6.1 for ESP32-S3. Activate its command environment and execute:

```sh
cd firmware
idf.py set-target esp32s3
idf.py build
```

The checked-in defaults select 16 MB Quad DIO flash at 40 MHz, USB CDC-NCM, IPv4 forwarding, NAPT, and the custom partition table. Managed components are resolved from `main/idf_component.yml` and `dependencies.lock`.

Review flash mode, capacity and hardware against the actual board before flashing. The tested ESP32-S3 revision 0.2 used this firmware profile. A mismatched configuration can cause boot failures.

## Android

Install Android Studio, Android SDK 37, and JDK 25. Set `ANDROID_HOME` or supply the usual untracked `android/local.properties` SDK path. Use the repository Gradle wrapper:

```powershell
cd android
.\gradlew.bat :app:assembleDebug
```

The application output is `app/build/outputs/apk/debug/app-debug.apk`, with debug signing. The 1.1 presentation app version is `1.1.0-original-preview`, versionCode 9.

## Optional offline APK partition

From the repository root after building the Android APK:

```powershell
New-Item -ItemType Directory -Path dist -Force
.\tools\package_apk.ps1 -ApkPath .\android\app\build\outputs\apk\debug\app-debug.apk -OutputPath .\dist\NEXBRIDGE-APK-partition.bin
```

The partition helper prepends the firmware's eight-byte `NXAPK001` marker and little-endian body length. The APK must fit within the 2 MiB data partition including the 12-byte header.

## Flash layout

Flashing writes device memory. Identify the actual serial port and confirm the target is an ESP32-S3 first. Back up the existing data if it must be retained. Wi-Fi settings are stored in NVS.

| Offset | Content |
| --- | --- |
| 0x0 | Bootloader |
| 0x8000 | Partition table |
| 0x9000 | NVS (persistent settings) |
| 0xf000 | PHY initialization data |
| 0x10000 | Application firmware |
| 0x210000 | Optional APK data image |

Use ESP-IDF's normal flash workflow, with the identified board-specific port. Write the optional APK data image only after verifying the actual layout. Preserve NVS during updates that retain saved settings. The 1.0 rollback package remains separately preserved in the original development archives.

## Use the bridge

1. Connect the correctly flashed ESP32-S3 through its native USB-OTG data port to a USB host supporting CDC-NCM. The board's UART programming port is separate.
2. Confirm the host has an Ethernet IPv4 lease. Open the Android app or the board-hosted page at `http://192.168.7.1/`.
3. Scan for and select an authorized upstream Wi-Fi network, enter the credential and wait for the station to connect.
4. Enable sharing to route host IPv4 traffic through upstream Wi-Fi.
5. To isolate an internet test on Android, disable its own Wi-Fi and mobile data, and load a fresh page.
6. After testing, reconnect previous settings as needed.

The board can serve the installed APK data partition from its local web interface. Installation of the debug-signed package may require Android sideload permission. The Rotate and Original identity choices apply to future Wi-Fi connections. Watch the connection status rather than assuming a saved preference immediately changed the active link.

## Build verification

The original 1.1 firmware/Android build and Android 15 emulator launch passed. The portfolio audit verified the stored candidate checksums and APK signature. A fresh Android build could not complete in the restricted environment because its installed Gradle cache was read-only. A fresh ESP-IDF build and a hardware regression were unavailable. The portfolio source substitutes synthetic identity-table values for the original legacy examples. Rebuild the firmware, install the matching components, and test on the target board and Android device before distribution.


