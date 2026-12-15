// SPDX-License-Identifier: Apache-2.0
#include "esp_log.h"
#include <rtthread.h>
#include <rthw.h>
#include <string.h>
#include <stdarg.h>
static esp_log_level_t fallback = ESP_LOG_INFO;
static struct {
    char tag[32];
    esp_log_level_t level;
} tags[32];
static struct rt_mutex lock;
static bool ready;
static int init_logging(void)
{
    ready = rt_mutex_init(&lock, "log", RT_IPC_FLAG_PRIO) == RT_EOK;
    return ready ? 0 : -RT_ERROR;
}
INIT_PREV_EXPORT(init_logging);
void esp_log_level_set(const char *tag, esp_log_level_t level)
{
    if (!tag || strlen(tag) >= sizeof tags[0].tag)
        return;
    long irq = rt_hw_interrupt_disable();
    if (!strcmp(tag, "*")) {
        fallback = level;
        memset(tags, 0, sizeof tags);
    } else
        for (unsigned i = 0; i < 32; i++)
            if (!tags[i].tag[0] || !strcmp(tags[i].tag, tag)) {
                strcpy(tags[i].tag, tag);
                tags[i].level = level;
                break;
            }
    rt_hw_interrupt_enable(irq);
}
esp_log_level_t esp_log_level_get(const char *tag)
{
    long irq = rt_hw_interrupt_disable();
    esp_log_level_t level = fallback;
    if (tag)
        for (unsigned i = 0; i < 32 && tags[i].tag[0]; i++)
            if (!strcmp(tags[i].tag, tag)) {
                level = tags[i].level;
                break;
            }
    rt_hw_interrupt_enable(irq);
    return level;
}
void esp_log_write(esp_log_level_t level, const char *tag, const char *fmt, ...)
{
    if (level > esp_log_level_get(tag))
        return;
    bool held = ready && !rt_interrupt_get_nest() && rt_mutex_take(&lock, RT_WAITING_FOREVER) == RT_EOK;
    va_list args;
    va_start(args, fmt);
    if (strstr(fmt, "password:") || strstr(fmt, "password="))
        printf("%s: [credentials omitted]\n", tag);
    else
        vprintf(fmt, args);
    va_end(args);
    if (held)
        rt_mutex_release(&lock);
}
