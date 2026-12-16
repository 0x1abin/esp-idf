// SPDX-License-Identifier: Apache-2.0
// Run without a radio. Exercise the IDF client and server on the same lwIP instance.
#include "esp_http_server.h"
#include "esp_http_client.h"
#include "esp_transport.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "lwip/sockets.h"
#include <strings.h>

#define BASE "http://127.0.0.1:18080"
#define CHECK(x) ESP_ERROR_CHECK((x) ? ESP_OK : ESP_FAIL)

static esp_err_t respond(httpd_req_t *req)
{
    if (!strcmp(req->uri, "/ok"))
        return httpd_resp_sendstr(req, "OK");
    const char *next = (const char *)req->user_ctx;
    if (!next || httpd_resp_set_status(req, "302 Found") || httpd_resp_set_hdr(req, "Location", next))
        return ESP_FAIL;
    return httpd_resp_sendstr(req, "next");
}

#if CONFIG_HTTPD_WS_SUPPORT
static esp_err_t echo(httpd_req_t *req)
{
    if (req->method == HTTP_GET)
        return ESP_OK;
    uint8_t data[32];
    httpd_ws_frame_t frame = {.payload = data};
    if (httpd_ws_recv_frame(req, &frame, sizeof(data)) || frame.type != HTTPD_WS_TYPE_TEXT)
        return ESP_FAIL;
    return httpd_ws_send_frame(req, &frame);
}
#endif

struct response {
    unsigned hops;
    size_t used;
    char data[2];
};

static esp_err_t receive(esp_http_client_event_t *evt)
{
    struct response *r = evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(evt->header_key, "Location"))
        r->hops++;
    if (evt->event_id == HTTP_EVENT_ON_DATA && esp_http_client_get_status_code(evt->client) == 200) {
        if (r->used + evt->data_len <= sizeof(r->data))
            memcpy(r->data + r->used, evt->data, evt->data_len);
        r->used += evt->data_len;
    }
    return ESP_OK;
}

static void redirects(void)
{
    esp_http_client_config_t cfg = {.url = BASE "/ok", .timeout_ms = 5000};
    esp_http_client_handle_t previous = esp_http_client_init(&cfg);
    CHECK(previous);
    ESP_ERROR_CHECK(esp_http_client_perform(previous));
    CHECK(esp_http_client_get_status_code(previous) == 200);
    for (unsigned i = 0; i < 10; i++) {
        // Hold a second keep-alive connection for the first half, then release it.
        if (i == 5)
            ESP_ERROR_CHECK(esp_http_client_cleanup(previous));
        struct response result = {0};
        cfg.url = BASE "/a";
        cfg.event_handler = receive;
        cfg.user_data = &result;
        esp_http_client_handle_t http = esp_http_client_init(&cfg);
        CHECK(http);
        ESP_ERROR_CHECK(esp_http_client_perform(http));
        CHECK(esp_http_client_get_status_code(http) == 200);
        CHECK(result.hops == 3 && result.used == 2 && !memcmp(result.data, "OK", 2));
        ESP_ERROR_CHECK(esp_http_client_cleanup(http));
    }
    puts("Local HTTP PASS 10 x 3 redirects");
}

static void same_port_upgrade(void)
{
    esp_http_client_config_t cfg = {.url = BASE "/ok", .timeout_ms = 2000};
    for (int closed = 0; closed <= 1; ++closed) {
        esp_http_client_handle_t client = esp_http_client_init(&cfg);
        CHECK(client);
        ESP_ERROR_CHECK(esp_http_client_perform(client));
        CHECK(esp_http_client_get_status_code(client) == 200);
        int fd = esp_http_client_get_socket(client);
        CHECK(fd >= 0);
        ESP_ERROR_CHECK(esp_http_client_set_url(client, "/ok"));
        CHECK(esp_http_client_get_socket(client) == fd);
        if (closed)
            ESP_ERROR_CHECK(esp_http_client_close(client));
        // This server only speaks plaintext. A stale TCP transport would succeed.
        ESP_ERROR_CHECK(esp_http_client_set_url(client, "https://127.0.0.1:18080/ok"));
        CHECK(esp_http_client_get_socket(client) < 0);
        CHECK(esp_http_client_open(client, 0) == ESP_ERR_HTTP_CONNECT);
        ESP_ERROR_CHECK(esp_http_client_cleanup(client));
    }
    puts("Local same-port TLS PASS");
}

