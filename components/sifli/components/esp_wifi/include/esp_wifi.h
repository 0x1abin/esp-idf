// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_wifi_remote.h"
#ifdef __cplusplus
extern "C" {
#endif
esp_err_t esp_wifi_init(const wifi_init_config_t *cfg);
esp_err_t esp_wifi_deinit(void);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_set_mode(wifi_mode_t mode);
esp_err_t esp_wifi_get_mode(wifi_mode_t *mode);
esp_err_t esp_wifi_set_storage(wifi_storage_t storage);
esp_err_t esp_wifi_set_ps(wifi_ps_type_t ps);
esp_err_t esp_wifi_set_config(wifi_interface_t itf, wifi_config_t *cfg);
esp_err_t esp_wifi_get_config(wifi_interface_t itf, wifi_config_t *cfg);
esp_err_t esp_wifi_get_mac(wifi_interface_t itf, uint8_t *mac);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap);
esp_err_t esp_wifi_sta_get_rssi(int *rssi);
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *cfg, bool block);
esp_err_t esp_wifi_scan_get_ap_num(uint16_t *n);
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *records);
esp_err_t esp_wifi_clear_ap_list(void);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_disconnect(void);
#ifdef __cplusplus
}
#endif
