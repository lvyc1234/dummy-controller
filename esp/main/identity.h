#pragma once
#include "net_types.h"
#include "nvs.h"

typedef struct {
    const uint8_t *cert, *key;
    size_t cert_len, key_len;    // PEM lengths include the terminating NUL.
    char fingerprint[65], spki[65];
} arm_identity_t;

// Call after psa_crypto_init() and Wi-Fi start. Pass an empty, unowned output.
// Stop the HTTPS server before freeing an identity it is using.
esp_err_t identity_create(nvs_handle_t settings, const arm_addrs_t *addrs, arm_identity_t *out);
void identity_free(arm_identity_t *out);
