// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <string.h>
#include "esp_wifi_types.h"

static inline bool sta_parse_bssid(const char *s, uint8_t *mac)
{
    if (strlen(s) != 17)
        return false;
    unsigned any = 0;
    for (int i = 0; i < 6; i++) {
        if (i && *s++ != ':')
            return false;
        unsigned value = 0;
        for (int j = 0; j < 2; j++) {
            unsigned c = (unsigned char)*s++;
            if (c >= '0' && c <= '9')
                value = value * 16 + c - '0';
            else if ((c | 32) >= 'a' && (c | 32) <= 'f')
                value = value * 16 + (c | 32) - 'a' + 10;
            else
                return false;
        }
        mac[i] = value;
        any |= value;
    }
    return any && !(mac[0] & 1);
}

static inline wifi_cipher_type_t sta_cipher(const char *value)
{
    if (!strcmp(value, "CCMP"))
        return WIFI_CIPHER_TYPE_CCMP;
    if (!strcmp(value, "TKIP"))
        return WIFI_CIPHER_TYPE_TKIP;
    if (!strcmp(value, "GCMP"))
        return WIFI_CIPHER_TYPE_GCMP;
    if (!strcmp(value, "GCMP-256"))
        return WIFI_CIPHER_TYPE_GCMP256;
    return WIFI_CIPHER_TYPE_UNKNOWN;
}

// Only the password-protected, default STA path uses STATUS. Match whole
// lines so an SSID containing a field name cannot supply association data.
static inline bool sta_parse_status(char *status, int channel, wifi_ap_record_t *ap)
{
    if (channel <= 0 || channel > 196)
        return false;
    bool complete = false, bssid = false;
    ap->primary = channel;
    ap->authmode = WIFI_AUTH_UNKNOWN;
    ap->pairwise_cipher = ap->group_cipher = WIFI_CIPHER_TYPE_UNKNOWN;
    while (status && *status) {
        char *line = status;
        status = strchr(line, '\n');
        if (status)
            *status++ = 0;
        if (!strncmp(line, "bssid=", 6))
            bssid = sta_parse_bssid(line + 6, ap->bssid);
        else if (!strncmp(line, "wpa_state=", 10))
            complete = !strcmp(line + 10, "COMPLETED");
        else if (!strncmp(line, "key_mgmt=", 9)) {
            const char *key = line + 9;
            if (!strcmp(key, "WPA2-PSK") || !strcmp(key, "WPA2-PSK-SHA256") || !strcmp(key, "FT-PSK"))
                ap->authmode = WIFI_AUTH_WPA2_PSK;
            else if (!strcmp(key, "SAE") || !strcmp(key, "FT-SAE"))
                ap->authmode = WIFI_AUTH_WPA3_PSK;
            else
                return false;
        } else if (!strncmp(line, "pairwise_cipher=", 16))
            ap->pairwise_cipher = sta_cipher(line + 16);
        else if (!strncmp(line, "group_cipher=", 13))
            ap->group_cipher = sta_cipher(line + 13);
    }
    return complete && bssid && ap->authmode != WIFI_AUTH_UNKNOWN;
}
