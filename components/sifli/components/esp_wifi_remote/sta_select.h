// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdint.h>
#include <string.h>
#include "esp_wifi_types.h"

// Like the EPD service's connect-by-SSID command, let the AIC supplicant
// choose the BSS. Explicit selection criteria still require a scan.
static inline bool sta_join_by_ssid(const wifi_sta_config_t *cfg)
{
    return cfg->scan_method == WIFI_FAST_SCAN && cfg->sort_method == WIFI_CONNECT_AP_BY_SIGNAL &&
           !cfg->bssid_set && !cfg->channel && !cfg->threshold.rssi && cfg->threshold.authmode == WIFI_AUTH_OPEN &&
           !memchr(cfg->password, 0, 8);
}

/* Only the caller decides whether to retry. Keep the two most recent
 * failed BSSIDs in RAM so a fresh scan need not pick the same AP again. */
struct sta_retry {
    uint8_t bssid[2][6];
    unsigned count;
    wifi_auth_mode_t auth;
};

static inline void sta_failed(struct sta_retry *retry, const uint8_t *bssid, wifi_auth_mode_t auth)
{
    if (retry->count && !memcmp(retry->bssid[0], bssid, 6))
        return;
    memcpy(retry->bssid[1], retry->bssid[0], 6);
    memcpy(retry->bssid[0], bssid, 6);
    if (retry->count < 2)
        ++retry->count;
    retry->auth = auth;
}

/* Reject nonmatching APs. Otherwise prefer an untried AP, then the least
 * recently failed AP. RSSI breaks ties. A lone AP remains eligible. */
static inline int sta_preference(const wifi_sta_config_t *cfg, const struct sta_retry *retry,
                                 const uint8_t *bssid, int channel, int rssi, wifi_auth_mode_t auth)
{
    if ((cfg->channel && cfg->channel != channel) || (cfg->threshold.rssi && rssi < cfg->threshold.rssi) ||
        (cfg->bssid_set && memcmp(cfg->bssid, bssid, 6)) || auth == WIFI_AUTH_UNKNOWN ||
        auth < cfg->threshold.authmode || (cfg->password[0] && auth < WIFI_AUTH_WPA_PSK) ||
        (retry->count && auth != retry->auth))
        return -1;
    for (unsigned i = 0; i < retry->count; ++i)
        if (!memcmp(retry->bssid[i], bssid, 6))
            return i;
    return retry->count;
}
