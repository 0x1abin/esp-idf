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
#include "lwip/sockets.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/sys.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

#ifdef CONFIG_TEST_NETWORK_LAN
#include "lan.h"
#else
extern const char ca[] asm("_binary_server_root_cert_pem_start");
extern const char wrong_ca[] asm("_binary_local_server_cert_pem_start");
#endif
static const char *tag = "epd_test";
static EventGroupHandle_t events;
enum { UP = 1, DOWN = 2, WORKER1 = 4, WORKER2 = 8, FAILED = 16, STOPPED = 32 };
static unsigned stack_free[2];
#ifdef CONFIG_TEST_NETWORK_LAN
static wifi_event_sta_connected_t association;
#endif

// Snapshot after the workers and radio have stopped. This is an SDK lwIP
// diagnostic, not part of the public IDF socket API.
static unsigned sockets_in_use(void)
{
    unsigned count = 0;
    SYS_ARCH_DECL_PROTECT(level);
    SYS_ARCH_PROTECT(level);
    for (unsigned i = 0; i < NUM_SOCKETS; i++) {
        struct lwip_sock *socket = lwip_socket_dbg_get_socket(LWIP_SOCKET_OFFSET + i);
        if (socket && socket->conn)
            count++;
    }
    SYS_ARCH_UNPROTECT(level);
    return count;
}

static void state(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        xEventGroupSetBits(events, UP);
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
#ifdef CONFIG_TEST_NETWORK_LAN
        association = *(const wifi_event_sta_connected_t *)data;
#endif
        ESP_LOGI(tag, "STA associated");
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *ev = data;
        ESP_LOGI(tag, "STA disconnected (reason %u)", (unsigned)ev->reason);
        xEventGroupSetBits(events, DOWN);
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_STOP)
        xEventGroupSetBits(events, STOPPED);
}

#ifndef CONFIG_TEST_NETWORK_LAN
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
    if (rc == ESP_ERR_HTTP_CONNECT && !code && !flags) {
        // Retry only a failed TCP connection, before sending the GET.
        *retry = cause == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST || cause == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT;
    } else if (negative) {
        rc = rc && (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) ? ESP_OK : ESP_FAIL;
    } else if (!rc && esp_http_client_get_status_code(client) != 200)
        rc = ESP_FAIL;
    if (rc)
        ESP_LOGE(tag, "HTTPS failed (negative=%d, status=%d, rc=%d, cause=%#x, TLS=%#x, flags=%#x, free SRAM=%u)",
                 negative, esp_http_client_get_status_code(client), rc, (unsigned)cause, (unsigned)code, (unsigned)flags,
                 (unsigned)esp_get_free_heap_size());
    esp_http_client_cleanup(client);
    return rc;
}
static esp_err_t checked_get(bool negative)
{
    bool retry;
    esp_err_t rc = request(negative, &retry);
    for (unsigned attempt = 1; retry && attempt <= 2; ++attempt) {
        ESP_LOGW(tag, "Retrying HTTPS connection");
        vTaskDelay(pdMS_TO_TICKS(1000 * attempt));
        rc = request(negative, &retry);
    }
    return rc;
}

#else
static unsigned lan_round;
static unsigned attempts[2];
static esp_err_t results[2];
#endif

