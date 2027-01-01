#include "station.h"

#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_netif_net_stack.h"
#include "esp_wifi.h"
#include "lwip/dns.h"
#include "lwip/netif.h"
#include "lwip_default_hooks.h"

#if !defined(CONFIG_LWIP_IPV6_AUTOCONFIG) || !defined(CONFIG_LWIP_HOOK_ND6_GET_GW_CUSTOM)
#error "Enable SLAAC and the custom ND6 gateway hook"
#endif
_Static_assert(LWIP_IPV6_NUM_ADDRESSES >= 2 && LWIP_IPV6_NUM_ADDRESSES <= ARM_V6_MAX,
               "Address list must cover every IPv6 slot, including link-local");

static esp_netif_t *sta;
static esp_netif_ip_info_t fixed4;
static esp_netif_dns_info_t dns4;
static ip6_addr_t fixed6, gateway6;

// lwIP checks link-local, static /64 and on-link prefixes before consulting
// this hook. A null result leaves the router-advertisement route in effect.
const ip6_addr_t *lwip_hook_nd6_get_gw(struct netif *netif, const ip6_addr_t *dest)
{
    if (!sta || !dest || ip6_addr_isany_val(gateway6) ||
        ip6_addr_isany(dest) || ip6_addr_ismulticast(dest) ||
        netif != esp_netif_get_netif_impl(sta)) {
        return NULL;
    }
    return &gateway6;
}

// All raw netif/ND6 access, including zone assignment, runs in TCP/IP context.
// ESP-NETIF clears IPv6 slots on disassociation. Restore them after each join,
// independently of DHCPv4, so an IPv6-only LAN also works.
static esp_err_t configure_ipv6(void *arg)
{
    (void)arg;
    struct netif *n = esp_netif_get_netif_impl(sta);
    if (!n || !netif_is_up(n) || !netif_is_link_up(n)) return ESP_ERR_INVALID_STATE;

    bool automatic = ip6_addr_isany_val(fixed6);
    netif_set_ip6_autoconfig_enabled(n, automatic);
    ip6_addr_assign_zone(&gateway6, IP6_UNICAST, n);
    if (ip6_addr_isinvalid(netif_ip6_addr_state(n, 0))) {
        netif_create_ip6_linklocal_address(n, 1);
    }
    if (automatic) return ESP_OK;

    // Keep the lwIP tentative state until duplicate-address detection completes.
    // The ESP-NETIF add-address convenience API forces the state to preferred.
    s8_t slot = -1;
    if (netif_add_ip6_address(n, &fixed6, &slot) != ERR_OK || slot < 1) {
        return ESP_FAIL;
    }
    netif_ip6_addr_set_valid_life(n, slot, IP6_ADDR_LIFE_STATIC);
    netif_ip6_addr_set_pref_life(n, slot, IP6_ADDR_LIFE_STATIC);
    return ESP_OK;
}

static void connected(void *ctx, esp_event_base_t base, int32_t id, void *data)
{
    (void)ctx; (void)base; (void)id; (void)data;
    esp_err_t err = esp_netif_tcpip_exec(configure_ipv6, NULL);
    if (err != ESP_OK) printf("IPv6 setup failed: %s\n", esp_err_to_name(err));
}

// A full STA stop can reset DHCP state and the cached static IP in ESP-NETIF.
// Apply the profile on *each* STA start, after the default driver creates the
// lwIP netif and before the connected handler decides whether to start DHCP.
static void start_static_ipv4(void *ctx, esp_event_base_t base, int32_t id, void *data)
{
    (void)ctx; (void)base; (void)id; (void)data;
    esp_err_t err = esp_netif_dhcpc_stop(sta);
    if (err == ESP_OK || err == ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        err = esp_netif_set_ip_info(sta, &fixed4);
    }
    // Setting the IP clears DNS, so set the explicit resolver last.
    if (err == ESP_OK && dns4.ip.u_addr.ip4.addr) {
        err = esp_netif_set_dns_info(sta, ESP_NETIF_DNS_MAIN, &dns4);
    }
    if (err != ESP_OK) printf("Static IPv4 setup failed: %s\n", esp_err_to_name(err));
}

esp_err_t station_init(esp_netif_t *netif, const arm_profile_t *profile)
{
    if (!netif || !profile) return ESP_ERR_INVALID_ARG;
    if (sta) return ESP_ERR_INVALID_STATE;
    if ((profile->ip6[0] && !ip6addr_aton(profile->ip6, &fixed6)) ||
        (profile->gateway6[0] && !ip6addr_aton(profile->gateway6, &gateway6))) {
        return ESP_ERR_INVALID_ARG;
    }
    // The default STA already starts DHCPv4 automatically on every join.
    if (profile->ip4[0]) {
        dns4.ip.type = ESP_IPADDR_TYPE_V4;
        if (esp_netif_str_to_ip4(profile->ip4, &fixed4.ip) != ESP_OK ||
            esp_netif_str_to_ip4(profile->mask4, &fixed4.netmask) != ESP_OK ||
            (profile->gateway4[0] && esp_netif_str_to_ip4(profile->gateway4, &fixed4.gw) != ESP_OK) ||
            (profile->dns4[0] && esp_netif_str_to_ip4(profile->dns4, &dns4.ip.u_addr.ip4) != ESP_OK)) {
            return ESP_ERR_INVALID_ARG;
        }
        esp_err_t err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_START, start_static_ipv4, NULL);
        if (err != ESP_OK) return err;
    }
    sta = netif;
    return esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, connected, NULL);
}

