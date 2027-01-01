#pragma once
#include "net_types.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "nvs.h"

void net_profile_defaults(arm_profile_t *profile);
esp_err_t net_profile_load(nvs_handle_t nvs, arm_profile_t *profile);
esp_err_t net_profile_save(nvs_handle_t nvs, const arm_profile_t *profile);
bool net_profile_valid(arm_profile_t *profile);
bool net_profile_parse_body(const char *body, size_t len, arm_profile_t *out);
bool net_request_origin_valid(httpd_req_t *req, const arm_addrs_t *addresses, uint16_t port);
bool net_redirect(const char *authority, const arm_addrs_t *addresses, uint16_t from, uint16_t to, char url[160]);

typedef struct { uint16_t http, https; uint8_t http_on, https_on; } arm_ports_t;
#define PORT_DEFAULTS ((arm_ports_t){7080,7443,1,1})
bool ports_parse(const char *s, size_t len, arm_ports_t *out);
esp_err_t ports_load(nvs_handle_t nvs, arm_ports_t *out);
esp_err_t ports_save(nvs_handle_t nvs, const arm_ports_t *p);
