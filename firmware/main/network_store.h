#ifndef NB11_NETWORK_STORE_H
#define NB11_NETWORK_STORE_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define NB11_NETWORK_MAX 8
#define NB11_NETWORK_NONE 0xff

typedef struct {
    char ssid[33];
    char password[64];
} nb11_network_record_t;

typedef struct {
    uint8_t version;
    uint8_t count;
    uint8_t selected;
    nb11_network_record_t records[NB11_NETWORK_MAX];
} nb11_network_store_t;

/* Call once at boot, before concurrent Wi-Fi operations. Migrates the legacy credential. */
esp_err_t nb11_network_store_load(nb11_network_store_t *store, bool *enabled);
int nb11_network_store_find(const nb11_network_store_t *store, const char *ssid);
esp_err_t nb11_network_store_upsert(nb11_network_store_t *store, const char *ssid,
                                    const char *password);
esp_err_t nb11_network_store_select(nb11_network_store_t *store, const char *ssid);
esp_err_t nb11_network_store_set_enabled(const nb11_network_store_t *store, bool enabled);
esp_err_t nb11_network_store_forget(nb11_network_store_t *store, const char *ssid,
                                    bool currently_enabled, bool *was_selected);

#endif
