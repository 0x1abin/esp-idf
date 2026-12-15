#pragma once
#include <inttypes.h>
#include <stdio.h>
#include "esp_err.h"
#include "esp_attr.h"
typedef enum {
    ESP_LOG_NONE,
    ESP_LOG_ERROR,
    ESP_LOG_WARN,
    ESP_LOG_INFO,
    ESP_LOG_DEBUG,
    ESP_LOG_VERBOSE
} esp_log_level_t;
#ifdef __cplusplus
extern "C" {
#endif
void esp_log_level_set(const char *, esp_log_level_t);
esp_log_level_t esp_log_level_get(const char *);
void esp_log_write(esp_log_level_t, const char *, const char *, ...) __attribute__((format(printf, 3, 4)));
#ifdef __cplusplus
}
#endif
#define ESP_LOG_LEVEL_LOCAL(level, tag, fmt, ...)                                                                      \
    do {                                                                                                               \
        if ((level) <= esp_log_level_get(tag))                                                                         \
            esp_log_write(level, tag, "%s: " fmt "\n", tag, ##__VA_ARGS__);                                            \
    } while (0)
#define ESP_LOGE(...) ESP_LOG_LEVEL_LOCAL(ESP_LOG_ERROR, __VA_ARGS__)
#define ESP_LOGW(...) ESP_LOG_LEVEL_LOCAL(ESP_LOG_WARN, __VA_ARGS__)
#define ESP_LOGI(...) ESP_LOG_LEVEL_LOCAL(ESP_LOG_INFO, __VA_ARGS__)
#define ESP_LOGD(...) ESP_LOG_LEVEL_LOCAL(ESP_LOG_DEBUG, __VA_ARGS__)
#define ESP_LOGV(...) ESP_LOG_LEVEL_LOCAL(ESP_LOG_VERBOSE, __VA_ARGS__)
#define ESP_LOG_ATTR_TAG(name, value) static const char *const name = value
#define ESP_EARLY_LOGE ESP_LOGE
#define ESP_LOG_LEVEL ESP_LOG_LEVEL_LOCAL
static inline void sf_log_hex(const char *tag, const void *buffer, size_t len, esp_log_level_t level)
{
    const unsigned char *p = (const unsigned char *)buffer;
    if (level > esp_log_level_get(tag))
        return;
    while (len) {
        char line[49];
        size_t n = len > 16 ? 16 : len;
        for (size_t i = 0; i < n; i++)
            snprintf(line + i * 3, 4, "%02x ", p[i]);
        esp_log_write(level, tag, "%s: %s\n", tag, line);
        len -= n;
        p += n;
    }
}
#define ESP_LOG_BUFFER_HEXDUMP sf_log_hex
#define ESP_LOG_BUFFER_HEX(t, p, n) sf_log_hex(t, p, n, ESP_LOG_INFO)
