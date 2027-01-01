#include "discovery.h"
#include <stdio.h>
#include <string.h>
#include "esp_netif_net_stack.h"
#include "lwip/apps/mdns.h"
#include "lwip/apps/mdns_priv.h"

#if !LWIP_MDNS_RESPONDER || !LWIP_IPV4 || !LWIP_IPV6 || !CONFIG_LWIP_NUM_NETIF_CLIENT_DATA
#error "Enable dual-stack lwIP, the mDNS responder and a dedicated netif client slot"
#endif

// Accessed only in TCP/IP context, including callbacks during re-probing.
static struct netif *active;
static char id_txt[sizeof("id=") + 12];
static char host_txt[sizeof("host=.local") + MDNS_LABEL_MAXLEN];
static unsigned instance_number;

static void txt(struct mdns_service *service, void *userdata)
{
    (void)userdata;
    mdns_resp_add_service_txtitem(service, "path=/ws", 8);
    mdns_resp_add_service_txtitem(service, "v=3", 3);
    mdns_resp_add_service_txtitem(service, id_txt, (u8_t)strlen(id_txt));
    mdns_resp_add_service_txtitem(service, host_txt, (u8_t)strlen(host_txt));
}

static void probe_result(struct netif *n, u8_t result, s8_t slot)
{
    if (n != active || result != MDNS_PROBING_CONFLICT) return;
    // lwIP reports service slots starting at 1. Slot 0 means the hostname
    // itself is occupied. Changing that name would invalidate the TLS SAN.
    if (slot == 1 && instance_number < 99) {
        char instance[MDNS_LABEL_MAXLEN + 1];
        snprintf(instance, sizeof(instance), "Dummy ARM %s (%u)", id_txt + 3, ++instance_number);
        if (mdns_resp_rename_service(n, 0, instance) == ERR_OK) return;
    }
    printf("mDNS name conflict for %s, discovery suspended\n", host_txt + 5);
}

typedef struct {
    esp_netif_t *sta;
    const arm_addrs_t *addresses;
} start_args_t;

static esp_err_t start_on_tcpip(void *arg)
{
    const start_args_t *args = arg;
    const arm_addrs_t *a = args->addresses;
    struct netif *n = esp_netif_get_netif_impl(args->sta);
    if (!n || active) return ESP_ERR_INVALID_STATE;
    const char *dot = strchr(a->mdns, '.');
    if (!dot || dot == a->mdns || dot - a->mdns > MDNS_LABEL_MAXLEN ||
        strcmp(dot, ".local") || strlen(a->id) != 12 ||
        strspn(a->id, "0123456789abcdef") != 12) return ESP_ERR_INVALID_ARG;

    if (!get_mdns_pcb()) {
        mdns_resp_init();
        if (!get_mdns_pcb()) return ESP_FAIL;
        mdns_resp_register_name_result_cb(probe_result);
    }
    char label[MDNS_LABEL_MAXLEN + 1] = {0};
    memcpy(label, a->mdns, (size_t)(dot - a->mdns));
    if (mdns_resp_add_netif(n, label) != ERR_OK) return ESP_FAIL;
    snprintf(id_txt, sizeof(id_txt), "id=%s", a->id);
    snprintf(host_txt, sizeof(host_txt), "host=%s", a->mdns);
    char instance[MDNS_LABEL_MAXLEN + 1];
    snprintf(instance, sizeof(instance), "Dummy ARM %s", a->id);
    instance_number = 1;
    if (mdns_resp_add_service(n, instance, "_dummy-arm", DNSSD_PROTO_TCP, 443, txt, NULL) < 0) {
        mdns_resp_remove_netif(n);
        return ESP_FAIL;
    }
    // lwIP announces automatically after the last successful probe.
    active = n;
    return ESP_OK;
}

esp_err_t discovery_start(esp_netif_t *sta, const arm_addrs_t *a)
{
    if (!sta || !a) return ESP_ERR_INVALID_ARG;
    start_args_t args = {.sta = sta, .addresses = a};
    return esp_netif_tcpip_exec(start_on_tcpip, &args);
}

static esp_err_t ready_on_tcpip(void *arg)
{
    (void)arg;
    struct mdns_host *host = active ? netif_mdns_data(active) : NULL;
    return host && host->state >= MDNS_STATE_ANNOUNCING ? ESP_OK : ESP_ERR_INVALID_STATE;
}

bool discovery_ready(void)
{
    return esp_netif_tcpip_exec(ready_on_tcpip, NULL) == ESP_OK;
}

static esp_err_t stop_on_tcpip(void *arg)
{
    (void)arg;
    if (active) {
        mdns_resp_remove_netif(active);
        active = NULL;
    }
    return ESP_OK;
}

void discovery_stop(void)
{
    if (esp_netif_tcpip_exec(stop_on_tcpip, NULL) != ESP_OK) printf("mDNS stop failed\n");
}
