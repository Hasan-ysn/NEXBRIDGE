#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "dhcpserver/dhcpserver_options.h"
#include "esp_check.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_partition.h"
#include "esp_private/wifi.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "identity_dynamic.h"
#include "identity_pool.h"
#include "network_store.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "lwip/esp_netif_net_stack.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_net.h"

#define USB_IP_A 192
#define USB_IP_B 168
#define USB_IP_C 7
#define USB_IP_D 1
#define SCAN_MAX_RECORDS 20
#define API_BODY_MAX 512
#define DHCPS_OFFER_DNS 0x02
#define RGB_LED_GPIO 48
#define APK_PARTITION_SUBTYPE 0x40
#define APK_HEADER_SIZE 12

static const char *TAG = "nexbridge";
static esp_netif_t *s_usb_netif;
static esp_netif_t *s_sta_netif;
static httpd_handle_t s_httpd;
static SemaphoreHandle_t s_wifi_mutex;
#define NB11_STA_STARTED BIT0
#define NB11_STA_STOPPED BIT1
static EventGroupHandle_t s_sta_events;
static atomic_bool s_retry_worker_active;
static atomic_uint s_retry_failures;
static atomic_bool s_sta_started;
static nb11_dynamic_identity_t s_current_identity;
static nb11_dynamic_identity_t s_previous_identity;
static bool s_current_identity_valid;
static bool s_previous_identity_valid;
static atomic_uint s_identity_preference;
static atomic_bool s_identity_original;
static char s_sta_default_hostname[33];
static bool s_sta_hostname_spoofed;
static atomic_bool s_wifi_connected;
static atomic_bool s_has_ip;
static atomic_bool s_wifi_enabled;
static atomic_bool s_sharing_enabled;
static atomic_bool s_scan_in_progress;
static atomic_bool s_scan_valid;
static atomic_bool s_scan_failed;
static atomic_bool s_wifi_reconfigure;
static esp_timer_handle_t s_reconnect_timer;
#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
#define NB11_PROBE_STA_STARTED BIT0
#define NB11_PROBE_STA_STOPPED BIT1
static EventGroupHandle_t s_nb11_probe_events;
static atomic_bool s_nb11_probe_scheduled;
static atomic_bool s_nb11_probe_armed;
static atomic_uint s_nb11_connection_generation;
static const uint8_t s_nb11_probe_mac_a[6] = {0x02, 0x4e, 0x58, 0x11, 0x00, 0x01};
static const uint8_t s_nb11_probe_mac_b[6] = {0x02, 0x4e, 0x58, 0x11, 0x00, 0x02};
static void nb11_probe_task(void *arg);
#endif
static portMUX_TYPE s_diagnostics_mux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_usb_rx_bytes;
static uint64_t s_usb_tx_bytes;
static char s_wifi_last_error[32];
static led_strip_handle_t s_rgb;
static char s_saved_ssid[33];
static nb11_network_store_t s_network_store;
static wifi_ap_record_t s_scan_records[SCAN_MAX_RECORDS];
static uint16_t s_scan_count;
static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message);

static esp_err_t rgb_init(void)
{
    const led_strip_config_t strip = {
        .strip_gpio_num = RGB_LED_GPIO,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    const led_strip_rmt_config_t rmt = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 64,
    };
    return led_strip_new_rmt_device(&strip, &rmt, &s_rgb);
}

static void rgb_task(void *arg)
{
    (void)arg;
    unsigned tick = 0;
    uint8_t old_r = 255, old_g = 255, old_b = 255;
    for (;;) {
        uint8_t r = 0, g = 0, b = 0;
        bool pulse = (tick++ % 4) < 2;
        if (!atomic_load(&s_sharing_enabled)) {
            b = 2;
        } else if (atomic_load(&s_has_ip)) {
            g = 18;
        } else if (!atomic_load(&s_wifi_enabled)) {
            b = pulse ? 12 : 2;
        } else {
            bool has_error;
            portENTER_CRITICAL(&s_diagnostics_mux);
            has_error = s_wifi_last_error[0] != '\0';
            portEXIT_CRITICAL(&s_diagnostics_mux);
            if (has_error) r = pulse ? 16 : 2;
            else { r = pulse ? 13 : 2; g = pulse ? 9 : 1; }
        }
        if (r != old_r || g != old_g || b != old_b) {
            (void)led_strip_set_pixel(s_rgb, 0, r, g, b);
            (void)led_strip_refresh(s_rgb);
            old_r = r; old_g = g; old_b = b;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static esp_err_t usb_dhcp_dns_update(void)
{
    esp_netif_dns_info_t dns = {0};
    if (atomic_load(&s_has_ip) && s_sta_netif &&
        esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK &&
        dns.ip.type == ESP_IPADDR_TYPE_V4 && dns.ip.u_addr.ip4.addr != 0) {
        /* Use the current upstream DHCP resolver for the USB client's lease. */
    } else {
        /* A routable fallback for the next lease; it is useful only while upstream is online. */
        ip4_addr_t fallback;
        IP4_ADDR(&fallback, 1, 1, 1, 1);
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        memcpy(&dns.ip.u_addr.ip4, &fallback, sizeof(fallback));
    }

    esp_err_t err = esp_netif_dhcps_stop(s_usb_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) return err;
    uint8_t offer_dns = DHCPS_OFFER_DNS;
    err = esp_netif_dhcps_option(s_usb_netif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_DOMAIN_NAME_SERVER, &offer_dns, sizeof(offer_dns));
    if (err == ESP_OK) err = esp_netif_set_dns_info(s_usb_netif, ESP_NETIF_DNS_MAIN, &dns);
    esp_err_t start_err = esp_netif_dhcps_start(s_usb_netif);
    return err == ESP_OK ? start_err : err;
}

static bool request_from_usb_client(httpd_req_t *req)
{
    struct sockaddr_storage local = {0};
    socklen_t local_len = sizeof(local);
    int fd = httpd_req_to_sockfd(req);
    int local_rc = getsockname(fd, (struct sockaddr *)&local, &local_len);
    bool allowed = false;
    if (local_rc == 0 && local.ss_family == AF_INET) {
        const struct sockaddr_in *v4 = (const struct sockaddr_in *)&local;
        allowed = ntohl(v4->sin_addr.s_addr) == 0xC0A80701u;
    } else if (local_rc == 0 && local.ss_family == AF_INET6) {
        /* ESP-IDF's dual-stack HTTP socket exposes IPv4 clients as v4-mapped IPv6. */
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)&local;
        static const uint8_t usb_mapped_v4[16] = {
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 192, 168, 7, 1
        };
        allowed = memcmp(&v6->sin6_addr, usb_mapped_v4, sizeof(usb_mapped_v4)) == 0;
    }
    if (!allowed) {
        ESP_LOGW(TAG, "USB API guard rejected request: getsockname=%d family=%d",
                 local_rc, local.ss_family);
    }
    return allowed;
}

/* The HTTP control plane is deliberately bound only to the USB NCM interface. */
static esp_err_t usb_tx(void *handle, void *buffer, size_t length)
{
    (void)handle;
    esp_err_t err = tinyusb_net_send_sync(buffer, length, NULL, pdMS_TO_TICKS(100));
    if (err == ESP_OK) {
        portENTER_CRITICAL(&s_diagnostics_mux);
        s_usb_tx_bytes += length;
        portEXIT_CRITICAL(&s_diagnostics_mux);
    }
    return err;
}

static void usb_rx_free(void *handle, void *buffer)
{
    (void)handle;
    free(buffer);
}

static esp_err_t usb_rx_to_lwip(void *buffer, uint16_t length, void *context)
{
    (void)context;
    portENTER_CRITICAL(&s_diagnostics_mux);
    s_usb_rx_bytes += length;
    portEXIT_CRITICAL(&s_diagnostics_mux);
    if (!s_usb_netif) {
        return ESP_ERR_INVALID_STATE;
    }
    void *copy = malloc(length);
    if (!copy) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, buffer, length);
    /* ethernetif_input owns the copied frame and calls usb_rx_free on input errors. */
    return esp_netif_receive(s_usb_netif, copy, length, NULL);
}

static const char *wifi_disconnect_reason(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return "no_ap_found";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return "auth_failed";
    case WIFI_REASON_ASSOC_FAIL:
        return "association_failed";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "beacon_timeout";
    case WIFI_REASON_AUTH_LEAVE:
    case WIFI_REASON_ASSOC_LEAVE:
    case WIFI_REASON_STA_LEAVING:
        return "disconnected";
    default:
        return "wifi_disconnected";
    }
}

