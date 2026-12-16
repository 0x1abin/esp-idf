// SPDX-License-Identifier: Apache-2.0
#include "sdkconfig.h"
#include "lan.h"
#include "esp_http_client.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_tls_errors.h"
#include "freertos/task.h"
#include "lwip/dhcp.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwip/udp.h"
#include "mbedtls/x509.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <unistd.h>

#if CONFIG_SIFLI_WIFI_MODULE_AIC8800D40N
// Diagnostic hook from the pinned AIC wifi_api.h. The standalone fixture
// owns this callback only while a join is pending. No AP data is captured.
extern void aic_wifi_wpa_state_notify_cb_set(void (*notify)(int, int, int));
extern struct netif *sf_sta_netif(void);

// Sample the SDK's existing DHCP client before the radio is stopped. Log
// only flags and counters, never the address or the server identifier.
static void sample_ipv4(unsigned round, unsigned attempt, bool associated)
{
    int link = -1, address = -1, state = -1, tries = -1;
    LOCK_TCPIP_CORE();
    struct netif *iface = sf_sta_netif();
    if (iface) {
        link = netif_is_link_up(iface);
        address = !ip4_addr_isany_val(*netif_ip4_addr(iface));
        const struct dhcp *client = netif_dhcp_data(iface);
        if (client) {
            state = client->state;
            tries = client->tries;
        }
    }
    UNLOCK_TCPIP_CORE();
    printf("LAN IPv4 sample %u %u %d %d %d %d %d\n", round, attempt, associated, link, address, state, tries);
}

// Never print from the WPA task. Keep the tail of a failed attempt even
// if the supplicant scans or tries more than one BSS internally.
enum { WPA_HISTORY = 16 };
static struct wpa_step {
    TickType_t elapsed;
    int previous, next, reason;
} history[WPA_HISTORY];
static portMUX_TYPE history_lock = portMUX_INITIALIZER_UNLOCKED;
static TickType_t started;
static unsigned transitions;
static bool watching;

static void observe_wpa(int previous, int next, int reason)
{
    portENTER_CRITICAL(&history_lock);
    if (watching) {
        // AIC only defines reason on entry into DISCONNECTED.
        history[transitions++ % WPA_HISTORY] =
            (struct wpa_step){xTaskGetTickCount() - started, previous, next, next ? -1 : reason};
    }
    portEXIT_CRITICAL(&history_lock);
}
#endif

void lan_watch_join(void)
{
#if CONFIG_SIFLI_WIFI_MODULE_AIC8800D40N
    portENTER_CRITICAL(&history_lock);
    started = xTaskGetTickCount();
    transitions = 0;
    watching = true;
    portEXIT_CRITICAL(&history_lock);
    aic_wifi_wpa_state_notify_cb_set(observe_wpa);
#endif
}

void lan_finish_join(bool connected, unsigned round, unsigned attempt, bool associated)
{
#if CONFIG_SIFLI_WIFI_MODULE_AIC8800D40N
    portENTER_CRITICAL(&history_lock);
    watching = false;
    portEXIT_CRITICAL(&history_lock);
    aic_wifi_wpa_state_notify_cb_set(NULL);
    sample_ipv4(round, attempt, associated);
    if (!connected) {
        int phase = -1, reason = -1;
        unsigned first = transitions > WPA_HISTORY ? transitions - WPA_HISTORY : 0;
        for (unsigned i = first; i < transitions; i++) {
            const struct wpa_step *step = &history[i % WPA_HISTORY];
            phase = step->next ? step->next : step->previous;
            reason = step->reason;
            printf("LAN WPA step %u %u %u %u %d %d %d\n", round, attempt, i + 1,
                   (unsigned)pdTICKS_TO_MS(step->elapsed), step->previous, step->next, reason);
        }
        printf("LAN WPA phase %d reason %d\n", phase, reason);
    }
#endif
}

#define STR_(x) #x
#define STR(x) STR_(x)
#define HOST CONFIG_TEST_LAN_DOMAIN
#define HTTP "http://" HOST ":" STR(CONFIG_TEST_LAN_HTTP_PORT)
#define HTTPS(prefix) "https://" prefix HOST ":" STR(CONFIG_TEST_LAN_HTTPS_PORT)
#define REQUIRE(x) do { if (!(x)) { printf("LAN FAIL line %d\n", __LINE__); ESP_ERROR_CHECK(ESP_FAIL); } } while (0)

