// SPDX-License-Identifier: Apache-2.0
#include "sdkconfig.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_tls_errors.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "driver/spi_master.h"
#include "esp_vfs_fat.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mbedtls/x509.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

extern const char ca[] asm("_binary_server_root_cert_pem_start");
extern const char wrong_ca[] asm("_binary_local_server_cert_pem_start");
static const char *tag = "epd_test";
static EventGroupHandle_t events;
enum { UP = 1, DOWN = 2, WORKER1 = 4, WORKER2 = 8, FAILED = 16, STOPPED = 32 };

static void state(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        xEventGroupSetBits(events, UP);
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *ev = data;
        ESP_LOGI(tag, "STA disconnected (reason %u)", (unsigned)ev->reason);
        xEventGroupSetBits(events, DOWN);
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_STOP)
        xEventGroupSetBits(events, STOPPED);
}

#define CHECK_URL "https://www.howsmyssl.com/a/check"
#ifdef CONFIG_TEST_NETWORK_HTTP_PROBE
struct redirect_check {
    bool expected_location;
    bool followed;
    size_t bytes;
};

static esp_err_t check_response(esp_http_client_event_t *event)
{
    struct redirect_check *check = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key, "Location"))
        check->expected_location = !strcmp(event->header_value, CHECK_URL);
    if (event->event_id == HTTP_EVENT_REDIRECT && check->expected_location && !check->followed &&
        esp_http_client_get_status_code(event->client) == 301)
        check->followed = esp_http_client_set_redirection(event->client) == ESP_OK;
    if (event->event_id == HTTP_EVENT_ON_DATA && esp_http_client_get_status_code(event->client) == 200)
        check->bytes += event->data_len;
    return ESP_OK;
}

static esp_err_t probe_http(bool head)
{
    struct redirect_check check = {0};
    esp_http_client_config_t cfg = {
        .url = head ? CHECK_URL : "http://www.howsmyssl.com/a/check",
        .method = head ? HTTP_METHOD_HEAD : HTTP_METHOD_GET,
        .cert_pem = ca,
        .timeout_ms = 15000,
        .disable_auto_redirect = true,
        .event_handler = check_response,
        .user_data = &check,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client)
        return ESP_ERR_NO_MEM;
    esp_err_t rc = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    bool tls = esp_http_client_get_transport_type(client) == HTTP_TRANSPORT_OVER_SSL;
    bool valid = head ? !check.followed && !check.bytes : check.followed && check.bytes;
    ESP_LOGI(tag, "%s status=%d TLS=%d bytes=%u", head ? "HEAD" : "Redirect", status, tls, (unsigned)check.bytes);
    esp_http_client_cleanup(client);
    if (rc)
        return rc;
    return status == 200 && tls && valid ? ESP_OK : ESP_FAIL;
}
#endif

static esp_err_t request(bool negative, bool *retry)
{
    *retry = false;
    esp_http_client_config_t cfg = {
        .url = CHECK_URL, .cert_pem = negative ? wrong_ca : ca, .timeout_ms = 30000};
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client)
        return ESP_ERR_NO_MEM;
    esp_err_t rc = esp_http_client_perform(client);
    int code = 0, flags = 0;
    esp_err_t cause = ESP_OK;
    if (rc)
        cause = esp_http_client_get_and_clear_last_tls_error(client, &code, &flags);
    if (negative) {
        rc = rc && (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) ? ESP_OK : ESP_FAIL;
    } else if (rc == ESP_ERR_HTTP_CONNECT && !code && !flags) {
        // Retry only a failed TCP connection, before sending the GET.
        *retry = cause == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST || cause == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT;
    } else if (!rc && esp_http_client_get_status_code(client) != 200)
        rc = ESP_FAIL;
    if (rc)
        ESP_LOGE(tag, "HTTPS failed (negative=%d, status=%d, rc=%d, cause=%#x, TLS=%#x, flags=%#x, free SRAM=%u)",
                 negative, esp_http_client_get_status_code(client), rc, (unsigned)cause, (unsigned)code, (unsigned)flags,
                 (unsigned)esp_get_free_heap_size());
    esp_http_client_cleanup(client);
    return rc;
}
static void worker(void *arg)
{
    bool retry;
    esp_err_t rc = request(false, &retry);
    if (retry) {
        ESP_LOGW(tag, "Retrying HTTPS connection");
        vTaskDelay(pdMS_TO_TICKS(1000));
        rc = request(false, &retry);
    }
    xEventGroupSetBits(events, (uintptr_t)arg | (rc ? FAILED : 0));
    vTaskDelete(NULL);
}

