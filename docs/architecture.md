# System architecture

NEXBRIDGE separates the upstream wireless interface from the USB Ethernet interface. Earlier development explored a direct layer-2 bridge. The 1.0 routed system and 1.1 presentation prototype use the ESP-IDF network stack between these interfaces.

## Data and control planes

```mermaid
flowchart TB
  Client["USB host / Android apps"] <--> USB["TinyUSB CDC-NCM<br/>frame RX/TX"]
  USB <--> NET["ESP-NETIF + lwIP<br/>192.168.7.1/24"]
  NET <--> DHCP["DHCP and DNS provisioning"]
  NET <--> NAT["IPv4 forwarding + NAPT"]
  NAT <--> STA["Wi-Fi station / upstream DHCP"]
  STA <--> AP["Access point"]
  NET <--> API["USB-bound HTTP JSON API"]
  API <--> Store["NVS config and profiles"]
  API <--> STA
  API <--> ID["Station identity policy"]
```

1. TinyUSB exposes the native USB port as a CDC-NCM Ethernet device. The custom ESP-NETIF interface receives and transmits Ethernet frames through lwIP.
2. The USB netif supplies the host with an IPv4 address and default gateway. The Wi-Fi station is addressed by the upstream router.
3. The USB DHCP server offers the upstream DNS resolver after the station gets an address. It uses a fallback resolver when upstream DNS is unavailable.
4. IPv4 forwarding and NAPT share the upstream connection when enabled and when Wi-Fi has an IP address.
5. The local management HTTP service is bound to the USB interface. Request validation limits control traffic to the USB address, requires JSON for mutations, and checks the Origin header when present.

## Firmware modules

| File | Responsibility |
| --- | --- |
| `main/main.c` | ESP-IDF startup, USB Ethernet interface, Wi-Fi lifecycle/retry, scan, NAPT, status API, web UI and APK response |
| `main/network_store.c` | NVS profiles, active profile selection, migration of legacy single-profile settings |
| `main/identity_dynamic.c` | NVS identity preferences, selection and generation of station MAC/hostname pairs |
| `main/identity_pool.c` | Manufacturer groups and synthetic legacy identity sample metadata |
| `main/web/index.html` | Embedded browser dashboard and API client |
| `partitions.csv` | NVS, PHY initialization, 2 MiB app and 2 MiB APK data partitions |

The network store accepts up to eight saved profiles. A selected profile may be retried even when disconnected. Wi-Fi event handlers and a retry worker manage reconnect scheduling. Active link state, upstream IP availability and internet-validation status are distinct signals.

## Android modules

- `MainActivity.kt` creates the Android dashboard, observes Ethernet link properties, displays bridge status, polls the API, manages Wi-Fi and identity actions, and copies diagnostics.
- `BridgeApi.kt` provides typed status and network records, HTTP operations, JSON parsing, and bounded network timeouts. Requests run on the Ethernet Network when selected.
- `network_security_config.xml` restricts cleartext permission to the board's management address.

## Configuration lifecycle

```mermaid
sequenceDiagram
  participant U as USB host
  participant N as NEXBRIDGE
  participant A as Wi-Fi access point
  U->>N: CDC-NCM link and DHCP request
  N-->>U: IPv4 lease and gateway
  U->>N: GET /api/status
  N-->>U: USB and Wi-Fi state
  U->>N: Scan and POST /api/connect
  N->>N: Store selected Wi-Fi profile in NVS
  N->>A: Wi-Fi association
  A-->>N: Upstream IPv4 and DNS
  N-->>U: Status with upstream address
  U->>N: IPv4 traffic
  N->>A: Forward traffic with NAPT
```

The local HTTP API remains reachable even during a Wi-Fi outage. Sharing can be disabled while preserving local controls. An existing DHCP lease may keep the previously offered resolver until lease renewal.

## Identity lifecycle

The default Rotate policy chooses a manufacturer group (or the stored preference), generates the final three MAC bytes with ESP32 randomness, chooses a corresponding hostname and persists the identity before connecting. Immediate MAC repetition is rejected. Original mode uses the board's factory station MAC and default station hostname behavior. Changing either policy updates subsequent connection attempts without interrupting the current link.

The portfolio copy keeps the ten manufacturer groups, 100 record indexes and group membership. Legacy full-address examples were replaced with unique locally administered synthetic addresses and generic numbered hostnames. The dynamic algorithm continues to use manufacturer prefixes, generated suffix bytes and a group-matched hostname. A firmware rebuild and hardware validation remain outstanding. The generated MAC can collide with an existing device, and manufacturer-associated prefixes give an appearance rather than evidence of a specific device's identity.

## Security boundary

A USB cable provides a local link. The API is plain HTTP and has no user authentication or encryption, and NVS stores unencrypted Wi-Fi credentials. Credentials are omitted from the API responses. Suitable future improvements include authenticated provisioning, encryption at rest and in transit, and stronger address generation with collision-aware local administration.


