// SPDX-License-Identifier: Apache-2.0
#include "esp_wifi_remote.h"
#include "esp_log.h"
#include "sifli_board.h"
#include <string.h>
ESP_EVENT_DEFINE_BASE(WIFI_EVENT);
#if CONFIG_SIFLI_WIFI_MODULE_AIC8800D40N
#include <rtthread.h>
#include <wlan_mgnt.h>
#include "wlan_control.h"
#include "sta_select.h"
#include "sta_status.h"
extern struct netif *sf_sta_netif(void);
extern void sf_netif_update(struct netif *, bool);
static rt_device_t radio;
static wifi_config_t config;
static wifi_ap_record_t associated;
static struct sta_retry retry;
static rt_tick_t failed_at;
static wifi_mode_t mode;
static bool active, claimed, linked, joining, scan_done;
static unsigned busy;
static wifi_ap_record_t *list;
static uint16_t count;

static wifi_auth_mode_t auth(int bits)
{
    if (bits == (int)SECURITY_UNKNOWN)
        return WIFI_AUTH_UNKNOWN;
    if (bits == SECURITY_OPEN)
        return WIFI_AUTH_OPEN;
    if (bits & WEP_ENABLED)
        return WIFI_AUTH_WEP;
    if (bits & 0x800000)
        return bits & WPA2_SECURITY ? WIFI_AUTH_WPA2_WPA3_PSK : WIFI_AUTH_WPA3_PSK;
    if (bits & WPA2_SECURITY)
        return bits & WPA_SECURITY ? WIFI_AUTH_WPA_WPA2_PSK : WIFI_AUTH_WPA2_PSK;
    if (bits & WPA_SECURITY)
        return WIFI_AUTH_WPA_PSK;
    return WIFI_AUTH_UNKNOWN;
}
static void record(wifi_ap_record_t *ap, const struct rt_wlan_info *raw)
{
    *ap = (wifi_ap_record_t){.primary = raw->channel, .rssi = raw->rssi, .authmode = auth(raw->security)};
    memcpy(ap->ssid, raw->ssid.val, raw->ssid.len > 32 ? 32 : raw->ssid.len);
    memcpy(ap->bssid, raw->bssid, 6);
    ap->pairwise_cipher = raw->security & AES_ENABLED    ? WIFI_CIPHER_TYPE_CCMP
                          : raw->security & TKIP_ENABLED ? WIFI_CIPHER_TYPE_TKIP
                                                         : WIFI_CIPHER_TYPE_NONE;
    ap->group_cipher = ap->pairwise_cipher;
}
static void lost(uint8_t reason)
{
    linked = false;
    wifi_event_sta_disconnected_t ev = {.reason = reason, .ssid_len = strnlen((char *)config.sta.ssid, 32)};
    memcpy(ev.ssid, config.sta.ssid, ev.ssid_len);
    sf_netif_update(NULL, false);
    esp_event_post(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &ev, sizeof ev, 0);
}
static void change(int event, struct rt_wlan_buff *buf, void *unused)
{
    if (!active)
        return;
    if (event == RT_WLAN_EVT_SCAN_DONE) {
        __atomic_store_n(&scan_done, true, __ATOMIC_RELEASE);
    } else if (event == RT_WLAN_EVT_STA_CONNECTED) {
        struct rt_wlan_info raw;
        if (rt_wlan_get_info(&raw))
            return;
        wifi_ap_record_t ap;
        record(&ap, &raw);
        if (raw.security == SECURITY_UNKNOWN) {
            // RT-WLAN caches the input of connect_adv. An SSID-only request
            // contains neither the actual BSSID nor the negotiated security.
            char status[512];
            int channel = wlan_sta_status(status, sizeof status);
            if (!sta_parse_status(status, channel, &ap) || !rt_wlan_is_connected()) {
                ESP_LOGW("wifi", "Could not verify STA association");
                return;
            }
        }
        wifi_event_sta_connected_t ev = {
            .channel = ap.primary, .authmode = ap.authmode, .ssid_len = raw.ssid.len > 32 ? 32 : raw.ssid.len};
        memcpy(ev.ssid, ap.ssid, ev.ssid_len);
        memcpy(ev.bssid, ap.bssid, sizeof ev.bssid);
        associated = ap;
        linked = true;
        esp_event_post(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &ev, sizeof ev, 0);
        sf_netif_update(sf_sta_netif(), rt_wlan_is_ready());
    } else if (event == RT_WLAN_EVT_READY && linked)
        sf_netif_update(sf_sta_netif(), true);
    else if (event == RT_WLAN_EVT_STA_DISCONNECTED && linked) {
        // A failed synchronous join may publish CONNECT followed immediately
        // by DISCONNECT. Defer its retry notification until the worker is idle.
        if (joining)
            linked = false;
        else
            lost(WIFI_REASON_ASSOC_LEAVE);
    }
}
static const int events[] = {
    RT_WLAN_EVT_STA_CONNECTED, RT_WLAN_EVT_READY, RT_WLAN_EVT_STA_DISCONNECTED, RT_WLAN_EVT_SCAN_DONE};
