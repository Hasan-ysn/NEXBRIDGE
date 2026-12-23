#include "identity_dynamic.h"

#include <string.h>
#include "esp_random.h"
#include "esp_log.h"
#include "identity_pool.h"
#include "nvs.h"

#define NB11_IDENTITY_NVS_VERSION 1
static const char *TAG = "nb11_identity";

typedef struct {
    uint8_t version;
    uint8_t mac[6];
    uint8_t group_index;
    uint8_t hostname_index;
} nb11_saved_identity_t;

static uint32_t uniform_index(uint32_t count)
{
    const uint32_t limit = UINT32_MAX - (UINT32_MAX % count);
    uint32_t value;
    do {
        value = esp_random();
    } while (value >= limit);
    return value % count;
}

static esp_err_t read_preference(nvs_handle_t nvs, uint8_t *group_index)
{
    uint8_t stored = NB11_IDENTITY_ALL_MANUFACTURERS;
    esp_err_t err = nvs_get_u8(nvs, "mfg_pref", &stored);
    if (err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_TYPE_MISMATCH) {
        if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
            ESP_LOGW(TAG, "Saved manufacturer preference has wrong type; using All");
        }
        *group_index = NB11_IDENTITY_ALL_MANUFACTURERS;
        return ESP_OK;
    }
    if (err != ESP_OK) return err;
    if (stored != NB11_IDENTITY_ALL_MANUFACTURERS &&
        stored >= NB11_IDENTITY_GROUP_COUNT) {
        ESP_LOGW(TAG, "Invalid saved manufacturer preference; using All");
        stored = NB11_IDENTITY_ALL_MANUFACTURERS;
    }
    *group_index = stored;
    return ESP_OK;
}

esp_err_t nb11_identity_get_preference(uint8_t *group_index)
{
    if (!group_index) return ESP_ERR_INVALID_ARG;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        *group_index = NB11_IDENTITY_ALL_MANUFACTURERS;
        return ESP_OK;
    }
    if (err != ESP_OK) return err;
    err = read_preference(nvs, group_index);
    nvs_close(nvs);
    return err;
}

esp_err_t nb11_identity_set_preference(uint8_t group_index)
{
    if (group_index != NB11_IDENTITY_ALL_MANUFACTURERS &&
        group_index >= NB11_IDENTITY_GROUP_COUNT) return ESP_ERR_INVALID_ARG;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(nvs, "mfg_pref", group_index);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t nb11_identity_get_original_mode(bool *original)
{
    if (!original) return ESP_ERR_INVALID_ARG;
    *original = false;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    uint8_t stored = 0;
    err = nvs_get_u8(nvs, "id_orig", &stored);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_TYPE_MISMATCH) {
        if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
            ESP_LOGW(TAG, "Saved identity mode has wrong type; using rotation");
        }
        return ESP_OK;
    }
    if (err != ESP_OK) return err;
    if (stored > 1) {
        ESP_LOGW(TAG, "Invalid saved identity mode; using rotation");
        return ESP_OK;
    }
    *original = stored == 1;
    return ESP_OK;
}

esp_err_t nb11_identity_set_original_mode(bool original)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(nvs, "id_orig", original ? 1 : 0);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

static bool saved_identity_decode(const nb11_saved_identity_t *saved,
                                  nb11_dynamic_identity_t *out)
{
    if (saved->version != NB11_IDENTITY_NVS_VERSION) return false;
    if (saved->group_index < NB11_IDENTITY_GROUP_COUNT &&
        saved->hostname_index < NB11_IDENTITY_COUNT &&
        nb11_identity_pool[saved->hostname_index].group_index == saved->group_index &&
        memcmp(saved->mac, nb11_identity_groups[saved->group_index].source_oui, 3) == 0) {
        memcpy(out->mac, saved->mac, sizeof(out->mac));
        out->group_index = saved->group_index;
        strlcpy(out->hostname, nb11_identity_pool[saved->hostname_index].hostname,
                sizeof(out->hostname));
        return true;
    }
#if defined(NB11_DIAG_FIXED_MAC_AB)
    if (saved->group_index == NB11_IDENTITY_ALL_MANUFACTURERS &&
        saved->hostname_index <= 1) {
        memcpy(out->mac, saved->mac, sizeof(out->mac));
        out->group_index = saved->group_index;
        strlcpy(out->hostname, saved->hostname_index ? "NB11-Probe-B" : "NB11-Probe-A",
                sizeof(out->hostname));
        return true;
    }
#endif
    return false;
}