#define ROOT "/sdcard"
#define DIR_NAME ROOT "/IDFTEST"
#define TEMP DIR_NAME "/WRITE.TMP"
#define FINAL DIR_NAME "/CHECK.BIN"
static sdmmc_card_t *mount_card(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    esp_vfs_fat_mount_config_t cfg = {.max_files = 4};
    sdmmc_card_t *card;
    ESP_ERROR_CHECK(esp_vfs_fat_sdmmc_mount(ROOT, &host, &slot, &cfg, &card));
    return card;
}

static esp_err_t storage(sdmmc_card_t *card, uint32_t round)
{
    // Refuse an existing directory, even if this is a retry after a reset.
    if (mkdir(DIR_NAME, 0700) != 0)
        return ESP_FAIL;
    int fd = open(TEMP, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0)
        return ESP_FAIL;
    uint32_t buf[128];
    for (unsigned i = 0; i < 128; ++i)
        buf[i] = (round << 16) | i;
    for (int i = 0; i < 32; ++i)
        if (write(fd, buf, sizeof buf) != sizeof buf) {
            close(fd);
            return ESP_FAIL;
        }
    if (close(fd) || rename(TEMP, FINAL))
        return ESP_FAIL;
    ESP_ERROR_CHECK(esp_vfs_fat_sdcard_unmount(ROOT, card));
    card = mount_card();
    struct stat st;
    if (stat(FINAL, &st) || st.st_size != 32 * sizeof buf)
        return ESP_FAIL;
    DIR *dir = opendir(DIR_NAME);
    if (!dir)
        return ESP_FAIL;
    bool found = false;
    struct dirent *entry;
    while ((entry = readdir(dir)))
        if (!strcasecmp(entry->d_name, "CHECK.BIN"))
            found = true;
    if (closedir(dir) || !found)
        return ESP_FAIL;
    FILE *file = fopen(FINAL, "rb");
    if (!file)
        return ESP_FAIL;
    uint32_t readback[128];
    for (int i = 0; i < 32; ++i)
        if (fread(readback, 1, sizeof readback, file) != sizeof readback || memcmp(buf, readback, sizeof buf)) {
            fclose(file);
            return ESP_FAIL;
        }
    if (fclose(file) || unlink(FINAL) || rmdir(DIR_NAME))
        return ESP_FAIL;
    return esp_vfs_fat_sdcard_unmount(ROOT, card);
}

