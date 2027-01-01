#pragma once
#include "esp_err.h"
#include "esp_netif.h"
#include "net_types.h"
esp_err_t discovery_start(esp_netif_t *sta, const arm_addrs_t *addresses);
bool discovery_ready(void);
void discovery_stop(void);
