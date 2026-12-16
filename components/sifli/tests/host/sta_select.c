// SPDX-License-Identifier: Apache-2.0
#include <assert.h>
#include "sta_select.h"

int main(void)
{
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
