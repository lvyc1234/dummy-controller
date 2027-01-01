#pragma once
#include "esp_err.h"
#include <stddef.h>
typedef struct { const char *host, *origin; } httpd_req_t;
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *, const char *, char *, size_t);