typedef struct {
    ip4_addr_t ip, mask, gw, dns;
    ip6_addr_t addr[ARM_V6_MAX];
    size_t count;
    bool captured, duplicate;
} snapshot_t;

static esp_err_t read_addresses(void *ctx)
{
    snapshot_t *s = ctx;
    s->captured = true;
    struct netif *n = esp_netif_get_netif_impl(sta);
    if (!n || !netif_is_up(n) || !netif_is_link_up(n)) return ESP_OK;
    // Reading the live interface excludes cached leases kept by ESP-NETIF.
    if (!ip4_addr_isany_val(*netif_ip4_addr(n))) {
        s->ip = *netif_ip4_addr(n);
        s->mask = *netif_ip4_netmask(n);
        s->gw = *netif_ip4_gw(n);
        const ip_addr_t *dns = dns_getserver(ESP_NETIF_DNS_MAIN);
        if (dns && IP_IS_V4(dns)) s->dns = *ip_2_ip4(dns);
    }
    for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
        u8_t state = netif_ip6_addr_state(n, i);
        if (ip6_addr_isduplicated(state)) s->duplicate = true;
        // Deprecated SLAAC addresses remain valid during their grace period.
        // Keep them visible and in the certificate until the stack expires them.
        if (!ip6_addr_isvalid(state)) continue;
        const ip6_addr_t *addr = netif_ip6_addr(n, i);
        if (!ip6_addr_isany_val(*addr)) s->addr[s->count++] = *addr;
    }
    return ESP_OK;
}

// RFC 5952: abbreviate the longest sequence of at least two zero words,
// using the first if tied. No zone in the URL host or certificate SAN.
static void format_ipv6(const ip6_addr_t *addr, char *dst)
{
    const uint8_t *p = (const uint8_t *)addr->addr;
    uint16_t words[8];
    int best = -1, length = 1, run = 0;
    for (int i = 0; i < 8; ++i) {
        words[i] = (p[2*i] << 8) | p[2*i+1];
        run = words[i] == 0 ? run + 1 : 0;
        if (run > length) {
            best = i + 1 - run;
            length = run;
        }
    }
    for (int i = 0; i < 8;) {
        if (i == best) {
            *dst++ = ':';
            *dst++ = ':';
            i += length;
        } else {
            if (i && (best < 0 || i != best + length)) *dst++ = ':';
            dst += snprintf(dst, 5, "%x", (unsigned)words[i++]);
        }
    }
    *dst = 0; // At most 8 groups of 4 digits plus 7 separators.
}

bool station_snapshot(arm_addrs_t *out)
{
    static bool warned;
    snapshot_t s = {0};
    // A failed TCP/IP callback is not evidence of a link loss. Leave the
    // previous service and address set alone until a real snapshot arrives.
    if (!out || !sta || esp_netif_tcpip_exec(read_addresses, &s) != ESP_OK || !s.captured) return false;
    memset(out->ip4, 0, sizeof(out->ip4));
    memset(out->mask4, 0, sizeof(out->mask4));
    memset(out->gateway4, 0, sizeof(out->gateway4));
    memset(out->dns4, 0, sizeof(out->dns4));
    memset(out->ip6, 0, sizeof(out->ip6));
    out->n6 = 0;
    if (s.duplicate && !warned) printf("IPv6 address conflict; duplicate excluded\n");
    warned = s.duplicate;
    if (s.ip.addr) {
        ip4addr_ntoa_r(&s.ip, out->ip4, sizeof(out->ip4));
        ip4addr_ntoa_r(&s.mask, out->mask4, sizeof(out->mask4));
        if (s.gw.addr) ip4addr_ntoa_r(&s.gw, out->gateway4, sizeof(out->gateway4));
        if (s.dns.addr) ip4addr_ntoa_r(&s.dns, out->dns4, sizeof(out->dns4));
    }
    // Stable order keeps RA arrival order from triggering certificate changes.
    for (size_t i = 0; i < s.count; ++i) {
        char text[sizeof(out->ip6[0])];
        format_ipv6(&s.addr[i], text);
        size_t at = 0;
        while (at < out->n6 && strcmp(out->ip6[at], text) < 0) ++at;
        if (at < out->n6 && !strcmp(out->ip6[at], text)) continue;
        if (at < out->n6) {
            memmove(out->ip6[at + 1], out->ip6[at], (out->n6 - at) * sizeof(text));
        }
        memset(out->ip6[at], 0, sizeof(text));
        strcpy(out->ip6[at], text);
        ++out->n6;
    }
    return true;
}