#ifdef LAN_HAS_ROOT
extern const char root[] asm("_binary_lan_root_pem_start");
#else
static const char root[] = "";
#endif
static uint32_t fixture;

bool lan_ready(void)
{
    fixture = inet_addr(CONFIG_TEST_LAN_IP);
    return root[0] && fixture && fixture != INADDR_NONE;
}

// macOS may restrict privileged UDP ports. Keep all port translation local
// to this executable. Drop DNS packets addressed to a DHCP-provided resolver.
err_t __real_udp_sendto(struct udp_pcb *, struct pbuf *, const ip_addr_t *, u16_t);
err_t __wrap_udp_sendto(struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *ip, u16_t port)
{
    if (port == 53) {
        if (ip_2_ip4(ip)->addr != fixture)
            return ERR_RTE;
        port = CONFIG_TEST_LAN_DNS_PORT;
    }
    return __real_udp_sendto(pcb, p, ip, port);
}

int __real_lwip_getaddrinfo(const char *, const char *, const struct addrinfo *, struct addrinfo **);
int __wrap_lwip_getaddrinfo(const char *name, const char *service, const struct addrinfo *hints,
                            struct addrinfo **result)
{
    if (service && !strcmp(service, "123") && name && !strcmp(name, CONFIG_TEST_LAN_IP))
        service = STR(CONFIG_TEST_LAN_NTP_PORT);
    int rc = __real_lwip_getaddrinfo(name, service, hints, result);
    if (!rc && name) {
        for (struct addrinfo *ai = *result; ai; ai = ai->ai_next) {
            if (ai->ai_family != AF_INET || ((struct sockaddr_in *)ai->ai_addr)->sin_addr.s_addr != fixture) {
                freeaddrinfo(*result);
                *result = NULL;
                return EAI_FAIL;
            }
        }
    }
    return rc;
}

static int channel(int type, int port, bool refused)
{
    int fd = socket(AF_INET, type, 0);
    REQUIRE(fd >= 0);
    struct timeval timeout = {.tv_sec = 3};
    REQUIRE(!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr = {.s_addr = fixture}};
    int64_t before = esp_timer_get_time();
    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (refused) {
        int error = errno;
        printf("LAN refusal rc %d errno %d ms %d\n", rc, error, (int)((esp_timer_get_time() - before)/1000));
        REQUIRE(rc < 0 && (error == ECONNREFUSED || error == ECONNRESET));
        REQUIRE(!close(fd));
        return -1;
    }
    REQUIRE(!rc);
    return fd;
}

static void receive_exact(int fd, void *data, size_t len)
{
    uint8_t *p = data;
    while (len) {
        int n = recv(fd, p, len, 0);
        REQUIRE(n > 0);
        p += n;
        len -= n;
    }
}

