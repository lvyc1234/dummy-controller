#include "net_profile.h"
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include "lwip/inet.h"

#define PROFILE_KEY "net_v3"

static bool zeroes(const uint8_t *p, size_t n)
{
    uint8_t any = 0;
    for (size_t i = 0; i < n; ++i) any |= p[i];
    return any == 0;
}

static bool same_prefix4(const uint8_t a[4], const uint8_t b[4], const uint8_t mask[4])
{
    for (unsigned i = 0; i < 4; ++i) if ((a[i] & mask[i]) != (b[i] & mask[i])) return false;
    return true;
}

static bool ipv4(const char *s, uint8_t out[4])
{
    // lwIP also accepts octal, hexadecimal and short forms. Do not let a
    // configuration mean something different in a browser or on Android.
    if (!s) return false;
    for (unsigned part = 0; part < 4; ++part) {
        const char *start = s;
        unsigned value = 0;
        while (*s >= '0' && *s <= '9') {
            if (s - start >= 3) return false;
            value = 10 * value + (unsigned)(*s++ - '0');
        }
        if (s == start || value > 255 || (s - start > 1 && *start == '0')) return false;
        out[part] = (uint8_t)value;
        if (part == 3) return *s == '\0';
        if (*s++ != '.') return false;
    }
    return false;
}

static bool ipv4_unicast(const uint8_t ip[4])
{
    return ip[0] != 0 && ip[0] != 127 && ip[0] < 224 &&
           !(ip[0] == 255 && ip[1] == 255 && ip[2] == 255 && ip[3] == 255);
}

static bool ipv6(const char *s, uint8_t out[16])
{
    // Check the complete string before invoking lwIP's permissive parser.
    if (!s || !*s) return false;
    const char *p = s;
    bool compressed = false;
    unsigned groups = 0;
    if (*p == ':') {
        if (p[1] != ':') return false;
        compressed = true;
        p += 2;
    }
    while (*p) {
        const char *start = p;
        while (isxdigit((unsigned char)*p)) ++p;
        if (start == p || p - start > 4 || ++groups > 8) return false;
        if (!*p) break;
        if (*p++ != ':' || !*p) return false;
        if (*p == ':') {
            if (compressed) return false;
            compressed = true;
            ++p;
        }
    }
    if (compressed ? groups >= 8 : groups != 8) return false;
    return inet_pton(AF_INET6, s, out) == 1;
}

static bool ipv6_unicast(const uint8_t ip[16], bool allow_link_local)
{
    static const uint8_t loopback[16] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1};
    if (zeroes(ip, 16) || !memcmp(ip, loopback, sizeof(loopback)) || ip[0] == 0xff ||
        (!allow_link_local && ip[0] == 0xfe && (ip[1] & 0xc0) == 0x80) ||
        (zeroes(ip, 10) && ip[10] == 0xff && ip[11] == 0xff)) return false;
    return (ip[0] & 0xe0) == 0x20 || (ip[0] & 0xfe) == 0xfc ||
           (allow_link_local && ip[0] == 0xfe && (ip[1] & 0xc0) == 0x80);
}

static bool valid_domain(char *s)
{
    size_t len = strlen(s);
    if (!len) return true;
    if (len > 127 || s[len - 1] == '.') return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z') s[i] = (char)(c + ('a' - 'A'));
        else if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-' && c != '.') return false;
    }
    unsigned labels = 0;
    bool local = len > 6 && !strcmp(s + len - 6, ".local");
    const char *p = s;
    while (*p) {
        const char *end = strchr(p, '.');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n < 1 || n > 63 || p[0] == '-' || p[n - 1] == '-') return false;
        ++labels;
        if (!end) break;
        p = end + 1;
    }
    if (strspn(p, "0123456789") == strlen(p)) return false;
    return local ? labels == 2 : labels >= 2;
}