static esp_err_t usb_netif_init(void)
{
    const tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&tusb_cfg), TAG, "TinyUSB install failed");

    const tinyusb_net_config_t net_config = {
        .mac_addr = {0x02, 0x02, 0x11, 0x22, 0x33, 0x01},
        .on_recv_callback = usb_rx_to_lwip,
    };
    ESP_RETURN_ON_ERROR(tinyusb_net_init(&net_config), TAG, "TinyUSB NCM init failed");

    static esp_netif_ip_info_t ip_info;
    IP4_ADDR(&ip_info.ip, USB_IP_A, USB_IP_B, USB_IP_C, USB_IP_D);
    IP4_ADDR(&ip_info.gw, USB_IP_A, USB_IP_B, USB_IP_C, USB_IP_D);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);

    static esp_netif_inherent_config_t base = {
        .flags = ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP,
        .if_key = "ncm",
        .if_desc = "NEXBRIDGE USB NCM",
        .route_prio = 10,
    };
    base.ip_info = &ip_info;

    static esp_netif_driver_ifconfig_t driver = {
        .handle = (void *)1,
        .transmit = usb_tx,
        .driver_free_rx_buffer = usb_rx_free,
    };
    static struct esp_netif_netstack_config stack = {
        .lwip = {
            .init_fn = ethernetif_init,
            .input_fn = ethernetif_input,
        },
    };
    const esp_netif_config_t cfg = {
        .base = &base,
        .driver = &driver,
        .stack = &stack,
    };
    s_usb_netif = esp_netif_new(&cfg);
    if (!s_usb_netif) {
        return ESP_ERR_NO_MEM;
    }
    uint8_t usb_mac[6] = {0x02, 0x02, 0x11, 0x22, 0x33, 0x02};
    ESP_RETURN_ON_ERROR(esp_netif_set_mac(s_usb_netif, usb_mac), TAG, "USB netif MAC setup failed");

    uint32_t lease_minutes = 120;
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(s_usb_netif, ESP_NETIF_OP_SET,
                                               IP_ADDRESS_LEASE_TIME, &lease_minutes,
                                               sizeof(lease_minutes)),
                        TAG, "USB DHCP lease setup failed");
    esp_netif_action_start(s_usb_netif, NULL, 0, NULL);
    if (atomic_load(&s_sharing_enabled)) {
        ESP_RETURN_ON_ERROR(esp_netif_napt_enable(s_usb_netif), TAG, "USB NAPT enable failed");
    }
    ESP_RETURN_ON_ERROR(usb_dhcp_dns_update(), TAG, "USB DHCP DNS setup failed");
    tud_network_link_state(0, true);
    ESP_LOGI(TAG, "USB NCM network up at %d.%d.%d.%d/24 (DHCP server and NAPT enabled)",
             USB_IP_A, USB_IP_B, USB_IP_C, USB_IP_D);
    return ESP_OK;
}

static bool sharing_load(void)
{
    nvs_handle_t nvs;
    uint8_t enabled = 1;
    if (nvs_open("nexbridge", NVS_READONLY, &nvs) == ESP_OK) {
        (void)nvs_get_u8(nvs, "sharing", &enabled);
        nvs_close(nvs);
    }
    return enabled != 0;
}

static esp_err_t sharing_save(bool enabled)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(nvs, "sharing", enabled ? 1 : 0);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

static void credentials_load(wifi_config_t *config, bool *enabled)
{
    memset(config, 0, sizeof(*config));
    *enabled = false;
    esp_err_t err = nb11_network_store_load(&s_network_store, enabled);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Saved network database unavailable: %s", esp_err_to_name(err));
        return;
    }
    if (s_network_store.selected < s_network_store.count) {
        const nb11_network_record_t *selected =
            &s_network_store.records[s_network_store.selected];
        memcpy(config->sta.ssid, selected->ssid, strlen(selected->ssid));
        strlcpy((char *)config->sta.password, selected->password,
                sizeof(config->sta.password));
        strlcpy(s_saved_ssid, selected->ssid, sizeof(s_saved_ssid));
    }
}

static void wifi_schedule_retry(bool failed_attempt)
{
    unsigned failures = failed_attempt ?
        atomic_fetch_add(&s_retry_failures, 1) + 1 : atomic_load(&s_retry_failures);
    unsigned shift = failures > 1 ? failures - 1 : 0;
    if (shift > 5) shift = 5;
    int64_t delay_us = 3000000LL << shift;
    if (delay_us > 60000000LL) delay_us = 60000000LL;
    (void)esp_timer_stop(s_reconnect_timer);
    esp_err_t err = esp_timer_start_once(s_reconnect_timer, delay_us);
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi retry in %lld seconds (consecutive failures=%u)",
                 (long long)(delay_us / 1000000), failures);
    } else {
        ESP_LOGE(TAG, "Wi-Fi retry timer failed: %s", esp_err_to_name(err));
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        atomic_store(&s_sta_started, true);
        xEventGroupSetBits(s_sta_events, NB11_STA_STARTED);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_STOP) {
        atomic_store(&s_sta_started, false);
        xEventGroupSetBits(s_sta_events, NB11_STA_STOPPED);
    }
#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(s_nb11_probe_events, NB11_PROBE_STA_STARTED);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_STOP) {
        xEventGroupSetBits(s_nb11_probe_events, NB11_PROBE_STA_STOPPED);
    }
#endif
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
        atomic_fetch_add(&s_nb11_connection_generation, 1);
