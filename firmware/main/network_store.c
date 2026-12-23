#include "network_store.h"

#include <string.h>
#include "esp_log.h"
#include "nvs.h"

#define NB11_NETWORK_STORE_VERSION 1
#define NB11_NETWORK_STORE_KEY "networks1"

static const char *TAG = "nb11_networks";

static bool valid_string(const char *value, size_t capacity, bool allow_empty)
{
    size_t size = strnlen(value, capacity);
    return size < capacity && (allow_empty || size > 0);
}

static bool store_valid(const nb11_network_store_t *store)
{
    if (store->version != NB11_NETWORK_STORE_VERSION || store->count > NB11_NETWORK_MAX ||
        (store->selected != NB11_NETWORK_NONE && store->selected >= store->count)) return false;
    for (uint8_t i = 0; i < store->count; ++i) {
        if (!valid_string(store->records[i].ssid, sizeof(store->records[i].ssid), false) ||
            !valid_string(store->records[i].password, sizeof(store->records[i].password), true)) return false;
        for (uint8_t j = 0; j < i; ++j) {
            if (strcmp(store->records[j].ssid, store->records[i].ssid) == 0) return false;
        }
    }
    return true;
}

static esp_err_t save_store(const nb11_network_store_t *store, bool enabled)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    const nb11_network_record_t *selected = store->selected < store->count
        ? &store->records[store->selected] : NULL;
    err = nvs_set_blob(nvs, NB11_NETWORK_STORE_KEY, store, sizeof(*store));
    if (err == ESP_OK) err = nvs_set_str(nvs, "ssid", selected ? selected->ssid : "");
    if (err == ESP_OK) err = nvs_set_str(nvs, "password", selected ? selected->password : "");
    if (err == ESP_OK) err = nvs_set_u8(nvs, "enabled", enabled && selected ? 1 : 0);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t nb11_network_store_load(nb11_network_store_t *store, bool *enabled)
{
    if (!store || !enabled) return ESP_ERR_INVALID_ARG;
    memset(store, 0, sizeof(*store));
    store->version = NB11_NETWORK_STORE_VERSION;
    store->selected = NB11_NETWORK_NONE;
    *enabled = false;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    nb11_network_store_t candidate = {0};
    size_t length = sizeof(candidate);
    esp_err_t read_err = nvs_get_blob(nvs, NB11_NETWORK_STORE_KEY, &candidate, &length);
    uint8_t stored_enabled = 0;
    (void)nvs_get_u8(nvs, "enabled", &stored_enabled);
    if (read_err == ESP_OK && length == sizeof(candidate) && store_valid(&candidate)) {
        *store = candidate;
        *enabled = stored_enabled != 0 && store->selected < store->count;
        nvs_close(nvs);
        return ESP_OK;
    }
    if (read_err != ESP_OK && read_err != ESP_ERR_NVS_NOT_FOUND &&
        read_err != ESP_ERR_NVS_INVALID_LENGTH && read_err != ESP_ERR_NVS_TYPE_MISMATCH) {
        nvs_close(nvs);
        return read_err;
    }
    if (read_err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Invalid saved network database; checking legacy credential");
    }
    nb11_network_record_t legacy = {0};
    size_t ssid_length = sizeof(legacy.ssid);
    size_t password_length = sizeof(legacy.password);
    bool have_legacy = nvs_get_str(nvs, "ssid", legacy.ssid, &ssid_length) == ESP_OK &&
                       nvs_get_str(nvs, "password", legacy.password, &password_length) == ESP_OK &&
                       valid_string(legacy.ssid, sizeof(legacy.ssid), false) &&
                       valid_string(legacy.password, sizeof(legacy.password), true);
    nvs_close(nvs);
    if (have_legacy) {
        store->records[0] = legacy;
        store->count = 1;
        store->selected = 0;
        *enabled = stored_enabled != 0;
    }
    err = save_store(store, *enabled);
    if (err != ESP_OK) ESP_LOGW(TAG, "Network database migration save failed: %s", esp_err_to_name(err));
    return err;
}

int nb11_network_store_find(const nb11_network_store_t *store, const char *ssid)
{
    if (!store || !ssid) return -1;
    for (uint8_t i = 0; i < store->count; ++i) {
        if (strcmp(store->records[i].ssid, ssid) == 0) return i;
    }
    return -1;
}

esp_err_t nb11_network_store_upsert(nb11_network_store_t *store, const char *ssid,
                                    const char *password)
{
    if (!store || !ssid || !password || !valid_string(ssid, 33, false) ||
        !valid_string(password, 64, true)) return ESP_ERR_INVALID_ARG;
    nb11_network_store_t next = *store;
    int index = nb11_network_store_find(&next, ssid);
    if (index < 0) {
        if (next.count >= NB11_NETWORK_MAX) return ESP_ERR_NO_MEM;
        index = next.count++;
    }
    memset(&next.records[index], 0, sizeof(next.records[index]));
    strlcpy(next.records[index].ssid, ssid, sizeof(next.records[index].ssid));
    strlcpy(next.records[index].password, password, sizeof(next.records[index].password));
    next.selected = (uint8_t)index;
    esp_err_t err = save_store(&next, true);
    if (err == ESP_OK) *store = next;
    return err;
}

esp_err_t nb11_network_store_select(nb11_network_store_t *store, const char *ssid)
{
    if (!store || !ssid) return ESP_ERR_INVALID_ARG;
    int index = nb11_network_store_find(store, ssid);
    if (index < 0) return ESP_ERR_NOT_FOUND;
    nb11_network_store_t next = *store;
    next.selected = (uint8_t)index;
    esp_err_t err = save_store(&next, true);
    if (err == ESP_OK) *store = next;
    return err;
}

esp_err_t nb11_network_store_set_enabled(const nb11_network_store_t *store, bool enabled)
{
    if (!store) return ESP_ERR_INVALID_ARG;
    return save_store(store, enabled);
}

esp_err_t nb11_network_store_forget(nb11_network_store_t *store, const char *ssid,
                                    bool currently_enabled, bool *was_selected)
{
    if (!store || !ssid || !was_selected) return ESP_ERR_INVALID_ARG;
    int index = nb11_network_store_find(store, ssid);
    if (index < 0) return ESP_ERR_NOT_FOUND;
    nb11_network_store_t next = *store;
    bool selected = next.selected == index;
    for (uint8_t i = index; i + 1 < next.count; ++i) next.records[i] = next.records[i + 1];
    memset(&next.records[next.count - 1], 0, sizeof(next.records[0]));
    --next.count;
    if (selected) next.selected = NB11_NETWORK_NONE;
    else if (next.selected != NB11_NETWORK_NONE && next.selected > index) --next.selected;
    esp_err_t err = save_store(&next, currently_enabled && !selected);
    if (err == ESP_OK) {
        *store = next;
        *was_selected = selected;
    }
    return err;
}
