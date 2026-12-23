# Validation record

## Original 1.0 routed system, component version 0.3.4

- Firmware compilation and hash-verified application flash passed. Serial startup reported USB DHCP and the local HTTP API.
- Android debug APK built and launched on Android 15 emulator.
- On a Xiaomi Android 15 handset, the project's user reported USB Ethernet connectivity, reachable API, configured upstream Wi-Fi, validated internet, sharing off/on behavior, APK download/installation, and recovery after board, USB and router interruptions.
- User reported an additional Android device worked. The model and OS were not recorded.

## 1.1 presentation prototype, 25 November 2026

| Check | Result | Evidence type |
| --- | --- | --- |
| ESP-IDF build | Pass | Original build record, app image 961,888 bytes |
| Android debug APK build | Pass | Original build record, APK 983,737 bytes |
| Android 15 API 35 emulator launch | Pass | Original runtime observation; no attached USB device |
| Browser syntax and layout | Pass with limit | Original offline inspection; live API not independently tested |
| Board identity, flash writes and serial startup | Pass | Original esptool and boot record |
| Full 1.1 phone/USB and internet use | Owner-reported pass with exception | One direct router authentication problem remained |
| Mode switching and detailed regression trace | Pending | No individual phone/API traces supplied for final candidate |
| Throughput, sustained load and wider device matrix | Pending | No recorded quantitative results |

## Portfolio re-verification

- SHA-256 comparison passed for the four firmware-related files, Android APK, and source snapshot against the original presentation manifest.
- The APK data image has the expected `NXAPK001` header, reports 983,737 payload bytes, and its payload hash matches the Android APK exactly.
- Android's `apksigner verify` checked the APK successfully using v2 signing, with one signer. The original package states it is debug-signed.
- The browser HTML from the source snapshot matches the content embedded in the firmware image after normalizing line endings.
- The original archived source snapshot matched the working 1.1 source files after normalizing line endings. The portfolio copy subsequently replaced the legacy identity sample table with synthetic data. Static checks verified 100 unique sample addresses, 100 unique hostnames, record order and unchanged group indexes.
- Fresh Android compilation was attempted and blocked by write permissions to the existing Gradle cache. A fresh firmware build and live board tests were not performed during this review.

No broad performance or device-compatibility certification is claimed.