#endif
        wifi_event_sta_disconnected_t *disconnected = event_data;
        const char *reason = wifi_disconnect_reason(disconnected ? disconnected->reason : 0);
        portENTER_CRITICAL(&s_diagnostics_mux);
        strlcpy(s_wifi_last_error, reason, sizeof(s_wifi_last_error));
        portEXIT_CRITICAL(&s_diagnostics_mux);
        atomic_store(&s_wifi_connected, false);
        atomic_store(&s_has_ip, false);
        ESP_LOGW(TAG, "Wi-Fi disconnected: %s (reason=%u, ssid=%s)",
                 reason, (unsigned)(disconnected ? disconnected->reason : 0),
                 s_saved_ssid[0] ? s_saved_ssid : "(none)");
        if (s_usb_netif) {
            esp_err_t dns_err = usb_dhcp_dns_update();
            if (dns_err != ESP_OK) ESP_LOGW(TAG, "Could not reset USB DHCP DNS: %s", esp_err_to_name(dns_err));
        }
        if (atomic_load(&s_wifi_enabled) && !atomic_load(&s_scan_in_progress) &&
            !atomic_load(&s_wifi_reconfigure)) {
            wifi_schedule_retry(true);
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
        atomic_store(&s_wifi_connected, true);
        wifi_event_sta_connected_t *connected = event_data;
        if (connected) {
            memcpy(s_saved_ssid, connected->ssid, sizeof(connected->ssid));
            s_saved_ssid[sizeof(s_saved_ssid) - 1] = '\0';
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
        uint16_t count = SCAN_MAX_RECORDS;
        if (esp_wifi_scan_get_ap_records(&count, s_scan_records) == ESP_OK) {
            s_scan_count = count;
            atomic_store(&s_scan_valid, true);
        } else {
            s_scan_count = 0;
            atomic_store(&s_scan_valid, false);
        }
        atomic_store(&s_scan_in_progress, false);
        ESP_LOGI(TAG, "Wi-Fi scan complete: %u network(s)", (unsigned)s_scan_count);
        if (atomic_load(&s_wifi_enabled) && !atomic_load(&s_wifi_connected) &&
            !atomic_load(&s_wifi_reconfigure)) {
            wifi_schedule_retry(false);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        atomic_store(&s_has_ip, true);
        atomic_store(&s_retry_failures, 0);
#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
        unsigned generation = atomic_fetch_add(&s_nb11_connection_generation, 1) + 1;
        bool expected = false;
        if (atomic_load(&s_nb11_probe_armed) &&
            atomic_compare_exchange_strong(&s_nb11_probe_scheduled, &expected, true)) {
            if (xTaskCreate(nb11_probe_task, "nb11_probe", 4096,
                            (void *)(uintptr_t)generation, 4, NULL) != pdPASS) {
                ESP_LOGE(TAG, "NB11 probe task could not start");
            }
        }
#endif
        (void)esp_timer_stop(s_reconnect_timer);
        portENTER_CRITICAL(&s_diagnostics_mux);
        s_wifi_last_error[0] = '\0';
        portEXIT_CRITICAL(&s_diagnostics_mux);
        esp_err_t dns_err = usb_dhcp_dns_update();
        if (dns_err != ESP_OK) ESP_LOGW(TAG, "Could not update USB DHCP DNS: %s", esp_err_to_name(dns_err));
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP) {
        atomic_store(&s_has_ip, false);
        esp_err_t dns_err = usb_dhcp_dns_update();
        if (dns_err != ESP_OK) ESP_LOGW(TAG, "Could not reset USB DHCP DNS: %s", esp_err_to_name(dns_err));
    }
}

static esp_err_t wifi_rotate_and_connect_locked(void)
{
#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
    /* The earlier lifecycle experiment remains isolated from product rotation. */
    return esp_wifi_connect();
#else
    if (atomic_load(&s_scan_in_progress)) return ESP_ERR_INVALID_STATE;
    atomic_store(&s_wifi_reconfigure, true);
    /* Ensure RF entropy is active even when recovering from an earlier start failure. */
    if (!atomic_load(&s_sta_started)) {
        xEventGroupClearBits(s_sta_events, NB11_STA_STARTED);
        esp_err_t start_err = esp_wifi_start();
        if (start_err != ESP_OK ||
            !(xEventGroupWaitBits(s_sta_events, NB11_STA_STARTED,
                                  pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) & NB11_STA_STARTED)) {
            atomic_store(&s_wifi_reconfigure, false);
            return start_err == ESP_OK ? ESP_ERR_TIMEOUT : start_err;
        }
    }
    nb11_dynamic_identity_t next = {0};
    nb11_dynamic_identity_t previous = {0};
    bool previous_valid = false;
    const bool original = atomic_load(&s_identity_original);
    esp_err_t err;
    if (original) {
        /* ESP32-S3 STA uses the factory eFuse base MAC. Never read the possibly
         * spoofed live interface MAC to determine the original address. */
        err = esp_efuse_mac_get_default(next.mac);
        if (err == ESP_OK) {
            next.group_index = NB11_IDENTITY_ORIGINAL_GROUP;
            strlcpy(next.hostname, s_sta_default_hostname, sizeof(next.hostname));
            portENTER_CRITICAL(&s_diagnostics_mux);
            if (s_current_identity_valid &&
                memcmp(s_current_identity.mac, next.mac, sizeof(next.mac)) != 0) {
                previous = s_current_identity;
                previous_valid = true;
            } else {
                previous = s_previous_identity;
                previous_valid = s_previous_identity_valid;
            }
            portEXIT_CRITICAL(&s_diagnostics_mux);
        }
    } else {
        /* Generate while Wi-Fi RF is enabled, before stopping the interface. */
        err = nb11_identity_generate_and_persist(&next, &previous, &previous_valid);
        if (err == ESP_OK) {
            portENTER_CRITICAL(&s_diagnostics_mux);
            if (s_current_identity_valid &&
                s_current_identity.group_index == NB11_IDENTITY_ORIGINAL_GROUP) {
                previous = s_current_identity;
                previous_valid = true;
            }
            portEXIT_CRITICAL(&s_diagnostics_mux);
        }
    }
    if (err == ESP_OK) {
        xEventGroupClearBits(s_sta_events, NB11_STA_STOPPED);
        err = esp_wifi_stop();
        if (err == ESP_ERR_WIFI_NOT_STARTED) {
            atomic_store(&s_sta_started, false);
            err = ESP_OK;
        } else if (err == ESP_OK && !(xEventGroupWaitBits(s_sta_events, NB11_STA_STOPPED,
                                                  pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) &
                               NB11_STA_STOPPED)) err = ESP_ERR_TIMEOUT;
    }
    if (err == ESP_OK) err = esp_wifi_set_mac(WIFI_IF_STA, next.mac);
    if (err == ESP_OK) {
        xEventGroupClearBits(s_sta_events, NB11_STA_STARTED);
        err = esp_wifi_start();
        if (err == ESP_OK && !(xEventGroupWaitBits(s_sta_events, NB11_STA_STARTED,
                                                  pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) &
                               NB11_STA_STARTED)) err = ESP_ERR_TIMEOUT;
    }
    if (err == ESP_OK) {
        if (original) {
            /* A fresh netif already uses the 1.0/default hostname. Restore it
             * only when this boot previously applied a generated hostname. */
            if (s_sta_hostname_spoofed) {
                err = esp_netif_set_hostname(s_sta_netif, s_sta_default_hostname);
                if (err == ESP_OK) s_sta_hostname_spoofed = false;
            }
        } else {
            err = esp_netif_set_hostname(s_sta_netif, next.hostname);
            if (err == ESP_OK) s_sta_hostname_spoofed = true;
        }
    }
    if (err == ESP_OK) {
        portENTER_CRITICAL(&s_diagnostics_mux);
        s_current_identity = next;
        s_previous_identity = previous;
        s_current_identity_valid = true;
        s_previous_identity_valid = previous_valid;
        portEXIT_CRITICAL(&s_diagnostics_mux);
        err = esp_wifi_connect();
    }
    if (err == ESP_OK) {
#if defined(NB11_DIAG_FIXED_MAC_AB)
        ESP_LOGW(TAG, "NB11 DIAGNOSTIC A/B identity: %02x:%02x:%02x:%02x:%02x:%02x hostname=%s",
                 next.mac[0], next.mac[1], next.mac[2], next.mac[3], next.mac[4], next.mac[5],
                 next.hostname);
#else
        ESP_LOGI(TAG, "NB11 identity applied: %02x:%02x:%02x:%02x:%02x:%02x group=%s hostname=%s",
                 next.mac[0], next.mac[1], next.mac[2], next.mac[3], next.mac[4], next.mac[5],
                 original ? "Espressif" : nb11_identity_groups[next.group_index].label,
                 next.hostname);
#endif
    } else {
        ESP_LOGE(TAG, "NB11 identity/connect sequence failed: %s", esp_err_to_name(err));
    }
    atomic_store(&s_wifi_reconfigure, false);
    return err;
#endif
}

static void wifi_retry_worker(void *arg)
{
    (void)arg;
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(5000)) == pdTRUE) {
        if (atomic_load(&s_wifi_enabled) && !atomic_load(&s_scan_in_progress) &&
            !atomic_load(&s_wifi_reconfigure) && !atomic_load(&s_wifi_connected) &&
            !atomic_load(&s_has_ip)) {
            esp_err_t err = wifi_rotate_and_connect_locked();
            if (err != ESP_OK && atomic_load(&s_wifi_enabled)) {
                wifi_schedule_retry(true);
            }
        }
        xSemaphoreGive(s_wifi_mutex);
    } else if (atomic_load(&s_wifi_enabled)) {
        (void)esp_timer_start_once(s_reconnect_timer, 500000);
    }
    atomic_store(&s_retry_worker_active, false);
    vTaskDelete(NULL);
}

