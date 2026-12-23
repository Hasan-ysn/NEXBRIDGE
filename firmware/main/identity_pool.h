#ifndef NB11_IDENTITY_POOL_H
#define NB11_IDENTITY_POOL_H

#include <stdint.h>

#define NB11_IDENTITY_COUNT 100
#define NB11_IDENTITY_GROUP_COUNT 10
#define NB11_IDENTITY_HOSTNAME_MAX 32

typedef struct {
    const char *label;  // Label in the owner-supplied source document.
    uint8_t source_oui[3];
} nb11_identity_group_t;

typedef struct {
    uint16_t id;
    uint8_t mac[6];
    char hostname[NB11_IDENTITY_HOSTNAME_MAX + 1];
    uint8_t group_index;
} nb11_identity_t;

extern const nb11_identity_group_t nb11_identity_groups[];
extern const nb11_identity_t nb11_identity_pool[];

#endif
