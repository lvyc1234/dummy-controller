#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#define ARM_V6_MAX 5
typedef struct {
    char ip4[16], mask4[16], gateway4[16], dns4[16];
    char ip6[46], gateway6[46];
    char domain[128];
} arm_profile_t;
typedef struct {
    char ip4[16], mask4[16], gateway4[16], dns4[16];
    char ip6[ARM_V6_MAX][46];
    size_t n6;
    char mdns[70], factory_mdns[32];
    char domain[128];
    char id[13];
} arm_addrs_t;