static void wifi_reconnect_timer_callback(void *arg)
{
    (void)arg;
    bool expected = false;
    if (!atomic_compare_exchange_strong(&s_retry_worker_active, &expected, true)) return;
    if (xTaskCreate(wifi_retry_worker, "nb11_retry", 4096, NULL, 4, NULL) != pdPASS) {
        atomic_store(&s_retry_worker_active, false);
        ESP_LOGE(TAG, "Wi-Fi retry worker could not start");
        if (atomic_load(&s_wifi_enabled)) {
            wifi_schedule_retry(false);
        }
    }
}

#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
static void nb11_probe_restore_a(void)
{
    xEventGroupClearBits(s_nb11_probe_events, NB11_PROBE_STA_STOPPED);
    esp_err_t err = esp_wifi_stop();
    if (err == ESP_OK) {
        if (!(xEventGroupWaitBits(s_nb11_probe_events, NB11_PROBE_STA_STOPPED,
                                  pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) & NB11_PROBE_STA_STOPPED)) {
            err = ESP_ERR_TIMEOUT;
        }
    } else if (err == ESP_ERR_WIFI_NOT_STARTED) {
        err = ESP_OK;
    }
    if (err == ESP_OK) err = esp_wifi_set_mac(WIFI_IF_STA, s_nb11_probe_mac_a);
    if (err == ESP_OK) {
        xEventGroupClearBits(s_nb11_probe_events, NB11_PROBE_STA_STARTED);
        err = esp_wifi_start();
    }
    if (err == ESP_OK && !(xEventGroupWaitBits(s_nb11_probe_events, NB11_PROBE_STA_STARTED,
                                                pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) &
                           NB11_PROBE_STA_STARTED)) err = ESP_ERR_TIMEOUT;
    if (err == ESP_OK) err = esp_netif_set_hostname(s_sta_netif, "NB11-Probe-A");
    if (err == ESP_OK && atomic_load(&s_wifi_enabled)) err = esp_wifi_connect();
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "NB11 probe: restored first MAC/hostname pair");
    } else {
        atomic_store(&s_wifi_enabled, false);
        ESP_LOGE(TAG, "NB11 probe recovery failed; Wi-Fi retry disabled: %s", esp_err_to_name(err));
    }
}

static void nb11_probe_task(void *arg)
{
    unsigned generation = (unsigned)(uintptr_t)arg;
    vTaskDelay(pdMS_TO_TICKS(5000));
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(5000)) != pdTRUE) {
        ESP_LOGW(TAG, "NB11 probe cancelled: Wi-Fi lock unavailable");
        vTaskDelete(NULL);
        return;
    }
    if (!atomic_load(&s_wifi_enabled) || !atomic_load(&s_wifi_connected) ||
        !atomic_load(&s_has_ip) || atomic_load(&s_scan_in_progress) ||
        atomic_load(&s_wifi_reconfigure) ||
        atomic_load(&s_nb11_connection_generation) != generation) {
        ESP_LOGW(TAG, "NB11 probe cancelled: Wi-Fi state changed during delay");
        xSemaphoreGive(s_wifi_mutex);
        vTaskDelete(NULL);
        return;
    }
    atomic_store(&s_wifi_reconfigure, true);
    (void)esp_timer_stop(s_reconnect_timer);
    ESP_LOGI(TAG, "NB11 probe: stopping STA for second fixed identity");
    (void)esp_wifi_disconnect();
    xEventGroupClearBits(s_nb11_probe_events, NB11_PROBE_STA_STOPPED);
    esp_err_t err = esp_wifi_stop();
    if (err == ESP_OK && !(xEventGroupWaitBits(s_nb11_probe_events, NB11_PROBE_STA_STOPPED,
                                                pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) &
                           NB11_PROBE_STA_STOPPED)) err = ESP_ERR_TIMEOUT;
    if (err == ESP_OK) err = esp_wifi_set_mac(WIFI_IF_STA, s_nb11_probe_mac_b);
    if (err == ESP_OK) {
        uint8_t actual[6] = {0};
        err = esp_wifi_get_mac(WIFI_IF_STA, actual);
        if (err == ESP_OK && memcmp(actual, s_nb11_probe_mac_b, sizeof(actual)) != 0) {
            err = ESP_ERR_INVALID_STATE;
        }
    }
    if (err == ESP_OK) {
        xEventGroupClearBits(s_nb11_probe_events, NB11_PROBE_STA_STARTED);
        err = esp_wifi_start();
    }
    if (err == ESP_OK && !(xEventGroupWaitBits(s_nb11_probe_events, NB11_PROBE_STA_STARTED,
                                                pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) &
                           NB11_PROBE_STA_STARTED)) err = ESP_ERR_TIMEOUT;
    if (err == ESP_OK) err = esp_netif_set_hostname(s_sta_netif, "NB11-Probe-B");
    if (err == ESP_OK) err = esp_wifi_connect();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "NB11 probe: second MAC and hostname applied before connect");
    } else {
        ESP_LOGE(TAG, "NB11 probe failed: %s", esp_err_to_name(err));
        nb11_probe_restore_a();
    }
    atomic_store(&s_wifi_reconfigure, false);
    xSemaphoreGive(s_wifi_mutex);
    vTaskDelete(NULL);
}
#endif

static void wifi_scan_task(void *arg)
{
    (void)arg;
    wifi_scan_config_t scan = {0};
    esp_err_t err = ESP_ERR_WIFI_STATE;
    bool interrupted_association = false;
    for (int attempt = 0; attempt < 12; ++attempt) {
        err = esp_wifi_scan_start(&scan, false);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Wi-Fi scan started");
            vTaskDelete(NULL);
            return;
        }
        if (err != ESP_ERR_WIFI_STATE) break;
        /* Pause an in-progress STA association so a scan can run offline. */
        if (!interrupted_association) {
            (void)esp_wifi_disconnect();
            interrupted_association = true;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    ESP_LOGW(TAG, "Wi-Fi scan failed: %s", esp_err_to_name(err));
    atomic_store(&s_scan_failed, true);
    atomic_store(&s_scan_in_progress, false);
    if (atomic_load(&s_wifi_enabled)) {
        wifi_schedule_retry(false);
    }
    vTaskDelete(NULL);
}

static esp_err_t wifi_init(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "esp_netif init failed");
    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (!s_sta_netif) return ESP_ERR_NO_MEM;
    const char *default_hostname = NULL;
    if (esp_netif_get_hostname(s_sta_netif, &default_hostname) != ESP_OK ||
        !default_hostname || !default_hostname[0]) {
        default_hostname = CONFIG_LWIP_LOCAL_HOSTNAME;
    }
    strlcpy(s_sta_default_hostname, default_hostname, sizeof(s_sta_default_hostname));

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_cfg), TAG, "Wi-Fi init failed");
    s_sta_events = xEventGroupCreate();
    if (!s_sta_events) return ESP_ERR_NO_MEM;
    const esp_timer_create_args_t reconnect_timer_args = {
        .callback = wifi_reconnect_timer_callback,
        .name = "wifi_retry",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&reconnect_timer_args, &s_reconnect_timer),
                        TAG, "Wi-Fi retry timer create failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Wi-Fi RAM storage setup failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                   wifi_event_handler, NULL),
                        TAG, "Wi-Fi event handler registration failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                                   wifi_event_handler, NULL),
                        TAG, "IP event handler registration failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "Wi-Fi STA mode setup failed");
#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
    s_nb11_probe_events = xEventGroupCreate();
    if (!s_nb11_probe_events) return ESP_ERR_NO_MEM;
    esp_err_t probe_err = esp_wifi_set_mac(WIFI_IF_STA, s_nb11_probe_mac_a);
    atomic_store(&s_nb11_probe_armed, probe_err == ESP_OK);
    if (probe_err != ESP_OK) {
        ESP_LOGE(TAG, "NB11 initial probe MAC rejected: %s", esp_err_to_name(probe_err));
    }
