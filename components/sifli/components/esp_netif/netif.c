// SPDX-License-Identifier: Apache-2.0
#include "esp_netif.h"
#include <lwip/netifapi.h>
#include <lwip/dhcp.h>
#include <lwip/dns.h>
#include <lwip/tcpip.h>
#include <string.h>
ESP_EVENT_DEFINE_BASE(IP_EVENT);
struct sf_netif {
    struct netif *link;
    bool active, fixed;
    esp_netif_ip_info_t config;
    uint32_t last;
};
static struct sf_netif sta;
static bool ready;
esp_err_t esp_netif_init(void)
{
    // The SDK starts tcpip_thread before app_main.
    ready = true;
    return ESP_OK;
}
esp_err_t esp_netif_deinit(void)
{
    if (sta.active)
        return ESP_ERR_INVALID_STATE;
    ready = false;
    return ESP_OK;
}
esp_netif_t *esp_netif_create_default_wifi_sta(void)
{
    if (!ready || sta.active)
        return NULL;
    sta = (struct sf_netif){.active = true};
    return &sta;
}
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key)
{
    return sta.active && key && !strcmp(key, "WIFI_STA_DEF") ? &sta : NULL;
}
void esp_netif_destroy(esp_netif_t *n)
{
    if (n == &sta)
        sta = (struct sf_netif){0};
}
void esp_netif_destroy_default_wifi(void *n) { esp_netif_destroy(n); }
esp_err_t esp_netif_get_ip_info(esp_netif_t *n, esp_netif_ip_info_t *ip)
{
    if (!ip || !n || !n->active)
        return ESP_ERR_INVALID_ARG;
    LOCK_TCPIP_CORE();
    struct netif *link = n->link;
    if (!link) {
        *ip = n->config;
        UNLOCK_TCPIP_CORE();
        return ESP_OK;
    }
    ip->ip.addr = netif_ip4_addr(link)->addr;
    ip->netmask.addr = netif_ip4_netmask(link)->addr;
    ip->gw.addr = netif_ip4_gw(link)->addr;
    UNLOCK_TCPIP_CORE();
    return ESP_OK;
}
esp_err_t esp_netif_set_ip_info(esp_netif_t *n, const esp_netif_ip_info_t *ip)
{
    if (!ip || !n || !n->active)
        return ESP_ERR_INVALID_ARG;
    if (!n->fixed)
        return ESP_ERR_INVALID_STATE;
    n->config = *ip;
    ip4_addr_t a = {ip->ip.addr}, m = {ip->netmask.addr}, g = {ip->gw.addr};
    return !n->link || netifapi_netif_set_addr(n->link, &a, &m, &g) == ERR_OK ? ESP_OK : ESP_FAIL;
}
esp_err_t esp_netif_dhcpc_stop(esp_netif_t *n)
{
    if (!n || !n->active)
        return ESP_ERR_INVALID_ARG;
    if (n->link && netifapi_dhcp_stop(n->link) != ERR_OK)
        return ESP_FAIL;
    n->fixed = true;
    return ESP_OK;
}
esp_err_t esp_netif_dhcpc_start(esp_netif_t *n)
{
    if (!n || !n->active)
        return ESP_ERR_INVALID_ARG;
    if (!n->fixed)
        return ESP_OK;
    n->fixed = false;
    if (n->link && netifapi_dhcp_start(n->link) != ERR_OK) {
        n->fixed = true;
        return ESP_FAIL;
    }
    n->config = (esp_netif_ip_info_t){0};
    return ESP_OK;
}

// The SDK starts DHCP from a WLAN work item after association. Respect a
// static address even when that work runs after the CONNECTED callback.
extern err_t __real_dhcp_start(struct netif *);
err_t __wrap_dhcp_start(struct netif *link)
{
    if (sta.active && sta.fixed && sta.link == link) {
        ip4_addr_t a = {sta.config.ip.addr}, m = {sta.config.netmask.addr}, g = {sta.config.gw.addr};
        return netifapi_netif_set_addr(link, &a, &m, &g);
    }
    return __real_dhcp_start(link);
}
esp_err_t esp_netif_get_dns_info(esp_netif_t *n, esp_netif_dns_type_t id, esp_netif_dns_info_t *out)
{
    if (!n || !n->active || !out || (unsigned)id >= DNS_MAX_SERVERS)
        return ESP_ERR_INVALID_ARG;
    LOCK_TCPIP_CORE();
    out->ip.u_addr.ip4.addr = ip_2_ip4(dns_getserver(id))->addr;
    out->ip.type = ESP_IPADDR_TYPE_V4;
    UNLOCK_TCPIP_CORE();
    return ESP_OK;
}
esp_err_t esp_netif_set_dns_info(esp_netif_t *n, esp_netif_dns_type_t id, const esp_netif_dns_info_t *in)
{
    if (!n || !n->active || !in || in->ip.type != ESP_IPADDR_TYPE_V4 || (unsigned)id >= DNS_MAX_SERVERS)
        return ESP_ERR_INVALID_ARG;
    ip_addr_t addr;
    ip_addr_set_ip4_u32(&addr, in->ip.u_addr.ip4.addr);
    LOCK_TCPIP_CORE();
    dns_setserver(id, &addr);
    UNLOCK_TCPIP_CORE();
    return ESP_OK;
}
void sf_netif_update(struct netif *link, bool got_ip)
{
    if (!sta.active)
        return;
    sta.link = link;
    if (!link) {
        if (sta.last)
            esp_event_post(IP_EVENT, IP_EVENT_STA_LOST_IP, NULL, 0, 0);
        sta.last = 0;
        return;
    }
    if (sta.fixed && !got_ip) {
        if (esp_netif_dhcpc_stop(&sta) || esp_netif_set_ip_info(&sta, &sta.config))
            return;
        // RT_WLAN_EVT_READY follows once the interface is up and has an address.
    }
    if (got_ip) {
        ip_event_got_ip_t ev = {.esp_netif = &sta};
        if (esp_netif_get_ip_info(&sta, &ev.ip_info) || !ev.ip_info.ip.addr || ev.ip_info.ip.addr == sta.last)
            return;
        ev.ip_changed = true;
        if (!esp_event_post(IP_EVENT, IP_EVENT_STA_GOT_IP, &ev, sizeof ev, 0))
            sta.last = ev.ip_info.ip.addr;
    }
}
