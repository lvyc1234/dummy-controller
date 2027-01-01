#pragma once

#include "esp_netif.h"
#include "net_types.h"

// Call once after creating the default Wi-Fi station and before esp_wifi_start().
// profile is already validated. Its string storage is not retained.
esp_err_t station_init(esp_netif_t *netif, const arm_profile_t *profile);

// A disconnected interface returns true with empty addresses. False means
// no snapshot was taken, so retain the previous one and retry next tick.
bool station_snapshot(arm_addrs_t *out);
