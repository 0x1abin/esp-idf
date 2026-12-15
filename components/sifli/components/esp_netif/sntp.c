// SPDX-License-Identifier: Apache-2.0
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <rtthread.h>
#include <string.h>
#include <sys/time.h>
static struct {
    char servers[CONFIG_LWIP_SNTP_MAX_SERVERS][128];
    unsigned count;
    volatile bool stop, running, synced;
} sync_state;
static bool query(const char *name)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *addr;
    if (getaddrinfo(name, "123", &hints, &addr))
        return false;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    uint32_t msg[12] = {0}, token[2];
    esp_fill_random(token, sizeof token);
    memcpy(&msg[10], token, sizeof token);
    ((uint8_t *)msg)[0] = 0x23;
    struct timeval delay = {.tv_sec = 2};
    bool valid = fd >= 0 && !setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &delay, sizeof delay) &&
                 !connect(fd, addr->ai_addr, addr->ai_addrlen) && send(fd, msg, sizeof msg, 0) == sizeof msg &&
                 recv(fd, msg, sizeof msg, 0) == sizeof msg;
    if (fd >= 0)
        closesocket(fd);
    freeaddrinfo(addr);
    uint8_t *hdr = (void *)msg;
    if (!valid || sync_state.stop || memcmp(&msg[6], token, sizeof token) || (hdr[0] & 7) != 4 || (hdr[0] >> 6) == 3 ||
        !hdr[1] || hdr[1] > 15)
        return false;
    struct timeval now = {.tv_sec = (uint32_t)(ntohl(msg[10]) - 2208988800U),
                          .tv_usec = ((uint64_t)ntohl(msg[11]) * 1000000) >> 32};
    return now.tv_sec >= 1577836800 && !settimeofday(&now, NULL);
}
static void run(void *arg)
{
    while (!sync_state.stop) {
        for (unsigned i = 0; i < sync_state.count && !sync_state.stop; i++) {
            if (query(sync_state.servers[i])) {
                sync_state.synced = true;
                break;
            }
        }
        unsigned sleep = sync_state.synced ? 36000 : 20;
        while (sleep-- && !sync_state.stop)
            rt_thread_mdelay(100);
    }
    sync_state.running = false;
}
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *cfg)
{
    if (!cfg || cfg->num_of_servers < 1 || cfg->num_of_servers > CONFIG_LWIP_SNTP_MAX_SERVERS)
        return ESP_ERR_INVALID_ARG;
    if (!cfg->start)
        return ESP_ERR_NOT_SUPPORTED;
    if (sync_state.running)
        return ESP_ERR_INVALID_STATE;
    memset(&sync_state, 0, sizeof sync_state);
    for (int i = 0; i < cfg->num_of_servers; i++) {
        if (!cfg->servers[i] || !cfg->servers[i][0] || strlen(cfg->servers[i]) >= 128)
            return ESP_ERR_INVALID_ARG;
        strcpy(sync_state.servers[i], cfg->servers[i]);
    }
    sync_state.count = cfg->num_of_servers;
    rt_thread_t t = rt_thread_create("sntp", run, NULL, 4096, 20, 10);
    if (!t)
        return ESP_ERR_NO_MEM;
    sync_state.running = true;
    if (rt_thread_startup(t)) {
        sync_state.running = false;
        rt_thread_delete(t);
        return ESP_FAIL;
    }
    return ESP_OK;
}
esp_err_t esp_netif_sntp_sync_wait(TickType_t wait)
{
    rt_tick_t start = rt_tick_get();
    while (sync_state.running && !sync_state.synced) {
        if (rt_tick_get() - start >= wait)
            return ESP_ERR_TIMEOUT;
        rt_thread_mdelay(1);
    }
    return sync_state.synced ? ESP_OK : ESP_ERR_INVALID_STATE;
}
void esp_netif_sntp_deinit(void)
{
    sync_state.stop = true;
    while (sync_state.running)
        rt_thread_mdelay(10);
    sync_state.synced = false;
}