bool net_profile_valid(arm_profile_t *p)
{
    if (!p) return false;
    if (!memchr(p->ip4, 0, sizeof(p->ip4)) || !memchr(p->mask4, 0, sizeof(p->mask4)) ||
        !memchr(p->gateway4, 0, sizeof(p->gateway4)) || !memchr(p->dns4, 0, sizeof(p->dns4)) ||
        !memchr(p->ip6, 0, sizeof(p->ip6)) || !memchr(p->gateway6, 0, sizeof(p->gateway6)) ||
        !memchr(p->domain, 0, sizeof(p->domain))) return false;

    if (p->ip4[0]) {
        uint8_t ip[4], mask[4], gw[4], dns[4];
        if (!ipv4(p->ip4, ip) || !ipv4_unicast(ip) || !ipv4(p->mask4, mask)) return false;
        uint32_t m = ((uint32_t)mask[0] << 24) | ((uint32_t)mask[1] << 16) | ((uint32_t)mask[2] << 8) | mask[3];
        if (m == 0 || m == UINT32_MAX || (m | (m - 1)) != UINT32_MAX) return false;
        uint32_t address = ((uint32_t)ip[0] << 24) | ((uint32_t)ip[1] << 16) | ((uint32_t)ip[2] << 8) | ip[3];
        uint32_t hostmask = ~m;
        if ((address & hostmask) == 0 || (address & hostmask) == hostmask) return false;
        if (p->gateway4[0]) {
            if (!ipv4(p->gateway4, gw) || !ipv4_unicast(gw) ||
                !same_prefix4(ip, gw, mask) || !memcmp(ip, gw, 4)) return false;
            uint32_t g = ((uint32_t)gw[0] << 24) | ((uint32_t)gw[1] << 16) | ((uint32_t)gw[2] << 8) | gw[3];
            if ((g & hostmask) == 0 || (g & hostmask) == hostmask) return false;
        }
        if (p->dns4[0] && (!ipv4(p->dns4, dns) || !ipv4_unicast(dns))) return false;
    } else if (p->mask4[0] || p->gateway4[0] || p->dns4[0]) return false;

    if (p->ip6[0]) {
        uint8_t ip[16], gw[16];
        if (!ipv6(p->ip6, ip) || !ipv6_unicast(ip, false)) return false;
        if (p->gateway6[0]) {
            if (!ipv6(p->gateway6, gw) || !ipv6_unicast(gw, true) || !memcmp(ip, gw, 16)) return false;
            bool ll = gw[0] == 0xfe && (gw[1] & 0xc0) == 0x80;
            if (!ll && memcmp(ip, gw, 8)) return false;
        }
    } else if (p->gateway6[0]) return false;
    return valid_domain(p->domain);
}

void net_profile_defaults(arm_profile_t *p)
{
    if (p) memset(p, 0, sizeof(*p));
}