esp_err_t nb11_identity_get_last(nb11_dynamic_identity_t *out, bool *valid)
{
    if (!out || !valid) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    *valid = false;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    nb11_saved_identity_t saved = {0};
    size_t length = sizeof(saved);
    err = nvs_get_blob(nvs, "last_ident", &saved, &length);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_INVALID_LENGTH ||
        err == ESP_ERR_NVS_TYPE_MISMATCH) return ESP_OK;
    if (err != ESP_OK) return err;
    if (length == sizeof(saved)) *valid = saved_identity_decode(&saved, out);
    return ESP_OK;
}

esp_err_t nb11_identity_generate_and_persist(nb11_dynamic_identity_t *out,
                                              nb11_dynamic_identity_t *previous_out,
                                              bool *previous_valid)
{
    if (!out || !previous_valid) return ESP_ERR_INVALID_ARG;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("nexbridge", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;

    nb11_saved_identity_t previous = {0};
    size_t length = sizeof(previous);
    esp_err_t read_err = nvs_get_blob(nvs, "last_ident", &previous, &length);
    if (read_err != ESP_OK && read_err != ESP_ERR_NVS_NOT_FOUND &&
        read_err != ESP_ERR_NVS_INVALID_LENGTH &&
        read_err != ESP_ERR_NVS_TYPE_MISMATCH) {
        nvs_close(nvs);
        return read_err;
    }
    nb11_dynamic_identity_t decoded_previous = {0};
    bool have_previous = read_err == ESP_OK && length == sizeof(previous) &&
                         saved_identity_decode(&previous, &decoded_previous);
    if (previous_out) {
        if (have_previous) *previous_out = decoded_previous;
        else memset(previous_out, 0, sizeof(*previous_out));
    }
    *previous_valid = have_previous;
    nb11_saved_identity_t next = {.version = NB11_IDENTITY_NVS_VERSION};
#if defined(NB11_DIAG_FIXED_MAC_AB)
    /* Disposable diagnostic: same controller, known probe identities only. */
    static const uint8_t probe_a[6] = {0x02, 0x4e, 0x58, 0x11, 0x00, 0x01};
    static const uint8_t probe_b[6] = {0x02, 0x4e, 0x58, 0x11, 0x00, 0x02};
    const bool use_b = have_previous && memcmp(previous.mac, probe_a, sizeof(probe_a)) == 0;
    memcpy(next.mac, use_b ? probe_b : probe_a, sizeof(next.mac));
    next.group_index = 0xff; /* Diagnostic identity, outside manufacturer groups. */
    next.hostname_index = use_b ? 1 : 0;
#else
    uint8_t preference;
    esp_err_t pref_err = read_preference(nvs, &preference);
    if (pref_err != ESP_OK) {
        nvs_close(nvs);
        return pref_err;
    }
    uint32_t group_index = preference == NB11_IDENTITY_ALL_MANUFACTURERS
                               ? uniform_index(NB11_IDENTITY_GROUP_COUNT)
                               : preference;
    next.group_index = (uint8_t)group_index;
    memcpy(next.mac, nb11_identity_groups[group_index].source_oui, 3);
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        esp_fill_random(next.mac + 3, 3);
        if (!have_previous || memcmp(next.mac, previous.mac, sizeof(next.mac)) != 0) break;
        if (attempt == 31) {
            nvs_close(nvs);
            return ESP_ERR_INVALID_STATE;
        }
    }

    uint8_t candidates[NB11_IDENTITY_COUNT];
    unsigned candidate_count = 0;
    for (unsigned i = 0; i < NB11_IDENTITY_COUNT; ++i) {
        if (nb11_identity_pool[i].group_index == group_index) {
            candidates[candidate_count++] = (uint8_t)i;
        }
    }
    if (candidate_count == 0) {
        nvs_close(nvs);
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t record_index = candidates[uniform_index(candidate_count)];
    next.hostname_index = record_index;
#endif
    err = nvs_set_blob(nvs, "last_ident", &next, sizeof(next));
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    if (err != ESP_OK) return err;

    memcpy(out->mac, next.mac, sizeof(out->mac));
    out->group_index = next.group_index;
#if defined(NB11_DIAG_FIXED_MAC_AB)
    strlcpy(out->hostname, next.hostname_index ? "NB11-Probe-B" : "NB11-Probe-A",
            sizeof(out->hostname));
#else
    strlcpy(out->hostname, nb11_identity_pool[record_index].hostname, sizeof(out->hostname));
#endif
    return ESP_OK;
}