#endif

    wifi_config_t config;
    bool enabled;
    credentials_load(&config, &enabled);
    atomic_store(&s_wifi_enabled, enabled);
    if (config.sta.ssid[0] != '\0') {
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &config), TAG, "Saved Wi-Fi config rejected");
    }
    xEventGroupClearBits(s_sta_events, NB11_STA_STARTED);
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");
    if (!(xEventGroupWaitBits(s_sta_events, NB11_STA_STARTED,
                              pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) & NB11_STA_STARTED)) {
        return ESP_ERR_TIMEOUT;
    }
#if defined(CONFIG_NB11_LIFECYCLE_PROBE)
    if (!(xEventGroupWaitBits(s_nb11_probe_events, NB11_PROBE_STA_STARTED,
                              pdTRUE, pdFALSE, pdMS_TO_TICKS(5000)) & NB11_PROBE_STA_STARTED)) {
        atomic_store(&s_nb11_probe_armed, false);
        ESP_LOGE(TAG, "NB11 probe: STA_START timed out; continuing baseline connection");
    } else if (atomic_load(&s_nb11_probe_armed)) {
        probe_err = esp_netif_set_hostname(s_sta_netif, "NB11-Probe-A");
        if (probe_err == ESP_OK) {
            ESP_LOGI(TAG, "NB11 probe: first MAC and hostname applied before connect");
        } else {
            atomic_store(&s_nb11_probe_armed, false);
            ESP_LOGE(TAG, "NB11 initial probe hostname rejected: %s", esp_err_to_name(probe_err));
        }
    }
#endif
    if (enabled) {
        esp_err_t connect_err = wifi_rotate_and_connect_locked();
        if (connect_err != ESP_OK) {
            ESP_LOGE(TAG, "Initial identity/connect failed; USB control remains available: %s",
                     esp_err_to_name(connect_err));
            wifi_schedule_retry(true);
        }
    }
    return ESP_OK;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root, const char *status)
{
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!body) return ESP_ERR_NO_MEM;
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, body);
    free(body);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return ESP_ERR_NO_MEM;
    cJSON_AddBoolToObject(root, "ok", false);
    cJSON_AddStringToObject(root, "error", message);
    return send_json(req, root, status);
}

/* Browser cross-site forms can reach a local IP. Require non-simple JSON and same Origin. */
static int mutation_header_error(httpd_req_t *req)
{
    size_t type_len = httpd_req_get_hdr_value_len(req, "Content-Type");
    if (type_len == 0 || type_len >= 64) return 415;
    char type[64];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK) return 415;
    const char *json = "application/json";
    size_t json_len = strlen(json);
    if (strncasecmp(type, json, json_len) != 0 ||
        (type[json_len] != '\0' && type[json_len] != ';')) return 415;
    size_t origin_len = httpd_req_get_hdr_value_len(req, "Origin");
    if (origin_len != 0) {
        char origin[64];
        if (origin_len >= sizeof(origin) ||
            httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK ||
            strcmp(origin, "http://192.168.7.1") != 0) return 403;
    }
    return 0;
}

static esp_err_t reject_bad_mutation(httpd_req_t *req, int error)
{
    return error == 403 ? send_error(req, "403 Forbidden", "invalid_origin") :
                          send_error(req, "415 Unsupported Media Type", "json_required");
}

static const char *identity_group_label(uint8_t index)
{
    if (index < NB11_IDENTITY_GROUP_COUNT) return nb11_identity_groups[index].label;
    if (index == NB11_IDENTITY_ORIGINAL_GROUP) return "Espressif";
    return "Diagnostic";
}

static void add_identity_record(cJSON *parent, const char *key,
                                const nb11_dynamic_identity_t *record, bool valid)
{
    if (!valid) {
        cJSON_AddNullToObject(parent, key);
        return;
    }
    char mac[18];
    snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x",
             record->mac[0], record->mac[1], record->mac[2],
             record->mac[3], record->mac[4], record->mac[5]);
    cJSON *item = cJSON_AddObjectToObject(parent, key);
    cJSON_AddStringToObject(item, "mac", mac);
    cJSON_AddStringToObject(item, "manufacturer", identity_group_label(record->group_index));
    cJSON_AddStringToObject(item, "hostname", record->hostname);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    esp_netif_ip_info_t usb_ip = {0}, sta_ip = {0};
    esp_netif_get_ip_info(s_usb_netif, &usb_ip);
    esp_netif_get_ip_info(s_sta_netif, &sta_ip);
    wifi_ap_record_t ap = {0};
    const bool connected = atomic_load(&s_wifi_connected);
    const bool have_ap = connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    char usb_addr[16], usb_mask[16], sta_addr[16], gateway[16];
    snprintf(usb_addr, sizeof(usb_addr), IPSTR, IP2STR(&usb_ip.ip));
    snprintf(usb_mask, sizeof(usb_mask), IPSTR, IP2STR(&usb_ip.netmask));
    snprintf(sta_addr, sizeof(sta_addr), IPSTR, IP2STR(&sta_ip.ip));
    snprintf(gateway, sizeof(gateway), IPSTR, IP2STR(&sta_ip.gw));
    esp_netif_dns_info_t usb_dns = {0};
    const bool have_usb_dns = esp_netif_get_dns_info(s_usb_netif, ESP_NETIF_DNS_MAIN,
                                                      &usb_dns) == ESP_OK &&
                              usb_dns.ip.type == ESP_IPADDR_TYPE_V4 &&
                              usb_dns.ip.u_addr.ip4.addr != 0;
    char usb_dns_addr[16];
    if (have_usb_dns) {
        snprintf(usb_dns_addr, sizeof(usb_dns_addr), IPSTR,
                 IP2STR(&usb_dns.ip.u_addr.ip4));
    }
    uint64_t rx_bytes, tx_bytes;
    char last_error[sizeof(s_wifi_last_error)];
    portENTER_CRITICAL(&s_diagnostics_mux);
    rx_bytes = s_usb_rx_bytes;
    tx_bytes = s_usb_tx_bytes;
    strlcpy(last_error, s_wifi_last_error, sizeof(last_error));
    portEXIT_CRITICAL(&s_diagnostics_mux);
    nb11_dynamic_identity_t current_identity, previous_identity;
    bool current_valid, previous_valid;
    portENTER_CRITICAL(&s_diagnostics_mux);
    current_identity = s_current_identity;
    previous_identity = s_previous_identity;
    current_valid = s_current_identity_valid;
    previous_valid = s_previous_identity_valid;
    portEXIT_CRITICAL(&s_diagnostics_mux);

    cJSON *root = cJSON_CreateObject();
    const esp_app_desc_t *app_desc = esp_app_get_description();
    cJSON *device = cJSON_AddObjectToObject(root, "device");
    cJSON_AddStringToObject(device, "name", "NEXBRIDGE");
    cJSON_AddStringToObject(device, "chip", "ESP32-S3");
    cJSON_AddStringToObject(device, "firmware", app_desc ? app_desc->version : "unknown");
    cJSON *features = cJSON_AddObjectToObject(root, "features");
    cJSON_AddBoolToObject(features, "saved_networks", true);
    cJSON_AddNumberToObject(root, "uptime_ms", (double)(esp_timer_get_time() / 1000));
    cJSON *sharing = cJSON_AddObjectToObject(root, "sharing");
    cJSON_AddBoolToObject(sharing, "enabled", atomic_load(&s_sharing_enabled));
    cJSON_AddBoolToObject(sharing, "active", atomic_load(&s_sharing_enabled) && atomic_load(&s_has_ip));
    cJSON *usb = cJSON_AddObjectToObject(root, "usb");
    cJSON_AddStringToObject(usb, "ip", usb_addr);
    cJSON_AddStringToObject(usb, "mask", usb_mask);
    cJSON_AddBoolToObject(usb, "dhcp", true);
    if (have_usb_dns) cJSON_AddStringToObject(usb, "dns", usb_dns_addr);
    else cJSON_AddNullToObject(usb, "dns");
    cJSON_AddNumberToObject(usb, "rx_bytes", (double)rx_bytes);
    cJSON_AddNumberToObject(usb, "tx_bytes", (double)tx_bytes);
    cJSON *wifi = cJSON_AddObjectToObject(root, "wifi");
    cJSON_AddBoolToObject(wifi, "enabled", atomic_load(&s_wifi_enabled));
    cJSON_AddBoolToObject(wifi, "connected", connected);
    cJSON_AddBoolToObject(wifi, "has_ip", atomic_load(&s_has_ip));
    if (last_error[0]) cJSON_AddStringToObject(wifi, "last_error", last_error);
    else cJSON_AddNullToObject(wifi, "last_error");
    if (s_saved_ssid[0] != '\0') cJSON_AddStringToObject(wifi, "ssid", s_saved_ssid);
    else cJSON_AddNullToObject(wifi, "ssid");
    if (atomic_load(&s_has_ip)) {
        cJSON_AddStringToObject(wifi, "ip", sta_addr);
        cJSON_AddStringToObject(wifi, "gw", gateway);
    } else {
        cJSON_AddNullToObject(wifi, "ip");
        cJSON_AddNullToObject(wifi, "gw");
    }
    if (have_ap) cJSON_AddNumberToObject(wifi, "rssi", ap.rssi);
    else cJSON_AddNullToObject(wifi, "rssi");
    cJSON *identity = cJSON_AddObjectToObject(root, "identity");
    unsigned preference = atomic_load(&s_identity_preference);
    cJSON_AddStringToObject(identity, "preference",
                            preference == NB11_IDENTITY_ALL_MANUFACTURERS
                                ? "All" : identity_group_label(preference));
    cJSON_AddStringToObject(identity, "mode", atomic_load(&s_identity_original) ? "original" : "rotate");
    add_identity_record(identity, "current", &current_identity, current_valid);
    add_identity_record(identity, "previous", &previous_identity, previous_valid);
    return send_json(req, root, "200 OK");
}

