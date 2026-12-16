// SPDX-License-Identifier: Apache-2.0
#include <assert.h>
#include "sta_select.h"
#include "sta_status.h"

static void join_policy(void)
{
    wifi_sta_config_t cfg = {0};
    assert(!sta_join_by_ssid(&cfg));
    memset(cfg.password, 'x', 7);
    assert(!sta_join_by_ssid(&cfg));
    cfg.password[7] = 'x';
    assert(sta_join_by_ssid(&cfg));
    memset(cfg.password, 'x', sizeof cfg.password);
    assert(sta_join_by_ssid(&cfg));
    cfg.bssid_set = true;
    assert(!sta_join_by_ssid(&cfg));
    cfg.bssid_set = false;
    cfg.channel = 11;
    assert(!sta_join_by_ssid(&cfg));
    cfg.channel = 0;
    cfg.threshold.rssi = -65;
    assert(!sta_join_by_ssid(&cfg));
    cfg.threshold.rssi = 0;
    cfg.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    assert(!sta_join_by_ssid(&cfg));
    cfg.threshold.authmode = WIFI_AUTH_OPEN;
    cfg.sort_method = WIFI_CONNECT_AP_BY_SECURITY;
    assert(!sta_join_by_ssid(&cfg));
    cfg.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    cfg.scan_method = WIFI_ALL_CHANNEL_SCAN;
    assert(!sta_join_by_ssid(&cfg));
}

static void association_status(void)
{
    wifi_ap_record_t ap = {0};
    char ok[] = "bssid=02:AB:cd:00:10:ef\nfreq=2412\nssid=test\npairwise_cipher=CCMP\n"
                "group_cipher=TKIP\nkey_mgmt=WPA2-PSK\nwpa_state=COMPLETED\n";
    assert(sta_parse_status(ok, 1, &ap));
    assert(ap.primary == 1 && ap.authmode == WIFI_AUTH_WPA2_PSK);
    assert(ap.pairwise_cipher == WIFI_CIPHER_TYPE_CCMP && ap.group_cipher == WIFI_CIPHER_TYPE_TKIP);
    assert(!memcmp(ap.bssid, (uint8_t[]){2, 171, 205, 0, 16, 239}, 6));
    char sae[] = "key_mgmt=SAE\nbssid=02:00:11:22:33:44\nwpa_state=COMPLETED";
    assert(sta_parse_status(sae, 11, &ap) && ap.authmode == WIFI_AUTH_WPA3_PSK);
    assert(ap.pairwise_cipher == WIFI_CIPHER_TYPE_UNKNOWN);
    assert(!sta_parse_status(NULL, -1, &ap));
    const char *bad[] = {
        "ssid=bssid=02:00:11:22:33:44\nkey_mgmt=WPA2-PSK\nwpa_state=COMPLETED",
        "bssid=00:00:00:00:00:00\nkey_mgmt=WPA2-PSK\nwpa_state=COMPLETED",
        "bssid=03:00:11:22:33:44\nkey_mgmt=SAE\nwpa_state=COMPLETED",
        "bssid=02:00:11:22:33:4g\nkey_mgmt=SAE\nwpa_state=COMPLETED",
        "bssid=02:00:11:22:33:44\nkey_mgmt=NONE\nwpa_state=COMPLETED",
        "bssid=02:00:11:22:33:44\nkey_mgmt=WPA-PSK\nwpa_state=COMPLETED",
        "bssid=02:00:11:22:33:44\nkey_mgmt=WPA2-PSK\nwpa_state=ASSOCIATED",
        "bssid=02:00:11:22:33:44\nkey_mgmt=WPA2-PSK\nwpa_state=COMP",
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        char copy[128];
        strcpy(copy, bad[i]);
        assert(!sta_parse_status(copy, 6, &ap));
    }
}

int main(void)
{
    join_policy();
    association_status();
    const uint8_t a[6] = {2, 0, 0, 0, 0, 1};
    const uint8_t b[6] = {2, 0, 0, 0, 0, 2};
    const uint8_t c[6] = {2, 0, 0, 0, 0, 3};
    wifi_sta_config_t cfg = {.password = "test-only", .threshold.rssi = -80};
    struct sta_retry retry = {0};
    const wifi_auth_mode_t wpa2 = WIFI_AUTH_WPA2_PSK;

    // The initial scan ranks by RSSI only. Never switch to an open BSS.
    assert(sta_preference(&cfg, &retry, a, 1, -40, wpa2) == sta_preference(&cfg, &retry, b, 11, -70, wpa2));
    assert(sta_preference(&cfg, &retry, a, 1, -40, WIFI_AUTH_OPEN) < 0);
    assert(sta_preference(&cfg, &retry, a, 1, -40, WIFI_AUTH_UNKNOWN) < 0);
    sta_failed(&retry, a, wpa2);
    sta_failed(&retry, a, wpa2);
    assert(retry.count == 1);
    assert(sta_preference(&cfg, &retry, a, 1, -40, wpa2) >= 0);
    assert(sta_preference(&cfg, &retry, b, 11, -70, wpa2) > sta_preference(&cfg, &retry, a, 1, -40, wpa2));
    assert(sta_preference(&cfg, &retry, b, 11, -81, wpa2) < 0);
    assert(sta_preference(&cfg, &retry, b, 11, -40, WIFI_AUTH_WPA_PSK) < 0);

    // Keep caller constraints even when the pinned AP just failed.
    cfg.channel = 1;
    assert(sta_preference(&cfg, &retry, b, 11, -40, wpa2) < 0);
    cfg.bssid_set = true;
    memcpy(cfg.bssid, a, sizeof a);
    assert(sta_preference(&cfg, &retry, b, 1, -40, wpa2) < 0);
    assert(sta_preference(&cfg, &retry, a, 1, -40, wpa2) >= 0);
    cfg.bssid_set = false;
    cfg.channel = 0;

    sta_failed(&retry, b, wpa2);
    assert(sta_preference(&cfg, &retry, c, 6, -70, wpa2) > sta_preference(&cfg, &retry, a, 1, -40, wpa2));
    assert(sta_preference(&cfg, &retry, a, 1, -40, wpa2) > sta_preference(&cfg, &retry, b, 11, -40, wpa2));
    sta_failed(&retry, c, wpa2);
    assert(sta_preference(&cfg, &retry, a, 1, -70, wpa2) > sta_preference(&cfg, &retry, b, 11, -40, wpa2));
    cfg.threshold.authmode = WIFI_AUTH_WPA3_PSK;
    assert(sta_preference(&cfg, &retry, a, 1, -40, wpa2) < 0);
}
