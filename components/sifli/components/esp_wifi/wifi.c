// SPDX-License-Identifier: Apache-2.0
#include "esp_wifi.h"
esp_err_t esp_wifi_init(const wifi_init_config_t *cfg) { return esp_wifi_remote_init(cfg); }
esp_err_t esp_wifi_deinit(void) { return esp_wifi_remote_deinit(); }
esp_err_t esp_wifi_start(void) { return esp_wifi_remote_start(); }
esp_err_t esp_wifi_stop(void) { return esp_wifi_remote_stop(); }
esp_err_t esp_wifi_set_mode(wifi_mode_t mode) { return esp_wifi_remote_set_mode(mode); }
esp_err_t esp_wifi_get_mode(wifi_mode_t *mode) { return esp_wifi_remote_get_mode(mode); }
esp_err_t esp_wifi_set_storage(wifi_storage_t storage) { return esp_wifi_remote_set_storage(storage); }
esp_err_t esp_wifi_set_ps(wifi_ps_type_t ps) { return esp_wifi_remote_set_ps(ps); }
esp_err_t esp_wifi_set_config(wifi_interface_t itf, wifi_config_t *cfg) { return esp_wifi_remote_set_config(itf, cfg); }
esp_err_t esp_wifi_get_config(wifi_interface_t itf, wifi_config_t *cfg) { return esp_wifi_remote_get_config(itf, cfg); }
esp_err_t esp_wifi_get_mac(wifi_interface_t itf, uint8_t *mac) { return esp_wifi_remote_get_mac(itf, mac); }
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap) { return esp_wifi_remote_sta_get_ap_info(ap); }
esp_err_t esp_wifi_sta_get_rssi(int *rssi) { return esp_wifi_remote_sta_get_rssi(rssi); }
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *cfg, bool block)
{
    return esp_wifi_remote_scan_start(cfg, block);
}
esp_err_t esp_wifi_scan_get_ap_num(uint16_t *n) { return esp_wifi_remote_scan_get_ap_num(n); }
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *records)
{
    return esp_wifi_remote_scan_get_ap_records(n, records);
}
esp_err_t esp_wifi_clear_ap_list(void) { return esp_wifi_remote_clear_ap_list(); }
esp_err_t esp_wifi_connect(void) { return esp_wifi_remote_connect(); }
esp_err_t esp_wifi_disconnect(void) { return esp_wifi_remote_disconnect(); }