static esp_err_t identity_preference_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    int header_error = mutation_header_error(req);
    if (header_error) return reject_bad_mutation(req, header_error);
    if (req->content_len <= 0 || req->content_len > API_BODY_MAX) {
        return send_error(req, "400 Bad Request", "invalid_body_size");
    }
    char *body = calloc(1, req->content_len + 1);
    if (!body) return send_error(req, "500 Internal Server Error", "out_of_memory");
    int received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) break;
        received += n;
    }
    if (received != req->content_len) {
        free(body);
        return send_error(req, "400 Bad Request", "incomplete_body");
    }
    cJSON *json = cJSON_Parse(body);
    free(body);
    if (!cJSON_IsObject(json)) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", "invalid_json");
    }
    const cJSON *manufacturer = cJSON_GetObjectItemCaseSensitive(json, "manufacturer");
    uint8_t selection = NB11_IDENTITY_ALL_MANUFACTURERS;
    bool matched = cJSON_IsString(manufacturer) && manufacturer->valuestring &&
                   strcmp(manufacturer->valuestring, "All") == 0;
    if (!matched && cJSON_IsString(manufacturer) && manufacturer->valuestring) {
        for (uint8_t i = 0; i < NB11_IDENTITY_GROUP_COUNT; ++i) {
            if (strcmp(manufacturer->valuestring, nb11_identity_groups[i].label) == 0) {
                selection = i;
                matched = true;
                break;
            }
        }
    }
    cJSON_Delete(json);
    if (!matched) return send_error(req, "400 Bad Request", "invalid_manufacturer");
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    esp_err_t err = nb11_identity_set_preference(selection);
    if (err == ESP_OK) atomic_store(&s_identity_preference, selection);
    xSemaphoreGive(s_wifi_mutex);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not save manufacturer preference: %s", esp_err_to_name(err));
        return send_error(req, "500 Internal Server Error", "preference_save_failed");
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "manufacturer",
                            selection == NB11_IDENTITY_ALL_MANUFACTURERS
                                ? "All" : nb11_identity_groups[selection].label);
    cJSON_AddStringToObject(root, "applies_on", "next_connection");
    return send_json(req, root, "200 OK");
}

static esp_err_t identity_mode_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    int header_error = mutation_header_error(req);
    if (header_error) return reject_bad_mutation(req, header_error);
    if (req->content_len <= 0 || req->content_len > API_BODY_MAX) {
        return send_error(req, "400 Bad Request", "invalid_body_size");
    }
    char *body = calloc(1, req->content_len + 1);
    if (!body) return send_error(req, "500 Internal Server Error", "out_of_memory");
    int received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) break;
        received += n;
    }
    if (received != req->content_len) {
        free(body);
        return send_error(req, "400 Bad Request", "incomplete_body");
    }
    cJSON *json = cJSON_Parse(body);
    free(body);
    if (!cJSON_IsObject(json)) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", "invalid_json");
    }
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(json, "mode");
    bool original = cJSON_IsString(mode) && mode->valuestring &&
                    strcmp(mode->valuestring, "original") == 0;
    bool rotate = cJSON_IsString(mode) && mode->valuestring &&
                  strcmp(mode->valuestring, "rotate") == 0;
    cJSON_Delete(json);
    if (!original && !rotate) return send_error(req, "400 Bad Request", "invalid_mode");
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    esp_err_t err = ESP_OK;
    if (original) {
        uint8_t factory_mac[6];
        err = esp_efuse_mac_get_default(factory_mac);
    }
    if (err == ESP_OK) err = nb11_identity_set_original_mode(original);
    if (err == ESP_OK) atomic_store(&s_identity_original, original);
    xSemaphoreGive(s_wifi_mutex);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not save identity mode: %s", esp_err_to_name(err));
        return send_error(req, "500 Internal Server Error", "mode_save_failed");
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "mode", original ? "original" : "rotate");
    cJSON_AddStringToObject(root, "applies_on", "next_connection");
    return send_json(req, root, "200 OK");
}

static esp_err_t scan_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    if (atomic_exchange(&s_scan_failed, false)) {
        return send_error(req, "503 Service Unavailable", "scan_unavailable");
    }
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    if (atomic_load(&s_wifi_reconfigure)) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    if (!atomic_load(&s_scan_in_progress) && !atomic_load(&s_scan_valid)) {
        atomic_store(&s_scan_in_progress, true);
        (void)esp_timer_stop(s_reconnect_timer);
        if (xTaskCreate(wifi_scan_task, "nexbridge_scan", 3072, NULL, 4, NULL) != pdPASS) {
            atomic_store(&s_scan_in_progress, false);
            xSemaphoreGive(s_wifi_mutex);
            return send_error(req, "503 Service Unavailable", "scan_unavailable");
        }
    }
    xSemaphoreGive(s_wifi_mutex);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "scanning", atomic_load(&s_scan_in_progress));
    cJSON *networks = cJSON_AddArrayToObject(root, "networks");
    if (atomic_load(&s_scan_valid) && !atomic_load(&s_scan_in_progress)) {
        for (uint16_t i = 0; i < s_scan_count; ++i) {
            cJSON *item = cJSON_CreateObject();
            char ssid[sizeof(s_scan_records[i].ssid) + 1] = {0};
            memcpy(ssid, s_scan_records[i].ssid, sizeof(s_scan_records[i].ssid));
            cJSON_AddStringToObject(item, "ssid", ssid);
            cJSON_AddNumberToObject(item, "rssi", s_scan_records[i].rssi);
            cJSON_AddNumberToObject(item, "auth", s_scan_records[i].authmode);
            cJSON_AddItemToArray(networks, item);
        }
        atomic_store(&s_scan_valid, false);
    }
    return send_json(req, root, "200 OK");
}