static void worker(void *arg)
{
#ifdef CONFIG_TEST_NETWORK_LAN
    unsigned slot = (uintptr_t)arg == WORKER2;
    esp_err_t rc = lan_worker(lan_round, slot + 1, &attempts[slot]);
    results[slot] = rc;
#else
    esp_err_t rc = checked_get(false);
#endif
    stack_free[(uintptr_t)arg == WORKER2] = uxTaskGetStackHighWaterMark(NULL);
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

static bool cycle(unsigned round, bool https)
{
    bool passed = true;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t cfg = {.sta = {.ssid = CONFIG_TEST_NETWORK_SSID, .password = CONFIG_TEST_NETWORK_PASSWORD}};
#ifdef CONFIG_TEST_NETWORK_LAN
    cfg.sta.channel = CONFIG_TEST_LAN_CHANNEL;
#endif
    xEventGroupClearBits(events, 0x3f);
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
#ifdef CONFIG_TEST_NETWORK_LAN
    if (round == 1) {
        uint16_t count = 0;
        ESP_ERROR_CHECK(esp_wifi_scan_start(NULL, true));
        ESP_ERROR_CHECK(esp_wifi_scan_get_ap_num(&count));
        ESP_ERROR_CHECK(esp_wifi_clear_ap_list());
        ESP_ERROR_CHECK(count ? ESP_OK : ESP_FAIL);
        ESP_LOGI(tag, "LAN scan PASS");
    }
#endif
    // The join worker must be idle before a second connection is started.
    // On an IPv4 timeout stop the radio first, including its DHCP client.
    for (unsigned attempt = 1; ; ++attempt) {
        xEventGroupClearBits(events, UP | DOWN);
#ifdef CONFIG_TEST_NETWORK_LAN
        association = (wifi_event_sta_connected_t){0};
        lan_watch_join();
#endif
        ESP_ERROR_CHECK(esp_wifi_connect());
        EventBits_t state = xEventGroupWaitBits(events, UP | DOWN, pdFALSE, pdFALSE, pdMS_TO_TICKS(60000));
#ifdef CONFIG_TEST_NETWORK_LAN
        lan_finish_join(state == UP, round, attempt, association.ssid_len != 0);
#endif
        if (state == UP)
            break;
        ESP_LOGW(tag, "STA join failed round %u attempt %u state %u", round, attempt, (unsigned)state);
        if (attempt >= 3)
            ESP_ERROR_CHECK(ESP_FAIL);
        // Give a failed scan one retry. Before the last attempt
        // re-enumerate the radio, even if the driver reported a disconnect.
        if (!(state & DOWN) || attempt == 2) {
            if (state & DOWN)
                ESP_LOGW(tag, "STA repeated disconnect, restarting radio");
            else
                ESP_LOGW(tag, "STA IPv4 timeout, restarting radio");
            ESP_ERROR_CHECK(esp_wifi_stop());
            ESP_ERROR_CHECK((xEventGroupWaitBits(events, STOPPED, pdTRUE, pdTRUE, pdMS_TO_TICKS(5000)) & STOPPED)
                                ? ESP_OK : ESP_ERR_TIMEOUT);
            // Back off with both rails off. Do not re-enumerate immediately
            // after repeated failed associations on the same BSS.
            vTaskDelay(pdMS_TO_TICKS(attempt == 1 ? 3000 : 15000));
            ESP_ERROR_CHECK(esp_wifi_start());
        } else {
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
        ESP_LOGW(tag, "Retrying STA join");
    }
    esp_netif_ip_info_t ip;
    ESP_ERROR_CHECK(esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip));
    ESP_ERROR_CHECK(ip.ip.addr != 0 ? ESP_OK : ESP_ERR_INVALID_STATE);
#ifdef CONFIG_TEST_NETWORK_LAN
    wifi_ap_record_t ap;
    ESP_ERROR_CHECK(esp_wifi_sta_get_ap_info(&ap));
    const uint8_t zero[6] = {0};
    bool valid = ap.primary && (!cfg.sta.channel || ap.primary == cfg.sta.channel) &&
                 ap.primary == association.channel && ap.authmode == association.authmode &&
                 ap.authmode != WIFI_AUTH_UNKNOWN && !(ap.bssid[0] & 1) && memcmp(ap.bssid, zero, sizeof zero) &&
                 !memcmp(ap.bssid, association.bssid, sizeof ap.bssid) &&
                 association.ssid_len == strlen(CONFIG_TEST_NETWORK_SSID) &&
                 !memcmp(association.ssid, CONFIG_TEST_NETWORK_SSID, association.ssid_len) &&
                 !strcmp((char *)ap.ssid, CONFIG_TEST_NETWORK_SSID);
    ESP_ERROR_CHECK(valid ? ESP_OK : ESP_ERR_INVALID_STATE);
    lan_round = round;
    lan_prepare(round, &ip);
#else
    if (https && round == 1) {
        esp_sntp_config_t time = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
#if CONFIG_LWIP_SNTP_MAX_SERVERS > 1
        // lwIP caches one address per hostname. Try a separate pool entry on timeout.
        time.servers[time.num_of_servers++] = "1.pool.ntp.org";
#endif
        ESP_ERROR_CHECK(esp_netif_sntp_init(&time));
        ESP_ERROR_CHECK(esp_netif_sntp_sync_wait(pdMS_TO_TICKS(30000)));
        esp_netif_sntp_deinit();
        ESP_ERROR_CHECK(checked_get(true));
        ESP_LOGI(tag, "Invalid CA rejected");
#ifdef CONFIG_TEST_NETWORK_HTTP_PROBE
        ESP_ERROR_CHECK(probe_http(true));
        ESP_ERROR_CHECK(probe_http(false));
#endif
    }
#endif
    sdmmc_card_t *card = mount_card();
    spi_bus_config_t pins = {
        .sclk_io_num = 47, .mosi_io_num = 48, .miso_io_num = 49, .quadwp_io_num = -1, .quadhd_io_num = -1};
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &pins, SPI_DMA_DISABLED) == ESP_ERR_INVALID_STATE ? ESP_OK
                                                                                                    : ESP_FAIL);
    if (https) {
        for (uintptr_t bit = WORKER1; bit <= WORKER2; bit <<= 1)
            ESP_ERROR_CHECK(xTaskCreate(worker, "https", 12288, (void *)bit, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    }
    ESP_ERROR_CHECK(storage(card, round));
    if (https) {
        const EventBits_t both = WORKER1 | WORKER2;
        EventBits_t done = xEventGroupWaitBits(events, both, pdFALSE, pdTRUE, pdMS_TO_TICKS(130000));
        ESP_ERROR_CHECK((done & (both | DOWN)) == both ? ESP_OK : ESP_FAIL);
        passed = !(done & FAILED);
    }
    ESP_ERROR_CHECK(esp_wifi_disconnect());
    ESP_ERROR_CHECK((xEventGroupWaitBits(events, DOWN, pdFALSE, pdTRUE, pdMS_TO_TICKS(10000)) & DOWN) ? ESP_OK
                                                                                                      : ESP_FAIL);
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK((xEventGroupWaitBits(events, STOPPED, pdFALSE, pdTRUE, pdMS_TO_TICKS(5000)) & STOPPED) ? ESP_OK
                                                                                                           : ESP_FAIL);
    ESP_ERROR_CHECK(esp_wifi_deinit());
    return passed;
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
#ifdef CONFIG_TEST_NETWORK_LAN
    if (!lan_ready()) {
        ESP_LOGE(tag, "Run lan_test.py to configure the local fixture and trust root");
        return;
    }
#endif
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
    unsigned failed = 0, sockets = sockets_in_use();
    for (unsigned round = 1; round <= CONFIG_TEST_NETWORK_ROUNDS; ++round) {
        if (!cycle(round, https)) {
            ++failed;
            ESP_LOGE(tag, "HTTPS cycle %u failed", round);
        }
        vTaskDelay(pdMS_TO_TICKS(1500));
        size_t now = esp_get_free_heap_size(), ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
#ifdef CONFIG_TEST_NETWORK_LAN
        // The workers signal completion before vTaskDelete(). RT-Thread's idle
        // thread reclaims the stack later. Keep the initial observation and
        // limit the additional cleanup window without moving the baseline.
        if (round > 1 && (now + 4096 < base || ps + 4096 < ext)) {
            unsigned threads = uxTaskGetNumberOfTasks();
            unsigned initial = now;
            unsigned waited = 0;
            do {
                vTaskDelay(pdMS_TO_TICKS(100));
                waited += 100;
                now = esp_get_free_heap_size();
                ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
            } while ((now + 4096 < base || ps + 4096 < ext) && waited < 5000);
            ESP_LOGI(tag, "LAN cleanup %u before %u tasks %u after %u tasks %u wait %u", round, initial,
                     threads, (unsigned)now, (unsigned)uxTaskGetNumberOfTasks(), waited);
        }
        // The event group synchronizes both workers. Report from one task
        // after radio teardown so concurrent UART writes cannot mix records.
        for (unsigned i = 0; i < 2; i++)
            ESP_LOGI(tag, "LAN GET %u %u attempts %u result %d", round, i + 1, attempts[i], results[i]);
#endif
        ESP_LOGI(tag, "Cycle %u free SRAM %u PSRAM %u", round, (unsigned)now, (unsigned)ps);
        unsigned active = sockets_in_use(), main_free = uxTaskGetStackHighWaterMark(NULL);
        ESP_LOGI(tag, "Resources %u min %u largest %u stacks %u %u %u sockets %u/%u", round,
                 (unsigned)esp_get_minimum_free_heap_size(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 main_free, stack_free[0], stack_free[1], active, sockets);
#ifdef CONFIG_TEST_NETWORK_LAN
        ESP_ERROR_CHECK(esp_get_minimum_free_heap_size() >= 24 * 1024 ? ESP_OK : ESP_ERR_NO_MEM);
#endif
        ESP_ERROR_CHECK(active == sockets ? ESP_OK : ESP_ERR_INVALID_STATE);
        ESP_ERROR_CHECK(main_free >= 1024 && (!https || (stack_free[0] >= 1024 && stack_free[1] >= 1024))
                            ? ESP_OK : ESP_ERR_NO_MEM);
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
    ESP_LOGI(tag, "HTTPS failed cycles %u", failed);
    ESP_ERROR_CHECK(failed ? ESP_FAIL : ESP_OK);
    ESP_LOGI(tag, "%s", https ? "Network + TF PASS" : "STA + TF PASS");
}