static void cycle(unsigned round, bool https)
{
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t cfg = {.sta = {.ssid = CONFIG_TEST_NETWORK_SSID, .password = CONFIG_TEST_NETWORK_PASSWORD}};
    xEventGroupClearBits(events, 0x3f);
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    // A scan can miss the AP. Retry a completed failed join, never a pending one.
    for (unsigned attempt = 1; ; ++attempt) {
        xEventGroupClearBits(events, UP | DOWN);
        ESP_ERROR_CHECK(esp_wifi_connect());
        EventBits_t state = xEventGroupWaitBits(events, UP | DOWN, pdFALSE, pdFALSE, pdMS_TO_TICKS(60000));
        if (state == UP)
            break;
        if (!(state & DOWN) || attempt >= 3)
            ESP_ERROR_CHECK(ESP_FAIL);
        ESP_LOGW(tag, "Retrying STA join");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    esp_netif_ip_info_t ip;
    ESP_ERROR_CHECK(esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip));
    ESP_ERROR_CHECK(ip.ip.addr != 0 ? ESP_OK : ESP_ERR_INVALID_STATE);
    if (https && round == 1) {
        esp_sntp_config_t time = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
#if CONFIG_LWIP_SNTP_MAX_SERVERS > 1
        // lwIP caches one address per hostname. Try a separate pool entry on timeout.
        time.servers[time.num_of_servers++] = "1.pool.ntp.org";
#endif
        ESP_ERROR_CHECK(esp_netif_sntp_init(&time));
        ESP_ERROR_CHECK(esp_netif_sntp_sync_wait(pdMS_TO_TICKS(30000)));
        esp_netif_sntp_deinit();
        bool retry;
        ESP_ERROR_CHECK(request(true, &retry));
        ESP_LOGI(tag, "Invalid CA rejected");
#ifdef CONFIG_TEST_NETWORK_HTTP_PROBE
        ESP_ERROR_CHECK(probe_http(true));
        ESP_ERROR_CHECK(probe_http(false));
#endif
    }
    sdmmc_card_t *card = mount_card();
    spi_bus_config_t pins = {
        .sclk_io_num = 47, .mosi_io_num = 48, .miso_io_num = 49, .quadwp_io_num = -1, .quadhd_io_num = -1};
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &pins, SPI_DMA_DISABLED) == ESP_ERR_INVALID_STATE ? ESP_OK
                                                                                                    : ESP_FAIL);
    if (https) {
        for (uintptr_t bit = WORKER1; bit <= WORKER2; bit <<= 1)
            ESP_ERROR_CHECK(xTaskCreate(worker, "https", 16384, (void *)bit, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    }
    ESP_ERROR_CHECK(storage(card, round));
    if (https) {
        const EventBits_t both = WORKER1 | WORKER2;
        EventBits_t done = xEventGroupWaitBits(events, both, pdFALSE, pdTRUE, pdMS_TO_TICKS(100000));
        ESP_LOGI(tag, "Minimum free SRAM %u", (unsigned)esp_get_minimum_free_heap_size());
        ESP_ERROR_CHECK((done & (both | FAILED | DOWN)) == both ? ESP_OK : ESP_FAIL);
    }
    ESP_ERROR_CHECK(esp_wifi_disconnect());
    ESP_ERROR_CHECK((xEventGroupWaitBits(events, DOWN, pdFALSE, pdTRUE, pdMS_TO_TICKS(10000)) & DOWN) ? ESP_OK
                                                                                                      : ESP_FAIL);
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK((xEventGroupWaitBits(events, STOPPED, pdFALSE, pdTRUE, pdMS_TO_TICKS(5000)) & STOPPED) ? ESP_OK
                                                                                                           : ESP_FAIL);
    ESP_ERROR_CHECK(esp_wifi_deinit());
}

void app_main(void)
{
#ifndef CONFIG_TEST_NETWORK_TF
    ESP_LOGW(tag, "Dedicated TF card test disabled in menuconfig");
    return;
#endif
    if (!strlen(CONFIG_TEST_NETWORK_SSID)) {
        ESP_LOGE(tag, "Configure a test AP in menuconfig");
        return;
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    events = xEventGroupCreate();
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(sta && events ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, state, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, state, NULL));
#ifdef CONFIG_TEST_NETWORK_LOCAL_ONLY
    const bool https = false;
#else
    const bool https = true;
#endif
    ESP_LOGI(tag, "Testing %u cycles with %s", (unsigned)CONFIG_TEST_NETWORK_ROUNDS,
             https ? "HTTPS" : "STA only");
    size_t base = 0, ext = 0;
    for (unsigned round = 1; round <= CONFIG_TEST_NETWORK_ROUNDS; ++round) {
        cycle(round, https);
        vTaskDelay(pdMS_TO_TICKS(1500));
        size_t now = esp_get_free_heap_size(), ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        ESP_LOGI(tag, "Cycle %u free SRAM %u PSRAM %u", round, (unsigned)now, (unsigned)ps);
        if (round == 1) {
            base = now;
            ext = ps;
        }
        ESP_ERROR_CHECK(now + 4096 >= base && ps + 4096 >= ext ? ESP_OK : ESP_ERR_NO_MEM);
    }
    ESP_ERROR_CHECK(esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, state));
    ESP_ERROR_CHECK(esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, state));
    esp_netif_destroy_default_wifi(sta);
    ESP_ERROR_CHECK(esp_event_loop_delete_default());
    vEventGroupDelete(events);
    ESP_ERROR_CHECK(esp_netif_deinit());
    ESP_LOGI(tag, "%s", https ? "Network + TF PASS" : "STA + TF PASS");
}