esp_err_t net_profile_load(nvs_handle_t nvs, arm_profile_t *p)
{
    if (!p) return ESP_ERR_INVALID_ARG;
    memset(p, 0, sizeof(*p));
    size_t n = sizeof(*p);
    esp_err_t e = nvs_get_blob(nvs, PROFILE_KEY, p, &n);
    if (e == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (e != ESP_OK || n != sizeof(*p) || !net_profile_valid(p)) {
        memset(p, 0, sizeof(*p));
        return e == ESP_OK ? ESP_ERR_INVALID_STATE : e;
    }
    return ESP_OK;
}

esp_err_t net_profile_save(nvs_handle_t nvs, const arm_profile_t *p)
{
    arm_profile_t copy;
    if (!p) return ESP_ERR_INVALID_ARG;
    copy = *p;
    if (!net_profile_valid(&copy)) return ESP_ERR_INVALID_ARG;
    esp_err_t e = nvs_set_blob(nvs, PROFILE_KEY, &copy, sizeof(copy));
    if (e == ESP_OK) e = nvs_commit(nvs);
    memset(&copy, 0, sizeof(copy));
    return e;
}

bool net_profile_parse_body(const char *body, size_t len, arm_profile_t *out)
{
    if (!body || !out || !len || len >= 360 || memchr(body, '\r', len) || memchr(body, 0, len)) return false;
    arm_profile_t p = {0};
    const char *start = body;
    const char *end = body + len;
    const size_t caps[] = {sizeof(p.ip4), sizeof(p.mask4), sizeof(p.gateway4), sizeof(p.dns4),
                           sizeof(p.ip6), sizeof(p.gateway6), sizeof(p.domain)};
    char *dest[] = {p.ip4, p.mask4, p.gateway4, p.dns4, p.ip6, p.gateway6, p.domain};
    for (unsigned i = 0; i < 7; ++i) {
        const char *stop = i == 6 ? end : memchr(start, '\n', (size_t)(end - start));
        if (!stop || (size_t)(stop - start) >= caps[i]) return false;
        memcpy(dest[i], start, (size_t)(stop - start));
        start = stop + (i != 6);
    }
    if (start != end || !net_profile_valid(&p)) return false;
    *out = p;
    return true;
}

static bool extra_port(uint16_t port)
{
    return port && port != 80 && port != 443;
}
static bool ports_valid(const arm_ports_t *p)
{
    return p && p->http_on <= 1 && p->https_on <= 1 &&
        extra_port(p->http) && extra_port(p->https) && p->http != p->https;
}
static bool decimal_port(const char *s, size_t n, uint16_t *out)
{
    unsigned value = 0;
    if (!n || n > 5 || s[0] == '0') return false;
    for (size_t i=0; i<n; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        value = value * 10 + (unsigned)(s[i] - '0');
    }
    if (value > 65535) return false;
    *out = (uint16_t)value;
    return true;
}
// LF-delimited flags followed by the two numbers. Preserve numbers while disabled.
bool ports_parse(const char *s, size_t len, arm_ports_t *out)
{
    if (!s || !out || len < 7 || len > 15 || s[1] != '\n' || s[3] != '\n' ||
        (s[0] != '0' && s[0] != '1') || (s[2] != '0' && s[2] != '1')) return false;
    const char *sep = memchr(s+4, '\n', len-4);
    arm_ports_t next = {0,0,(uint8_t)(s[0]-'0'),(uint8_t)(s[2]-'0')};
    if (!sep || !decimal_port(s+4,(size_t)(sep-(s+4)),&next.http) ||
        !decimal_port(sep+1,(size_t)((s+len)-(sep+1)),&next.https) || !ports_valid(&next)) return false;
    *out = next;
    return true;
}
esp_err_t ports_load(nvs_handle_t db, arm_ports_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = PORT_DEFAULTS;
    arm_ports_t stored = {0};
    size_t n = sizeof(stored);
    esp_err_t e = nvs_get_blob(db,"ports_v1",&stored,&n);
    if (e == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (e != ESP_OK || n != sizeof(stored) || !ports_valid(&stored)) {
        out->http_on = out->https_on = 0;
        return ESP_ERR_INVALID_STATE;
    }
    *out = stored;
    return ESP_OK;
}
esp_err_t ports_save(nvs_handle_t db, const arm_ports_t *p)
{
    if (!ports_valid(p)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = nvs_set_blob(db,"ports_v1",p,sizeof(*p));
    return err == ESP_OK ? nvs_commit(db) : err;
}

static bool authority(const char *src, char out[128], uint16_t expected, uint16_t standard)
{
    size_t len = strlen(src);
    if (!expected || !len || len > 190 || strpbrk(src,"@/?#\\ \t\r\n")) return false;
    bool bracket = src[0]=='[';
    const char *host = src + (bracket ? 1 : 0);
    const char *end = strchr(host,bracket ? ']' : ':');
    if (bracket && !end) return false;
    if (!end) end = src+len;
    size_t hn = (size_t)(end-host);
    if (!hn || hn >= 128) return false;
    const char *suffix = end + (bracket ? 1 : 0);
    uint16_t actual = standard;
    if (*suffix && (*suffix != ':' || !decimal_port(suffix+1,strlen(suffix+1),&actual))) return false;
    if (actual != expected) return false;
    memcpy(out,host,hn);
    out[hn] = 0;
    uint8_t bytes[16];
    return !bracket || ipv6(out,bytes);
}

static bool host_matches(const char *host, const arm_addrs_t *a)
{
    if ((a->mdns[0] && !strcasecmp(host, a->mdns)) ||
        (a->factory_mdns[0] && !strcasecmp(host, a->factory_mdns)) ||
        (a->domain[0] && !strcasecmp(host, a->domain))) return true;
    uint8_t ip[16], candidate[16];
    if (ipv4(host, ip) && a->ip4[0] && ipv4(a->ip4, candidate) && !memcmp(ip, candidate, 4)) return true;
    if (ipv6(host, ip)) {
        for (size_t i = 0; i < a->n6 && i < ARM_V6_MAX; ++i)
            if (ipv6(a->ip6[i], candidate) && !memcmp(ip, candidate, 16)) return true;
    }
    return false;
}

bool net_request_origin_valid(httpd_req_t *req, const arm_addrs_t *a, uint16_t port)
{
    char h[192], o[192], host[128], origin_host[128];
    if (!req || !a || httpd_req_get_hdr_value_str(req, "Host", h, sizeof(h)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "Origin", o, sizeof(o)) != ESP_OK ||
        strncmp(o, "https://", 8) || !authority(h, host, port, 443) || !authority(o + 8, origin_host, port, 443)) return false;
    if (strcasecmp(host, origin_host)) {
        uint8_t left[16], right[16];
        if (!ipv6(host, left) || !ipv6(origin_host, right) || memcmp(left, right, 16)) return false;
    }
    return host_matches(host, a);
}

bool net_redirect(const char *src, const arm_addrs_t *a, uint16_t from, uint16_t to, char url[160])
{
    char host[128], suffix[8] = "";
    if (!src || !a || !to || !url || !authority(src,host,from,80) || !host_matches(host,a)) return false;
    if (to != 443) snprintf(suffix,sizeof(suffix),":%u",(unsigned)to);
    int n = snprintf(url,160,strchr(host,':') ? "https://[%s]%s/" : "https://%s%s/",host,suffix);
    return n > 0 && n < 160;
}
