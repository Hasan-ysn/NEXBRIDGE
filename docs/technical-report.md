# NEXBRIDGE — Embedded USB Ethernet Wi-Fi Bridge

## Executive summary

NEXBRIDGE is an engineering prototype developed by Hasan Yassin to provide an Ethernet connection to a compatible Android phone or USB host using an ESP32-S3 as the network gateway. The system combines embedded C firmware, USB CDC-NCM, Wi-Fi station networking, IPv4 forwarding/NAPT, DHCP and a Kotlin Android interface. The project evolved from a direct layer-2 bridge experiment into an independently managed USB network with a persistent control API. Version 1.0 established the routed path, while the 1.1 presentation prototype added network profile management and configurable station identity behavior. Existing test records establish firmware builds, device boot and specified Android usage paths, with a documented unresolved router authentication issue and limited device and throughput coverage.

## Background and objectives

Providing USB Ethernet from a small microcontroller requires more than enabling Wi-Fi. The host must recognize the USB device class, obtain a usable IP configuration, reach a gateway, resolve DNS and route packets into another network interface. The first objective was to use the ESP32-S3's native USB connectivity to deliver a usable network path through an upstream Wi-Fi connection. A second objective was to keep network configuration available even when the upstream connection was unavailable, using a local management interface accessible from Android and a web browser.

The engineering objectives included exposing a standard CDC-NCM interface, providing host DHCP leases and DNS settings, forwarding IPv4 traffic through the Wi-Fi station link, implementing a stable Wi-Fi lifecycle and user-visible diagnostics, preserving selected settings across reboot, and packaging the two software projects for independent builds.

## System requirements

The reference hardware was an ESP32-S3-N16R8 module configured for 16 MB Quad DIO flash at 40 MHz and no PSRAM. Its native USB-OTG connector transports network frames while a separate programming/serial interface supports flashing and diagnostics. The endpoint device must support USB host/OTG and CDC-NCM in its operating system. Android minimum application API is 26, while the presentation app targets API 35 and compiles using SDK 37.

Firmware development used ESP-IDF 6.1 with ESP-NETIF, lwIP, TinyUSB, cJSON, FreeRTOS tasks and event handling, and NVS. Android development used Kotlin, native Android UI classes, connectivity APIs, Gradle 9.6 and Android Gradle Plugin 9.4.1. HTML, CSS and JavaScript provide the embedded browser interface.

## Architecture and data model

The routed architecture establishes the ESP32 USB netif at 192.168.7.1/24. TinyUSB converts host USB CDC-NCM transfers to Ethernet frames and passes them into ESP-NETIF and lwIP. A DHCP server assigns a client lease with the board as gateway. The firmware separately establishes upstream Wi-Fi as a station and learns the upstream network configuration. When the station has an IP and sharing is enabled, IPv4 forwarding and NAPT on the USB interface allow the host to communicate across the downstream and upstream address domains.

The control plane uses the same USB network and remains available independently of the upstream station. Its HTTP service exposes status, scan, connection, disconnection, saved-network and sharing operations, together with station identity preferences. Android uses the selected Ethernet Network for its API requests and displays USB, API, Wi-Fi and internet validation as separate states. The browser implementation uses the same JSON contract and provides local access without the Android app.

NVS stores saved Wi-Fi profiles, selected network state, sharing preferences and identity settings. The network store migrates the earlier single saved credential into a multi-profile model with a capacity of eight SSIDs. Passwords are excluded from the saved-profile and status API responses.

## Firmware implementation

The main firmware module initializes NVS, ESP-IDF network interfaces, Wi-Fi and the USB CDC-NCM transport. It processes link and station events, tracks upstream IP state, updates DHCP DNS settings, performs network scans and schedules reconnection. The USB interface has its own DHCP service and uses an upstream DNS resolver once available, falling back to a predefined resolver while upstream DNS is unavailable.

Wi-Fi scanning returns up to 20 networks. The HTTP service validates mutations using content type and checks a present Origin header against the USB management origin. Sharing can be changed independently of the local API and station state.

Version 1.1 added configurable station identity generation. Rotate mode selects a manufacturer-associated prefix, generates the remaining address bytes with hardware randomness, selects a corresponding hostname and persists the generated identity before connection. It rejects immediate repeats. Original mode restores use of the board factory station MAC and original hostname behavior. Preferences apply to future connection attempts without interrupting the active link. The generated addresses are an experimental network identity behavior with collision and privacy limitations.

A dedicated 2 MiB flash partition carries an optional APK. Its image contains an eight-byte NXAPK001 marker, a four-byte payload size and the APK itself. The board HTTP service can deliver the APK to a host connected through USB, allowing application installation without an upstream internet path. The custom partition layout also reserves a separate 2 MiB factory application partition and NVS settings area.

## Android and browser integration

The Android app observes Ethernet transport and link properties, selects an available Ethernet Network for requests, parses structured JSON status, and performs API I/O away from its UI thread. The dashboard shows bridge availability, upstream state, Android internet validation, traffic counters, uptime and user controls for network scans, saved profiles, sharing and station identity selection. It can copy diagnostics for debugging.

The web dashboard is embedded into the firmware. It provides comparable setup and monitoring controls and links to the board-hosted APK. Its requests use the same local API; Android cleartext networking is restricted to the device management address.

## Development phases