static void echo_test(int type)
{
    int fd = channel(type, type == SOCK_STREAM ? 19001 : 19002, false);
    char reply[8];
    const char *data = type == SOCK_STREAM ? "SF32-TCP" : "SF32-UDP";
    REQUIRE(send(fd, data, 8, 0) == 8);
    if (type == SOCK_DGRAM)
        REQUIRE(recv(fd, reply, 8, 0) == 8);
    else
        receive_exact(fd, reply, 8);
    REQUIRE(!memcmp(data, reply, 8));
    struct timeval timeout = {.tv_usec = 250000};
    REQUIRE(!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    int64_t start = esp_timer_get_time();
    REQUIRE(recv(fd, reply, 8, 0) < 0 && (errno == EWOULDBLOCK || errno == EAGAIN || errno == ETIMEDOUT));
    REQUIRE(esp_timer_get_time() - start >= 200000);
    REQUIRE(!close(fd));
}

static void websocket(void)
{
    int fd = channel(SOCK_STREAM, CONFIG_TEST_LAN_HTTP_PORT, false);
    static const char req[] = "GET /ws HTTP/1.1\r\nHost: " HOST ":" STR(CONFIG_TEST_LAN_HTTP_PORT)
                              "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                              "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    REQUIRE(send(fd, req, sizeof(req)-1, 0) == sizeof(req)-1);
    char header[512] = {0};
    size_t n = 0;
    while (!strstr(header, "\r\n\r\n")) {
        REQUIRE(n + 1 < sizeof(header));
        receive_exact(fd, header + n++, 1);
    }
    REQUIRE(strstr(header, " 101 ") && strstr(header, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
    // RFC 6455 test vectors for text and normal shutdown.
    const uint8_t frames[][4] = {{0x81,2,'O','K'}, {0x88,2,3,0xe8}};
    for (int i = 0; i < 2; i++) {
        const uint8_t *p = frames[i];
        uint8_t masked[] = {p[0],0x82,1,2,3,4,p[2]^1,p[3]^2}, reply[4];
        REQUIRE(send(fd, masked, sizeof(masked), 0) == sizeof(masked));
        receive_exact(fd, reply, sizeof(reply));
        REQUIRE(!memcmp(reply, p, sizeof(reply)));
    }
    REQUIRE(!close(fd));
}

struct response {
    char data[64];
    size_t used;
    int redirects;
    bool manual;
};

static esp_err_t collect(esp_http_client_event_t *event)
{
    struct response *r = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key, "Location"))
        r->redirects++;
    if (event->event_id == HTTP_EVENT_REDIRECT && r->manual)
        return esp_http_client_set_redirection(event->client);
    if (event->event_id == HTTP_EVENT_ON_DATA) {
        if (r->used + event->data_len < sizeof(r->data))
            memcpy(r->data + r->used, event->data, event->data_len);
        r->used += event->data_len;
    }
    return ESP_OK;
}

static bool matches(struct response *r, const char *expected)
{
    return r->used == strlen(expected) && !memcmp(r->data, expected, r->used);
}

static esp_err_t stress_get(const char *path, unsigned attempt, bool *retry)
{
    *retry = false;
    struct response r = {0};
    char url[160];
    REQUIRE(snprintf(url, sizeof(url), HTTPS("") "%s", path) < sizeof(url));
    esp_http_client_config_t cfg = {.url = url, .cert_pem = root, .event_handler = collect,
                                    .user_data = &r, .timeout_ms = 12000, .disable_auto_redirect = true};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c)
        return ESP_ERR_NO_MEM;
    esp_err_t rc = esp_http_client_perform(c);
    if (rc == ESP_ERR_HTTP_CONNECT) {
        int code = 0, flags = 0;
        esp_err_t cause = esp_http_client_get_and_clear_last_tls_error(c, &code, &flags);
        // The fixture hostname is fixed and resolved locally. Retry only
        // pre-request transport failures, never certificate or HTTP errors.
        *retry = !code && !flags && (cause == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME ||
                                     cause == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST ||
                                     cause == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT);
        printf("LAN connect %s attempt %u cause %d code %d flags %d errno %d\n",
               path, attempt, (int)cause, code, flags, esp_http_client_get_errno(c));
    }
    if (!rc && (esp_http_client_get_status_code(c) != 200 || !matches(&r, path)))
        rc = ESP_FAIL;
    esp_http_client_cleanup(c);
    return rc;
}

esp_err_t lan_worker(unsigned round, unsigned worker, unsigned *attempts)
{
    char path[32];
    snprintf(path, sizeof(path), "/stress/%u/%u", round, worker);
    esp_err_t rc;
    unsigned attempt = 0;
    bool retry;
    do {
        if (attempt)
            vTaskDelay(pdMS_TO_TICKS(500 * attempt));
        attempt++;
        rc = stress_get(path, attempt, &retry);
    } while (retry && attempt < 3);
    *attempts = attempt;
    return rc;
}

static void reject(const char *url, int expected)
{
    esp_http_client_config_t cfg = {.url = url, .cert_pem = root, .timeout_ms = 8000};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    REQUIRE(c && esp_http_client_perform(c) != ESP_OK);
    int code = 0, flags = 0;
    esp_http_client_get_and_clear_last_tls_error(c, &code, &flags);
    REQUIRE((flags & expected) != 0);
    ESP_ERROR_CHECK(esp_http_client_cleanup(c));
}

