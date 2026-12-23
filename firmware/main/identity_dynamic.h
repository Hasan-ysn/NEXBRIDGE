#ifndef NB11_DYNAMIC_IDENTITY_H
#define NB11_DYNAMIC_IDENTITY_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    uint8_t mac[6];
    uint8_t group_index;
    char hostname[33];
} nb11_dynamic_identity_t;

/* Call while Wi-Fi RF is enabled, before disabling STA to set its MAC. */
/* 0xff means All Manufacturers; otherwise the index in nb11_identity_groups. */
#define NB11_IDENTITY_ALL_MANUFACTURERS 0xff

esp_err_t nb11_identity_get_preference(uint8_t *group_index);
esp_err_t nb11_identity_set_preference(uint8_t group_index);
/* Original mode restores the factory STA MAC instead of generating an identity. */
#define NB11_IDENTITY_ORIGINAL_GROUP 0xfe
esp_err_t nb11_identity_get_original_mode(bool *original);
esp_err_t nb11_identity_set_original_mode(bool original);
esp_err_t nb11_identity_get_last(nb11_dynamic_identity_t *out, bool *valid);

/* previous_valid is false when NVS contains no usable earlier identity. */
esp_err_t nb11_identity_generate_and_persist(nb11_dynamic_identity_t *out,
                                              nb11_dynamic_identity_t *previous_out,
                                              bool *previous_valid);

#endif