/* Call with s_wifi_mutex held after the selected profile has been saved. */
static esp_err_t wifi_connect_config_locked(wifi_config_t *config, const char *ssid)
{
    atomic_store(&s_wifi_reconfigure, true);
    (void)esp_timer_stop(s_reconnect_timer);
    esp_err_t stop_err = esp_wifi_disconnect();
    if (stop_err != ESP_OK && stop_err != ESP_ERR_WIFI_NOT_CONNECT) {
        ESP_LOGW(TAG, "Could not stop previous Wi-Fi association: %s", esp_err_to_name(stop_err));
    }
    esp_err_t err = ESP_OK;
    for (int attempt = 0; attempt < 8; ++attempt) {
        err = esp_wifi_set_config(WIFI_IF_STA, config);
        if (err != ESP_ERR_WIFI_STATE) break;
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    if (err != ESP_OK) {
        /* A newly selected NVS profile must not retry the old driver configuration. */
        atomic_store(&s_wifi_enabled, false);
        esp_err_t persist_err = nb11_network_store_set_enabled(&s_network_store, false);
        if (persist_err != ESP_OK) {
            ESP_LOGE(TAG, "Could not disable failed Wi-Fi selection in NVS: %s",
                     esp_err_to_name(persist_err));
        }
    }
    if (err == ESP_OK) {
        strlcpy(s_saved_ssid, ssid, sizeof(s_saved_ssid));
        atomic_store(&s_retry_failures, 0);
        atomic_store(&s_wifi_enabled, true);
        err = wifi_rotate_and_connect_locked();
    }
    atomic_store(&s_wifi_reconfigure, false);
    if (err != ESP_OK && atomic_load(&s_wifi_enabled)) wifi_schedule_retry(true);
    return err;
}

static esp_err_t connect_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    int header_error = mutation_header_error(req);
    if (header_error) return reject_bad_mutation(req, header_error);
    if (req->content_len <= 0 || req->content_len > API_BODY_MAX) {
        return send_error(req, "400 Bad Request", "invalid_body_size");
    }
    char *body = calloc(1, req->content_len + 1);
    if (!body) return send_error(req, "500 Internal Server Error", "out_of_memory");
    int received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) break;
        received += n;
    }
    if (received != req->content_len) {
        free(body);
        return send_error(req, "400 Bad Request", "incomplete_body");
    }
    cJSON *json = cJSON_Parse(body);
    free(body);
    if (!json) {
        return send_error(req, "400 Bad Request", "invalid_json");
    }
    const cJSON *ssid_json = cJSON_GetObjectItemCaseSensitive(json, "ssid");
    const cJSON *password_json = cJSON_GetObjectItemCaseSensitive(json, "password");
    if (!cJSON_IsString(ssid_json) || !cJSON_IsString(password_json) ||
        strlen(ssid_json->valuestring) == 0 || strlen(ssid_json->valuestring) > 32 ||
        strlen(password_json->valuestring) > 63) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", "invalid_credentials");
    }

    char ssid[33], password[64];
    strlcpy(ssid, ssid_json->valuestring, sizeof(ssid));
    strlcpy(password, password_json->valuestring, sizeof(password));
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, ssid, strlen(ssid));
    strlcpy((char *)config.sta.password, password, sizeof(config.sta.password));
    cJSON_Delete(json);

    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    if (atomic_load(&s_scan_in_progress)) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "503 Service Unavailable", "scan_busy");
    }
    esp_err_t err = nb11_network_store_upsert(&s_network_store, ssid, password);
    if (err == ESP_ERR_NO_MEM) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "409 Conflict", "network_limit_reached");
    }
    if (err != ESP_OK) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "500 Internal Server Error", "network_save_failed");
    }
    err = wifi_connect_config_locked(&config, ssid);
    xSemaphoreGive(s_wifi_mutex);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi connect request failed: %s", esp_err_to_name(err));
        return send_error(req, "500 Internal Server Error", "connect_request_failed");
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "state", "connecting");
    return send_json(req, root, "202 Accepted");
}

static esp_err_t disconnect_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    /* The released 1.0 Android app sends an empty, Origin-free POST here. */
    int header_error = req->content_len == 0 &&
                       httpd_req_get_hdr_value_len(req, "Origin") == 0
                           ? 0 : mutation_header_error(req);
    if (header_error) return reject_bad_mutation(req, header_error);
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    esp_err_t err = nb11_network_store_set_enabled(&s_network_store, false);
    if (err == ESP_OK) {
        atomic_store(&s_wifi_enabled, false);
        (void)esp_timer_stop(s_reconnect_timer);
        esp_err_t disconnect_err = esp_wifi_disconnect();
        if (disconnect_err != ESP_OK && disconnect_err != ESP_ERR_WIFI_NOT_CONNECT) {
            err = disconnect_err;
        }
    }
    xSemaphoreGive(s_wifi_mutex);
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_CONNECT) {
        return send_error(req, "500 Internal Server Error", "disconnect_failed");
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "state", "disconnected");
    return send_json(req, root, "200 OK");
}

static esp_err_t networks_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "500 Internal Server Error", "out_of_memory");
    }
    cJSON *networks = cJSON_AddArrayToObject(root, "networks");
    for (uint8_t i = 0; i < s_network_store.count; ++i) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "ssid", s_network_store.records[i].ssid);
        cJSON_AddBoolToObject(item, "active", s_network_store.selected == i);
        cJSON_AddItemToArray(networks, item);
    }
    xSemaphoreGive(s_wifi_mutex);
    return send_json(req, root, "200 OK");
}

static esp_err_t read_network_ssid(httpd_req_t *req, char ssid[33])
{
    if (req->content_len <= 0 || req->content_len >= 128) return ESP_ERR_INVALID_ARG;
    char body[128] = {0};
    int received = 0;
    while (received < req->content_len) {
        int count = httpd_req_recv(req, body + received, req->content_len - received);
        if (count <= 0) return ESP_ERR_INVALID_ARG;
        received += count;
    }
    cJSON *json = cJSON_Parse(body);
    const cJSON *item = cJSON_IsObject(json) ? cJSON_GetObjectItemCaseSensitive(json, "ssid") : NULL;
    bool valid = cJSON_IsString(item) && item->valuestring &&
                 strlen(item->valuestring) > 0 && strlen(item->valuestring) <= 32;
    if (valid) strlcpy(ssid, item->valuestring, 33);
    cJSON_Delete(json);
    return valid ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t networks_connect_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    int header_error = mutation_header_error(req);
    if (header_error) return reject_bad_mutation(req, header_error);
    char ssid[33] = {0};
    if (read_network_ssid(req, ssid) != ESP_OK) {
        return send_error(req, "400 Bad Request", "invalid_ssid");
    }
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    if (atomic_load(&s_scan_in_progress)) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "503 Service Unavailable", "scan_busy");
    }
    int index = nb11_network_store_find(&s_network_store, ssid);
    if (index < 0) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "404 Not Found", "network_not_found");
    }
    wifi_config_t config = {0};
    const nb11_network_record_t *record = &s_network_store.records[index];
    memcpy(config.sta.ssid, record->ssid, strlen(record->ssid));
    strlcpy((char *)config.sta.password, record->password, sizeof(config.sta.password));
    esp_err_t err = nb11_network_store_select(&s_network_store, ssid);
    if (err != ESP_OK) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "500 Internal Server Error", "network_save_failed");
    }
    err = wifi_connect_config_locked(&config, ssid);
    xSemaphoreGive(s_wifi_mutex);
    if (err != ESP_OK) return send_error(req, "500 Internal Server Error", "connect_request_failed");
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "state", "connecting");
    return send_json(req, root, "202 Accepted");
}

static esp_err_t networks_forget_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    int header_error = mutation_header_error(req);
    if (header_error) return reject_bad_mutation(req, header_error);
    char ssid[33] = {0};
    if (read_network_ssid(req, ssid) != ESP_OK) {
        return send_error(req, "400 Bad Request", "invalid_ssid");
    }
    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "wifi_busy");
    }
    if (nb11_network_store_find(&s_network_store, ssid) < 0) {
        xSemaphoreGive(s_wifi_mutex);
        return send_error(req, "404 Not Found", "network_not_found");
    }
    bool was_selected = false;
    esp_err_t err = nb11_network_store_forget(&s_network_store, ssid,
                                              atomic_load(&s_wifi_enabled), &was_selected);
    if (err == ESP_OK && was_selected) {
        atomic_store(&s_wifi_enabled, false);
        (void)esp_timer_stop(s_reconnect_timer);
        esp_err_t disconnect_err = esp_wifi_disconnect();
        if (disconnect_err != ESP_OK && disconnect_err != ESP_ERR_WIFI_NOT_CONNECT) {
            ESP_LOGW(TAG, "Wi-Fi disconnect after forget: %s", esp_err_to_name(disconnect_err));
        }
        s_saved_ssid[0] = '\0';
        wifi_config_t empty = {0};
        esp_err_t clear_err = esp_wifi_set_config(WIFI_IF_STA, &empty);
        if (clear_err != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi RAM config clear deferred until reboot: %s", esp_err_to_name(clear_err));
        }
    }
    xSemaphoreGive(s_wifi_mutex);
    if (err != ESP_OK) return send_error(req, "500 Internal Server Error", "network_save_failed");
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "forgotten", ssid);
    return send_json(req, root, "200 OK");
}

