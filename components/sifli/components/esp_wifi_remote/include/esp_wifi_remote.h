// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "esp_netif.h"
#include "esp_wifi_types.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ESP_ERR_WIFI_NOT_INIT (ESP_ERR_WIFI_BASE + 1)
#define ESP_ERR_WIFI_NOT_STARTED (ESP_ERR_WIFI_BASE + 2)
#define ESP_ERR_WIFI_NOT_CONNECT (ESP_ERR_WIFI_BASE + 15)
typedef struct {
    uint32_t magic;
} wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() {.magic = 0x1f2f3f4f}
esp_err_t esp_wifi_remote_init(const wifi_init_config_t *cfg);
esp_err_t esp_wifi_remote_deinit(void);
esp_err_t esp_wifi_remote_start(void);
esp_err_t esp_wifi_remote_stop(void);
esp_err_t esp_wifi_remote_set_mode(wifi_mode_t mode);
esp_err_t esp_wifi_remote_get_mode(wifi_mode_t *mode);
esp_err_t esp_wifi_remote_set_storage(wifi_storage_t storage);
esp_err_t esp_wifi_remote_set_ps(wifi_ps_type_t ps);
esp_err_t esp_wifi_remote_set_config(wifi_interface_t itf, wifi_config_t *cfg);
esp_err_t esp_wifi_remote_get_config(wifi_interface_t itf, wifi_config_t *cfg);
esp_err_t esp_wifi_remote_get_mac(wifi_interface_t itf, uint8_t *mac);
esp_err_t esp_wifi_remote_sta_get_ap_info(wifi_ap_record_t *ap);
esp_err_t esp_wifi_remote_sta_get_rssi(int *rssi);
esp_err_t esp_wifi_remote_scan_start(const wifi_scan_config_t *cfg, bool block);
esp_err_t esp_wifi_remote_scan_get_ap_num(uint16_t *n);
esp_err_t esp_wifi_remote_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *records);
esp_err_t esp_wifi_remote_clear_ap_list(void);
esp_err_t esp_wifi_remote_connect(void);
esp_err_t esp_wifi_remote_disconnect(void);
#ifdef __cplusplus
}
#endif