static void rest(void)
{
    struct response r = {0};
    esp_http_client_config_t cfg = {.url = HTTP "/rest", .event_handler = collect, .user_data = &r, .timeout_ms = 5000};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    REQUIRE(c);
    static const esp_http_client_method_t methods[] = {HTTP_METHOD_GET, HTTP_METHOD_POST, HTTP_METHOD_PUT,
                                                      HTTP_METHOD_PATCH, HTTP_METHOD_DELETE, HTTP_METHOD_HEAD};
    for (unsigned i = 0; i < sizeof(methods)/sizeof(methods[0]); i++) {
        r = (struct response){0};
        if (methods[i] == HTTP_METHOD_POST) {
            ESP_ERROR_CHECK(esp_http_client_set_header(c, "Content-Type", "text/plain"));
            ESP_ERROR_CHECK(esp_http_client_set_post_field(c, "payload", 7));
        }
        if (methods[i] == HTTP_METHOD_DELETE)
            ESP_ERROR_CHECK(esp_http_client_set_post_field(c, NULL, 0));
        ESP_ERROR_CHECK(esp_http_client_set_method(c, methods[i]));
        ESP_ERROR_CHECK(esp_http_client_perform(c));
        REQUIRE(esp_http_client_get_status_code(c) == 200 && matches(&r, methods[i] == HTTP_METHOD_HEAD ? "" : "OK"));
    }
    ESP_ERROR_CHECK(esp_http_client_close(c));
    ESP_ERROR_CHECK(esp_http_client_cleanup(c));
}

static void get(const char *url, int hops, bool manual, bool tls)
{
    struct response r = {.manual = manual};
    esp_http_client_config_t cfg = {.url = url, .event_handler = collect, .user_data = &r, .cert_pem = root,
                                    .timeout_ms = 8000, .disable_auto_redirect = manual};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    REQUIRE(c);
    ESP_ERROR_CHECK(esp_http_client_perform(c));
    REQUIRE(esp_http_client_get_status_code(c) == 200 && matches(&r,"OK") && r.redirects == hops);
    REQUIRE((esp_http_client_get_transport_type(c) == HTTP_TRANSPORT_OVER_SSL) == tls);
    ESP_ERROR_CHECK(esp_http_client_cleanup(c));
}

static void upload(bool async)
{
    esp_http_client_config_t cfg = {.url = async ? HTTP "/async" : HTTP "/sync", .method = HTTP_METHOD_POST,
                                    .is_async = async, .timeout_ms = 5000};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    REQUIRE(c);
    int64_t end = esp_timer_get_time() + 10000000;
    esp_err_t rc;
    while ((rc = esp_http_client_open(c, -1)) == ESP_ERR_HTTP_EAGAIN && async && esp_timer_get_time() < end)
        vTaskDelay(pdMS_TO_TICKS(10));
    ESP_ERROR_CHECK(rc);
    for (unsigned i = 0; i < 2; ++i) {
        const char *part = i ? "two" : "one-";
        int left = strlen(part);
        ESP_ERROR_CHECK(esp_http_client_chunk_write_begin(c, left));
        while (left) {
            int n = esp_http_client_write(c, part, left);
            REQUIRE(n >= 0 && esp_timer_get_time() < end);
            part += n;
            left -= n;
            if (left)
                vTaskDelay(pdMS_TO_TICKS(10));
        }
        ESP_ERROR_CHECK(esp_http_client_chunk_write_end(c, i == 1));
    }
    REQUIRE(esp_http_client_fetch_headers(c) == 2 && esp_http_client_get_status_code(c) == 200);
    char data[4];
    REQUIRE(esp_http_client_read_response(c, data, sizeof(data)) == 2 && !memcmp(data, "OK", 2));
    ESP_ERROR_CHECK(esp_http_client_cleanup(c));
}