static esp_err_t sharing_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return send_error(req, "403 Forbidden", "usb_interface_only");
    int header_error = mutation_header_error(req);
    if (header_error) return reject_bad_mutation(req, header_error);
    if (req->content_len <= 0 || req->content_len >= 64) {
        return send_error(req, "400 Bad Request", "invalid_body_size");
    }
    char body[64] = {0};
    int received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) return send_error(req, "400 Bad Request", "incomplete_body");
        received += n;
    }
    cJSON *json = cJSON_Parse(body);
    if (!json) return send_error(req, "400 Bad Request", "invalid_json");
    const cJSON *enabled_item = cJSON_GetObjectItemCaseSensitive(json, "enabled");
    if (!cJSON_IsBool(enabled_item)) {
        cJSON_Delete(json);
        return send_error(req, "400 Bad Request", "invalid_enabled");
    }
    bool enabled = cJSON_IsTrue(enabled_item);
    cJSON_Delete(json);

    if (xSemaphoreTake(s_wifi_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return send_error(req, "503 Service Unavailable", "sharing_busy");
    }
    bool previous = atomic_load(&s_sharing_enabled);
    esp_err_t err = ESP_OK;
    if (enabled != previous) {
        err = enabled ? esp_netif_napt_enable(s_usb_netif) : esp_netif_napt_disable(s_usb_netif);
        if (err == ESP_OK) {
            err = sharing_save(enabled);
            if (err == ESP_OK) atomic_store(&s_sharing_enabled, enabled);
            else {
                esp_err_t rollback = previous ? esp_netif_napt_enable(s_usb_netif)
                                              : esp_netif_napt_disable(s_usb_netif);
                if (rollback != ESP_OK) ESP_LOGE(TAG, "Could not restore sharing after NVS failure");
            }
        }
    }
    xSemaphoreGive(s_wifi_mutex);
    if (err != ESP_OK) return send_error(req, "500 Internal Server Error", "sharing_change_failed");
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "enabled", enabled);
    return send_json(req, root, "200 OK");
}

static esp_err_t apk_info(const esp_partition_t **partition_out, uint32_t *size_out)
{
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)APK_PARTITION_SUBTYPE, "apk");
    if (!partition || partition->size < APK_HEADER_SIZE) return ESP_ERR_NOT_FOUND;
    uint8_t header[APK_HEADER_SIZE];
    esp_err_t err = esp_partition_read(partition, 0, header, sizeof(header));
    if (err != ESP_OK) return err;
    if (memcmp(header, "NXAPK001", 8) != 0) return ESP_ERR_INVALID_STATE;
    uint32_t size = (uint32_t)header[8] | ((uint32_t)header[9] << 8) |
                    ((uint32_t)header[10] << 16) | ((uint32_t)header[11] << 24);
    if (size == 0 || size > partition->size - APK_HEADER_SIZE) return ESP_ERR_INVALID_SIZE;
    *partition_out = partition;
    *size_out = size;
    return ESP_OK;
}

static esp_err_t download_page_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "USB only");
    extern const uint8_t web_index_start[] asm("_binary_index_html_start");
    extern const uint8_t web_index_end[] asm("_binary_index_html_end");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(req, (const char *)web_index_start,
                           (size_t)(web_index_end - web_index_start - 1));
}

static esp_err_t apk_download_handler(httpd_req_t *req)
{
    if (!request_from_usb_client(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "USB only");
    const esp_partition_t *partition;
    uint32_t size;
    if (apk_info(&partition, &size) != ESP_OK) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "APK unavailable");
    }
    httpd_resp_set_type(req, "application/vnd.android.package-archive");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"NEXBRIDGE.apk\"");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    uint8_t buffer[1024];
    for (uint32_t offset = 0; offset < size; offset += sizeof(buffer)) {
        size_t count = size - offset < sizeof(buffer) ? size - offset : sizeof(buffer);
        if (esp_partition_read(partition, APK_HEADER_SIZE + offset, buffer, count) != ESP_OK) {
            return ESP_FAIL;
        }
        if (httpd_resp_send_chunk(req, (const char *)buffer, count) != ESP_OK) return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t start_http_api(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    static struct ifreq usb_if = {0};
    ESP_RETURN_ON_ERROR(esp_netif_get_netif_impl_name(s_usb_netif, usb_if.ifr_name),
                        TAG, "could not get USB interface name");
    config.if_name = &usb_if;
    config.max_uri_handlers = 12;
    config.lru_purge_enable = true;
    ESP_RETURN_ON_ERROR(httpd_start(&s_httpd, &config), TAG, "HTTP API start failed");

    const httpd_uri_t routes[] = {
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/api/identity/preference", .method = HTTP_POST,
         .handler = identity_preference_handler},
        {.uri = "/api/identity/mode", .method = HTTP_POST,
         .handler = identity_mode_handler},
        {.uri = "/api/scan", .method = HTTP_GET, .handler = scan_handler},
        {.uri = "/api/connect", .method = HTTP_POST, .handler = connect_handler},
        {.uri = "/api/disconnect", .method = HTTP_POST, .handler = disconnect_handler},
        {.uri = "/api/sharing", .method = HTTP_POST, .handler = sharing_handler},
        {.uri = "/api/networks", .method = HTTP_GET, .handler = networks_handler},
        {.uri = "/api/networks/connect", .method = HTTP_POST,
         .handler = networks_connect_handler},
        {.uri = "/api/networks/forget", .method = HTTP_POST,
         .handler = networks_forget_handler},
        {.uri = "/", .method = HTTP_GET, .handler = download_page_handler},
        {.uri = "/download/nexbridge.apk", .method = HTTP_GET, .handler = apk_download_handler},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &routes[i]), TAG,
                            "HTTP route registration failed");
    }
    ESP_LOGI(TAG, "USB control API listening at http://192.168.7.1/api");
    return ESP_OK;
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    atomic_store(&s_sharing_enabled, sharing_load());
    uint8_t preference = NB11_IDENTITY_ALL_MANUFACTURERS;
    ESP_ERROR_CHECK(nb11_identity_get_preference(&preference));
    atomic_store(&s_identity_preference, preference);
    bool original_mode = false;
    ESP_ERROR_CHECK(nb11_identity_get_original_mode(&original_mode));
    atomic_store(&s_identity_original, original_mode);
    ESP_ERROR_CHECK(nb11_identity_get_last(&s_previous_identity, &s_previous_identity_valid));
    esp_err_t led_err = rgb_init();
    if (led_err == ESP_OK) {
        (void)led_strip_set_pixel(s_rgb, 0, 0, 0, 12);
        (void)led_strip_refresh(s_rgb);
        if (xTaskCreate(rgb_task, "nexbridge_rgb", 2048, NULL, 1, NULL) != pdPASS) {
            ESP_LOGW(TAG, "RGB task could not start");
        }
    } else {
        ESP_LOGW(TAG, "RGB LED unavailable: %s", esp_err_to_name(led_err));
    }
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_wifi_mutex = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(s_wifi_mutex ? ESP_OK : ESP_ERR_NO_MEM);

    ESP_ERROR_CHECK(usb_netif_init());
    ESP_ERROR_CHECK(wifi_init());
    ESP_ERROR_CHECK(start_http_api());
}
