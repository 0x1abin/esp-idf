// SPDX-License-Identifier: Apache-2.0
#include "protocol_examples_common.h"
#include "esp_wifi.h"
#include "esp_netif_sntp.h"
#include "freertos/event_groups.h"
#if !CONFIG_EXAMPLE_CONNECT_WIFI
#error "The SF32LB57 protocol examples require external Wi-Fi"
#endif
static EventGroupHandle_t group;
static esp_netif_t *sta;
static unsigned attempts;
static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT) {
        attempts = 0;
        xEventGroupSetBits(group, BIT0);
    } else if (id == WIFI_EVENT_STA_DISCONNECTED || id == WIFI_EVENT_STA_START) {
        xEventGroupClearBits(group, BIT0);
#if CONFIG_EXAMPLE_WIFI_CONN_MAX_RETRY >= 0
        if (attempts++ > CONFIG_EXAMPLE_WIFI_CONN_MAX_RETRY) {
            xEventGroupSetBits(group, BIT1);
            return;
        }
#endif
        if (esp_wifi_connect() != ESP_OK)
            xEventGroupSetBits(group, BIT1);
    }
}
esp_err_t example_disconnect(void)
{
    if (!group)
        return ESP_ERR_INVALID_STATE;
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event);
    esp_err_t rc = esp_wifi_stop();
    esp_wifi_deinit();
    esp_netif_destroy(sta);
    sta = NULL;
    vEventGroupDelete(group);
    group = NULL;
    return rc;
}
esp_err_t example_connect(void)
{
    if (group)
        return ESP_ERR_INVALID_STATE;
    group = xEventGroupCreate();
    if (!group)
        return ESP_ERR_NO_MEM;
    attempts = 0;
    sta = esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t config = {.sta = {.ssid = CONFIG_EXAMPLE_WIFI_SSID, .password = CONFIG_EXAMPLE_WIFI_PASSWORD}};
    esp_err_t rc = sta ? esp_wifi_init(&init) : ESP_ERR_NO_MEM;
    if (!rc)
        rc = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    if (!rc)
        rc = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    if (!rc)
        rc = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (!rc)
        rc = esp_wifi_start();
    if (!rc && (xEventGroupWaitBits(group, BIT0 | BIT1, pdFALSE, pdFALSE, portMAX_DELAY) & BIT0)) {
#if CONFIG_ESP_TLS_USING_MBEDTLS
        // SF32LB57 loses the wall clock across a reset. The stock HTTP client
        // example starts verified TLS requests immediately after example_connect.
        esp_sntp_config_t clock = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
#if CONFIG_LWIP_SNTP_MAX_SERVERS > 1
        // lwIP caches one address per hostname. Try a separate pool entry on timeout.
        clock.servers[clock.num_of_servers++] = "1.pool.ntp.org";
#endif
        rc = esp_netif_sntp_init(&clock);
        if (!rc) {
            rc = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(30000));
            esp_netif_sntp_deinit();
        }
#endif
        if (!rc)
            return ESP_OK;
    }
    example_disconnect();
    return rc ? rc : ESP_FAIL;
}