static void stream(void)
{
    esp_http_client_config_t cfg = {.url = HTTP "/stream", .timeout_ms = 5000};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    REQUIRE(c);
    ESP_ERROR_CHECK(esp_http_client_open(c, 0));
    REQUIRE(esp_http_client_fetch_headers(c) == 0 && esp_http_client_is_chunked_response(c));
    REQUIRE(esp_http_client_get_status_code(c) == 200);
    char buf[256];
    int total = 0, n;
    while ((n = esp_http_client_read(c, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; ++i)
            REQUIRE(buf[i] == '0' + ((total+i) % 8));
        total += n;
    }
    REQUIRE(!n && total == 4096 && esp_http_client_is_complete_data_received(c));
    ESP_ERROR_CHECK(esp_http_client_cleanup(c));
}

static void interrupted(bool delay)
{
    esp_http_client_config_t cfg = {.url = delay ? HTTP "/delay" : HTTP "/drop", .timeout_ms = 700};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    REQUIRE(c);
    ESP_ERROR_CHECK(esp_http_client_open(c, 0));
    int64_t start = esp_timer_get_time();
    int64_t n = esp_http_client_fetch_headers(c);
    REQUIRE(delay ? (n == -ESP_ERR_HTTP_EAGAIN && esp_timer_get_time() - start >= 600000) : n == ESP_FAIL);
    ESP_ERROR_CHECK(esp_http_client_cleanup(c));
}

static void clock_test(void)
{
    esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_TEST_LAN_IP);
    ESP_ERROR_CHECK(esp_netif_sntp_init(&ntp));
    ESP_ERROR_CHECK(esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000)));
    esp_netif_sntp_deinit();
    struct response r = {0};
    esp_http_client_config_t cfg = {.url = HTTP "/time", .event_handler = collect, .user_data = &r, .timeout_ms = 3000};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    REQUIRE(c);
    ESP_ERROR_CHECK(esp_http_client_perform(c));
    struct timeval now;
    gettimeofday(&now, NULL);
    REQUIRE(esp_http_client_get_status_code(c) == 200 && r.used == 13);
    int64_t delta = (int64_t)now.tv_sec*1000 + now.tv_usec/1000 - strtoll(r.data, NULL, 10);
    REQUIRE(delta >= -2000 && delta <= 2000);
    printf("LAN clock delta %d ms\n", (int)delta);
    ESP_ERROR_CHECK(esp_http_client_cleanup(c));
}

void lan_prepare(unsigned round, const esp_netif_ip_info_t *ip)
{
    REQUIRE(((ip->ip.addr ^ fixture) & ip->netmask.addr) == 0);
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = fixture;
    for (int i = 0; i < DNS_MAX_SERVERS; ++i)
        ESP_ERROR_CHECK(esp_netif_set_dns_info(sta, i, &dns));
    printf("LAN DHCP %u\n", round);
    if (round != 1)
        return;
    echo_test(SOCK_DGRAM);
    echo_test(SOCK_STREAM);
    puts("LAN echo PASS");
    struct addrinfo hints = {.ai_family = AF_INET}, *answer = NULL;
    REQUIRE(!getaddrinfo(HOST, NULL, &hints, &answer) && answer);
    freeaddrinfo(answer);
    answer = NULL;
    REQUIRE(getaddrinfo("missing." HOST, NULL, &hints, &answer) != 0);
    puts("LAN DNS PASS");
    clock_test();
    reject(HTTPS("untrusted.") "/secure", MBEDTLS_X509_BADCERT_NOT_TRUSTED);
    puts("Invalid CA rejected");
    reject(HTTPS("other.") "/secure", MBEDTLS_X509_BADCERT_CN_MISMATCH);
    puts("LAN hostname rejected");
    reject(HTTPS("expired.") "/secure", MBEDTLS_X509_BADCERT_EXPIRED);
    puts("LAN expired rejected");
    websocket();
    puts("LAN WebSocket PASS");
    interrupted(true);
    interrupted(false);
    puts("LAN errors PASS");
    for (int i = 1; i <= 10; ++i) {
        rest();
        get(HTTP "/query?q=a%20b%26c", 0, false, false);
        get(HTTP "/relative", 1, false, false);
        get(HTTP "/absolute", 1, false, false);
        get(HTTP "/manual", 1, true, false);
        get(HTTP "/upgrade", 1, false, true);
        upload(false);
        upload(true);
        stream();
        printf("LAN HTTP %d PASS\n", i);
    }
    channel(SOCK_STREAM, 19003, true);
    puts("LAN refusal PASS");
}