esp_err_t esp_wifi_remote_init(const wifi_init_config_t *cfg)
{
    if (!cfg || cfg->magic != 0x1f2f3f4f)
        return ESP_ERR_INVALID_ARG;
    if (!sifli_wifi_slot()) {
        ESP_LOGE("wifi", "Missing AIC8800D40-N SDIO1 wiring. Import sifli_board via EXTRA_COMPONENT_DIRS");
        return ESP_ERR_INVALID_STATE;
    }
    if (radio)
        return ESP_ERR_INVALID_STATE;
    rt_device_t dev = rt_device_find(RT_WLAN_DEVICE_STA_NAME);
    if (!dev)
        return ESP_ERR_NOT_FOUND;
    for (unsigned i = 0; i < sizeof events / sizeof *events; i++) {
        if (rt_wlan_register_event_handler(events[i], change, NULL)) {
            while (i)
                rt_wlan_unregister_event_handler(events[--i]);
            return ESP_FAIL;
        }
    }
    rt_wlan_config_autoreconnect(RT_FALSE);
    radio = dev;
    mode = WIFI_MODE_STA;
    return ESP_OK;
}
esp_err_t esp_wifi_remote_clear_ap_list(void)
{
    free(list);
    list = NULL;
    count = 0;
    return ESP_OK;
}
esp_err_t esp_wifi_remote_deinit(void)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    if (active || busy || claimed)
        return ESP_ERR_INVALID_STATE;
    for (unsigned i = 0; i < sizeof events / sizeof *events; i++)
        rt_wlan_unregister_event_handler(events[i]);
    esp_wifi_remote_clear_ap_list();
    memset(&config, 0, sizeof config);
    retry = (struct sta_retry){0};
    radio = NULL;
    return ESP_OK;
}
esp_err_t esp_wifi_remote_set_mode(wifi_mode_t m)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    if (m != WIFI_MODE_STA)
        return ESP_ERR_NOT_SUPPORTED;
    mode = m;
    return ESP_OK;
}
esp_err_t esp_wifi_remote_get_mode(wifi_mode_t *out)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    if (!out)
        return ESP_ERR_INVALID_ARG;
    *out = mode;
    return ESP_OK;
}
esp_err_t esp_wifi_remote_set_storage(wifi_storage_t s)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    return s == WIFI_STORAGE_RAM ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_wifi_remote_set_ps(wifi_ps_type_t p)
{
    if (!active)
        return ESP_ERR_WIFI_NOT_STARTED;
    if (p != WIFI_PS_NONE && p != WIFI_PS_MIN_MODEM)
        return ESP_ERR_NOT_SUPPORTED;
    return rt_wlan_set_powersave(p != WIFI_PS_NONE) ? ESP_FAIL : ESP_OK;
}
esp_err_t esp_wifi_remote_set_config(wifi_interface_t i, wifi_config_t *cfg)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    if (!cfg || i != WIFI_IF_STA)
        return ESP_ERR_INVALID_ARG;
    if (busy || linked)
        return ESP_ERR_INVALID_STATE;
    if (cfg->sta.channel > 196)
        return ESP_ERR_INVALID_ARG;
    config = *cfg;
    retry = (struct sta_retry){0};
    return ESP_OK;
}
esp_err_t esp_wifi_remote_get_config(wifi_interface_t i, wifi_config_t *cfg)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    if (!cfg || i != WIFI_IF_STA)
        return ESP_ERR_INVALID_ARG;
    *cfg = config;
    return ESP_OK;
}
esp_err_t sf_wifi_sta_mac(uint8_t *mac) { return esp_wifi_remote_get_mac(WIFI_IF_STA, mac); }
esp_err_t esp_wifi_remote_get_mac(wifi_interface_t i, uint8_t *mac)
{
    if (!active)
        return ESP_ERR_WIFI_NOT_STARTED;
    if (!mac || i != WIFI_IF_STA)
        return ESP_ERR_INVALID_ARG;
    return rt_wlan_get_mac(mac) ? ESP_FAIL : ESP_OK;
}
static esp_err_t close_radio(void)
{
    rt_bool_t allow = false;
    if (rt_device_control(radio, WLAN_CTRL_ALLOW_POWER, &allow) ||
        rt_wlan_set_mode(RT_WLAN_DEVICE_STA_NAME, RT_WLAN_NONE) ||
        rt_device_control(radio, WLAN_CTRL_PREPARE_DEEP, NULL))
        return ESP_FAIL;
    sifli_pins_release(sifli_board()->wifi->pins);
    claimed = false;
    return ESP_OK;
}
esp_err_t esp_wifi_remote_start(void)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    if (claimed || sifli_pins_claim(sifli_board()->wifi->pins))
        return ESP_ERR_INVALID_STATE;
    claimed = true;
    rt_bool_t allow = true, off = false;
    if (rt_device_control(radio, WLAN_CTRL_ALLOW_POWER, &allow) || rt_device_control(radio, WLAN_CTRL_POWER_ON, &off) ||
        rt_wlan_set_mode(RT_WLAN_DEVICE_STA_NAME, RT_WLAN_STATION) || !sf_sta_netif()) {
        close_radio();
        return ESP_FAIL;
    }
    active = true;
    esp_err_t rc = esp_event_post(WIFI_EVENT, WIFI_EVENT_STA_START, NULL, 0, 100);
    if (rc) {
        active = false;
        close_radio();
    }
    return rc;
}
esp_err_t esp_wifi_remote_stop(void)
{
    if (!claimed)
        return ESP_ERR_WIFI_NOT_STARTED;
    if (busy)
        return ESP_ERR_INVALID_STATE;
    active = false;
    if (close_radio())
        return ESP_FAIL;
    linked = false;
    sf_netif_update(NULL, false);
    esp_wifi_remote_clear_ap_list();
    return esp_event_post(WIFI_EVENT, WIFI_EVENT_STA_STOP, NULL, 0, 100);
}
static struct rt_wlan_scan_result *fresh_scan(struct rt_wlan_info *filter)
{
    // RT-WLAN can return its cache on a completion allocation failure or
    // timeout. Require a fresh SCAN_DONE, as in the EPD WLAN service.
    rt_wlan_scan_result_clean();
    __atomic_store_n(&scan_done, false, __ATOMIC_RELEASE);
    struct rt_wlan_scan_result *r = rt_wlan_scan_with_info(filter);
    if (!r || !__atomic_load_n(&scan_done, __ATOMIC_ACQUIRE)) {
        rt_wlan_scan_result_clean();
        return NULL;
    }
    return r;
}
static esp_err_t scan(const wifi_scan_config_t *cfg)
{
    esp_wifi_remote_clear_ap_list();
    struct rt_wlan_scan_result *r = fresh_scan(NULL);
    if (!r)
        return ESP_FAIL;
    esp_err_t result = ESP_OK;
    if (r->num > 0 && !(list = calloc(r->num, sizeof *list)))
        result = ESP_ERR_NO_MEM;
    for (int i = 0; i < r->num && result == ESP_OK; i++) {
        wifi_ap_record_t ap;
        record(&ap, &r->info[i]);
        if (cfg && ((cfg->channel && cfg->channel != ap.primary) ||
                    (cfg->ssid && strncmp((char *)cfg->ssid, (char *)ap.ssid, 32)) ||
                    (cfg->bssid && memcmp(cfg->bssid, ap.bssid, 6)) ||
                    (cfg->channel_bitmap.ghz_2_channels &&
                     (ap.primary > 14 || !(cfg->channel_bitmap.ghz_2_channels & (1u << ap.primary))))))
            continue;
        list[count++] = ap;
    }
    rt_wlan_scan_result_clean();
    return result;
}
static esp_err_t select_ap(struct rt_wlan_info *selected)
{
    struct rt_wlan_info filter = {.channel = -1};
    filter.ssid.len = strnlen((char *)config.sta.ssid, sizeof config.sta.ssid);
    memcpy(filter.ssid.val, config.sta.ssid, filter.ssid.len);
    if (sta_join_by_ssid(&config.sta)) {
        selected->ssid = filter.ssid;
        selected->security = SECURITY_UNKNOWN;
        return ESP_OK;
    }

    if (retry.count && (rt_tick_t)(rt_tick_get() - failed_at) >= 60 * RT_TICK_PER_SECOND)
        retry = (struct sta_retry){0};
    struct rt_wlan_scan_result *r = fresh_scan(&filter);
    if (!r)
        return ESP_FAIL;
    int best = -1;
    for (int i = 0; i < r->num; i++) {
        struct rt_wlan_info *ap = &r->info[i];
        if (ap->ssid.len != filter.ssid.len || memcmp(ap->ssid.val, filter.ssid.val, ap->ssid.len))
            continue;
        int rank = sta_preference(&config.sta, &retry, ap->bssid, ap->channel, ap->rssi, auth(ap->security));
        if (rank >= 0 && (rank > best || (rank == best && ap->rssi > selected->rssi))) {
            best = rank;
            *selected = *ap;
        }
    }
    rt_wlan_scan_result_clean();
    return best >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static void work(void *arg)
{
    bool join = arg != NULL;
    esp_err_t result = ESP_FAIL;
    if (join) {
        struct rt_wlan_info selected = {0};
        esp_err_t selection = select_ap(&selected);
        char pass[65] = {0};
        memcpy(pass, config.sta.password, 64);
        joining = true;
        if (selection == ESP_OK && rt_wlan_connect_adv(&selected, pass[0] ? pass : NULL) == RT_EOK) {
            if (linked)
                result = ESP_OK;
            else if (rt_wlan_is_connected())
                rt_wlan_disconnect();
        }
        rt_enter_critical();
        joining = false;
        if (!linked)
            result = ESP_FAIL;
        if (result == ESP_OK)
            retry = (struct sta_retry){0};
        else if (selection == ESP_OK && selected.security != SECURITY_UNKNOWN) {
            sta_failed(&retry, selected.bssid, auth(selected.security));
            failed_at = rt_tick_get();
        }
        __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
        rt_exit_critical();
        // The AIC synchronous join code also covers timeouts and mode errors.
        // An authentication failure cannot be inferred from it.
        if (result)
            lost(selection == ESP_ERR_NOT_FOUND ? WIFI_REASON_NO_AP_FOUND : WIFI_REASON_CONNECTION_FAIL);
    } else {
        result = scan(NULL);
        wifi_event_sta_scan_done_t done = {.number = count, .status = result != ESP_OK};
        __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
        esp_event_post(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &done, sizeof done, 100);
    }
}
static esp_err_t submit(bool join)
{
    if (!active)
        return ESP_ERR_WIFI_NOT_STARTED;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE))
        return ESP_ERR_INVALID_STATE;
    rt_thread_t t = rt_thread_create("idf_wifi", work, join ? (void *)1 : NULL, 8192, 19, 10);
    if (!t || rt_thread_startup(t)) {
        if (t)
            rt_thread_delete(t);
        busy = 0;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
esp_err_t esp_wifi_remote_scan_start(const wifi_scan_config_t *c, bool block)
{
    if (!block)
        return c ? ESP_ERR_NOT_SUPPORTED : submit(false);
    if (!active)
        return ESP_ERR_WIFI_NOT_STARTED;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE))
        return ESP_ERR_INVALID_STATE;
    esp_err_t rc = scan(c);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    return rc;
}
esp_err_t esp_wifi_remote_scan_get_ap_num(uint16_t *n)
{
    if (!n)
        return ESP_ERR_INVALID_ARG;
    if (!active || busy)
        return ESP_ERR_INVALID_STATE;
    *n = count;
    return ESP_OK;
}
esp_err_t esp_wifi_remote_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *p)
{
    if (!p || !n || !*n)
        return ESP_ERR_INVALID_ARG;
    if (!active || busy)
        return ESP_ERR_INVALID_STATE;
    if (*n > count)
        *n = count;
    if (*n)
        memcpy(p, list, *n * sizeof *p);
    return esp_wifi_remote_clear_ap_list();
}
esp_err_t esp_wifi_remote_connect(void)
{
    if (!radio)
        return ESP_ERR_WIFI_NOT_INIT;
    if (!config.sta.ssid[0])
        return ESP_ERR_INVALID_ARG;
    if (linked)
        return ESP_ERR_INVALID_STATE;
    return submit(true);
}
esp_err_t esp_wifi_remote_disconnect(void)
{
    if (!active || busy)
        return ESP_ERR_INVALID_STATE;
    return rt_wlan_disconnect() ? ESP_FAIL : ESP_OK;
}
esp_err_t esp_wifi_remote_sta_get_rssi(int *rssi)
{
    if (!rssi)
        return ESP_ERR_INVALID_ARG;
    if (!linked)
        return ESP_ERR_WIFI_NOT_CONNECT;
    *rssi = rt_wlan_get_rssi();
    return ESP_OK;
}
esp_err_t esp_wifi_remote_sta_get_ap_info(wifi_ap_record_t *ap)
{
    if (!ap)
        return ESP_ERR_INVALID_ARG;
    if (!linked)
        return ESP_ERR_WIFI_NOT_CONNECT;
    *ap = associated;
    ap->rssi = rt_wlan_get_rssi();
    return ESP_OK;
}
#else
esp_err_t esp_wifi_remote_init(const wifi_init_config_t *cfg) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_deinit(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_start(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_stop(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_set_mode(wifi_mode_t mode) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_get_mode(wifi_mode_t *mode) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_set_storage(wifi_storage_t storage) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_set_ps(wifi_ps_type_t ps) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_set_config(wifi_interface_t itf, wifi_config_t *cfg) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_get_config(wifi_interface_t itf, wifi_config_t *cfg) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_get_mac(wifi_interface_t itf, uint8_t *mac) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_sta_get_ap_info(wifi_ap_record_t *ap) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_sta_get_rssi(int *rssi) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_scan_start(const wifi_scan_config_t *cfg, bool block) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_scan_get_ap_num(uint16_t *n) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *records) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_clear_ap_list(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_connect(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_wifi_remote_disconnect(void) { return ESP_ERR_NOT_SUPPORTED; }
#endif