#if CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
static unsigned attempts;
static int pending(esp_transport_handle_t t, const char *host, int port, int timeout_ms)
{
    CHECK(port == 18080);
    ++attempts;
    return 0; // Still connecting
}

static void custom_retry(void)
{
    esp_transport_handle_t transport = esp_transport_init();
    CHECK(transport);
    ESP_ERROR_CHECK(esp_transport_set_async_connect_func(transport, pending));
    esp_http_client_config_t cfg = {.url = BASE "/ok", .transport = transport, .is_async = true};
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    CHECK(client);
    CHECK(esp_http_client_open(client, 0) == ESP_ERR_HTTP_EAGAIN);
    CHECK(esp_http_client_open(client, 0) == ESP_ERR_HTTP_EAGAIN);
    ESP_ERROR_CHECK(esp_http_client_set_url(client, "https://127.0.0.1:18080/ok"));
    CHECK(esp_http_client_open(client, 0) == ESP_ERR_HTTP_EAGAIN);
    CHECK(attempts == 3);
    ESP_ERROR_CHECK(esp_http_client_cleanup(client));
    ESP_ERROR_CHECK(esp_transport_destroy(transport));
    puts("Local custom retry PASS");
}
#endif

#if CONFIG_HTTPD_WS_SUPPORT
static void exchange(int fd, void *buf, size_t size, bool write)
{
    uint8_t *p = buf;
    while (size) {
        int n = write ? send(fd, p, size, 0) : recv(fd, p, size, 0);
        CHECK(n > 0);
        p += n;
        size -= n;
    }
}

static void websocket(void)
{
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(18080),
                               .sin_addr = {.s_addr = htonl(INADDR_LOOPBACK)}};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    struct timeval timeout = {.tv_sec = 5};
    CHECK(!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    CHECK(!connect(fd, (struct sockaddr *)&addr, sizeof(addr)));
    // Fixed RFC 6455 test vector, used exclusively on loopback.
    char request[] = "GET /ws HTTP/1.1\r\nHost: 127.0.0.1:18080\r\nUpgrade: websocket\r\n"
                     "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    exchange(fd, request, sizeof(request) - 1, true);
    char header[512] = {0};
    size_t len = 0;
    while (!strstr(header, "\r\n\r\n")) {
        CHECK(len + 1 < sizeof(header));
        exchange(fd, header + len++, 1, false);
    }
    CHECK(strstr(header, " 101 ") && strstr(header, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
    uint8_t frame[] = {0x81, 0x82, 1, 2, 3, 4, 'O' ^ 1, 'K' ^ 2}, reply[4];
    exchange(fd, frame, sizeof(frame), true);
    exchange(fd, reply, sizeof(reply), false);
    CHECK(reply[0] == 0x81 && reply[1] == 2 && !memcmp(reply + 2, "OK", 2));
    CHECK(!close(fd));
    puts("Local WebSocket PASS");
}
#endif

void app_main(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 18080;
    cfg.stack_size = 8192;
    cfg.max_open_sockets = 4;
    httpd_handle_t server;
    ESP_ERROR_CHECK(httpd_start(&server, &cfg));
    const httpd_uri_t routes[] = {
        {.uri = "/a", .method = HTTP_GET, .handler = respond, .user_ctx = "/b"},
        {.uri = "/b", .method = HTTP_GET, .handler = respond, .user_ctx = "/c"},
        {.uri = "/c", .method = HTTP_GET, .handler = respond, .user_ctx = "/ok"},
        {.uri = "/ok", .method = HTTP_ANY, .handler = respond},
#if CONFIG_HTTPD_WS_SUPPORT
        {.uri = "/ws", .method = HTTP_GET, .handler = echo, .is_websocket = true},
#endif
    };
    for (unsigned i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i)
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    redirects();
    same_port_upgrade();
#if CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT
    custom_retry();
#endif
#if CONFIG_HTTPD_WS_SUPPORT
    websocket();
#endif
    ESP_ERROR_CHECK(httpd_stop(server));
    ESP_ERROR_CHECK(esp_event_loop_delete_default());
    ESP_ERROR_CHECK(esp_netif_deinit());
    puts("HTTP server stop PASS");
}