Early engineering experiments exposed raw layer-2 communication between Wi-Fi and USB NCM. Results from those experiments established feasibility on selected hardware but lacked the independent local DHCP and IP routing required for the later design.

The routed development phase introduced ESP-NETIF, local DHCP, the IPv4 forwarding path, NAPT and the USB-local HTTP service. Intermediate builds addressed boot reliability, Android launch crashes, request-interface validation and reconnect behavior. Version 1.0 was packaged on 8 November 2026 using internal firmware and app version 0.3.4. The user reported internet use, Wi-Fi management, sharing controls, board and cable recovery, and offline APK installation on the tested system.

Version 1.1 extended the system through a Wi-Fi lifecycle investigation, identity generation, saved-network enhancements and richer Android/browser controls. Original-mode behavior was added after a requirement clarification. The presentation package dated 25 November 2026 retains firmware version 1.1-original-preview and application version 1.1.0-original-preview. Its APK is debug-signed. The package preserves the owner-tested components rather than relabeling binary content after testing.

## Validation method and results

Validation included separate firmware and Android builds, emulator launch, browser syntax and layout checks, device identity confirmation, flash write verification, serial output inspection, and owner-reported physical phone behavior. Separating these sources helps avoid treating build success or a serial boot as proof of internet routing.

The final presentation firmware built successfully as a 961,888-byte app image, leaving about 54 percent of its 2 MiB partition free. The Android candidate built as a 983,737-byte debug APK and launched in an Android 15 API 35 emulator. The browser layout was inspected offline and its script syntax and HTML identifier references were checked. The actual ESP32-S3 revision 0.2 was identified and flashed with application and APK partition images. Write hashes verified, and serial logs recorded the expected firmware version, USB NCM DHCP address and HTTP control startup.

The owner reported that the final 1.1 build worked in their live testing except for direct authentication to one router. Detailed mode-switch traces and a final device-by-device matrix were unavailable. Earlier 1.0 user diagnostics and observations established successful routed internet use on a Xiaomi handset running Android 15, plus user-reported recovery and additional device operation. Sustained throughput, heavy load and broad handset certification remain unmeasured.

For portfolio preparation, the candidate firmware and APK checksums were independently compared against the original package manifest. The original source snapshot also matched the 1.1 working source after normalizing text line endings. With owner approval, the copied legacy identity sample table was then anonymized. The 100 records retain their order and group membership, and each legacy full-address value and hostname was replaced by a unique synthetic locally administered address and generic numbered name. The dynamic generation algorithm remains unchanged. Static checks confirmed 100 unique addresses, 100 unique names and consistent indexes. The original firmware image is retained privately because it contains the legacy samples. The modified source needs a new build and device retest before distribution as a binary release. The APK partition's length and payload hash matched the standalone APK, the Android APK passed its v2 signature check, and the embedded web HTML corresponded to the source after line-ending normalization. A fresh Android build was attempted but blocked by inability to acquire a lock in the existing Gradle cache. ESP-IDF rebuild and fresh hardware regression were unavailable.

## Challenges and solutions

The initial direct Ethernet bridge did not provide a resilient independent management plane. Introducing separate ESP-NETIF interfaces created a local DHCP/API network and a conventional routed Wi-Fi uplink. The selected flash mode resolved earlier boot failure associated with inappropriate OPI settings. Application changes addressed early launch failure and separated USB Ethernet API traffic from other Android network paths.

One upstream router showed authentication failures during controlled identity testing. Other networks successfully associated in earlier testing, but direct association remained unresolved and was deferred at the 1.1 checkpoint. The available data does not establish the exact cause.

Network-state separation matters for correctness and UX. A reachable management API does not imply upstream Wi-Fi connectivity, and an upstream address does not itself prove the Android host has validated internet. The dashboard exposes each indicator independently.

## Limitations and future development

CDC-NCM availability depends on actual handset and OS support. A wider device matrix with precise model and OS details, repeated recovery tests, quantitative throughput and latency measurements and long-duration load testing would strengthen the experimental record. IPv6 forwarding and production-grade credential handling are outside the implemented prototype. The current API uses HTTP over a dedicated USB connection and lacks authentication, and saved Wi-Fi passwords are stored in unencrypted NVS. Secure pairing, encrypted provisioning and protected storage are suitable future work.

Generated MAC/hostname identities can collide with other devices and do not guarantee anonymity. Future study should evaluate collision-aware locally administered addressing and stable, accurate status history. Safe production distribution also requires release signing, version alignment and retesting of the rebuilt artifacts.

## Conclusion

NEXBRIDGE demonstrates hardware/software integration across USB, embedded networking, persistent configuration and Android development. Version 1.1 builds on a tested routed 1.0 design and provides richer management capabilities. The verified package and source record create a meaningful basis for further engineering, while explicit compatibility, security and measurement limitations define the scope of the current prototype.

## Technical references

The report draws on the NEXBRIDGE 1.0 project status and test results and NEXBRIDGE 1.1 release report, test results and handoff records. Public technical implementation is available in the firmware and Android source. See the repository architecture, HTTP API, build and testing documentation for implementation details.

- Espressif ESP-IDF programming documentation, ESP-NETIF and lwIP networking.
- Android Developers, ConnectivityManager and Network API documentation.
- TinyUSB CDC-NCM integration in the ESP-IDF firmware component.

