// SPDX-License-Identifier: Apache-2.0
#include "esp_chip_info.h"
#include <rthw.h>
#include "sifli_board.h"
#include <rtthread.h>
#include <bf0_hal.h>
#include <drv_flash.h>
#include <ptab.h>
#include <string.h>
#include "esp_system.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

extern void app_main(void);
extern void drv_reboot(void);
extern char __RW_PSRAM_NON_RET_end__[];
static struct rt_memheap external;
static bool ready;

static int init_psram_heap(void)
{
    uintptr_t base = ((uintptr_t)__RW_PSRAM_NON_RET_end__ + 31) & ~31U;
    uintptr_t end = PSRAM_DATA_START_ADDR + PSRAM_DATA_SIZE;
    if (base < PSRAM_DATA_START_ADDR || base >= end) {
        return -RT_ERROR;
    }
    ready = rt_memheap_init(&external, "idf_ext", (void *)base, end - base) == RT_EOK;
    return ready ? RT_EOK : -RT_ERROR;
}
INIT_PREV_EXPORT(init_psram_heap);

static void run_app(void *arg)
{
    sifli_board_init();
    app_main();
}

int main(void)
{
    if (xTaskCreate(run_app, "main", CONFIG_ESP_MAIN_TASK_STACK_SIZE, NULL, 1, NULL) != pdPASS) {
        abort();
    }
    return 0;
}

void esp_restart(void)
{
    fflush(stdout);
    drv_reboot();
    abort();
}

const char *esp_get_idf_version(void) { return IDF_VER; }

void esp_chip_info(esp_chip_info_t *info)
{
    *info = (esp_chip_info_t){.model = CHIP_SF32LB57,
                              .cores = 1,
                              .features = CHIP_FEATURE_EMB_FLASH | CHIP_FEATURE_EMB_PSRAM,
                              .revision = __HAL_SYSCFG_GET_REVID()};
}

esp_err_t esp_flash_get_size(esp_flash_t *chip, uint32_t *size)
{
    if (chip || !size) {
        return ESP_ERR_INVALID_ARG;
    }
    int bytes = rt_flash_get_total_size(HCPU_FLASH_CODE_START_ADDR);
    if (bytes <= 0) {
        return ESP_FAIL;
    }
    *size = bytes;
    return ESP_OK;
}

static bool supported(uint32_t caps)
{
    return !(caps & ~(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT | MALLOC_CAP_8BIT | MALLOC_CAP_32BIT |
                      MALLOC_CAP_SPIRAM)) &&
           (!(caps & MALLOC_CAP_SPIRAM) || (ready && !(caps & (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA))));
}

static bool in_psram(void *p)
{
    return (uintptr_t)p >= PSRAM_DATA_START_ADDR && (uintptr_t)p < PSRAM_DATA_START_ADDR + PSRAM_DATA_SIZE;
}

void *heap_caps_malloc(size_t size, uint32_t caps)
{
    if (!supported(caps) || !size || size > PSRAM_DATA_SIZE) {
        return NULL;
    }
    return (caps & MALLOC_CAP_SPIRAM) ? rt_memheap_alloc(&external, size) : malloc(size);
}

void *heap_caps_calloc(size_t n, size_t size, uint32_t caps)
{
    if (__builtin_mul_overflow(n, size, &size)) {
        return NULL;
    }
    void *p = heap_caps_malloc(size, caps);
    return p ? memset(p, 0, size) : NULL;
}

struct aligned_block {
    struct aligned_block *next;
    void *pointer;
    size_t bytes;
};
static struct aligned_block *aligned;
static struct aligned_block *lookup(void *p, bool remove)
{
    long irq = rt_hw_interrupt_disable();
    struct aligned_block **link = &aligned;
    while (*link && (*link)->pointer != p)
        link = &(*link)->next;
    struct aligned_block *block = *link;
    if (block && remove)
        *link = block->next;
    rt_hw_interrupt_enable(irq);
    return block;
}
void *heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps)
{
    if (!size || !alignment || (alignment & (alignment - 1)) || alignment > PSRAM_DATA_SIZE || size > PSRAM_DATA_SIZE)
        return NULL;
    struct aligned_block *block = heap_caps_malloc(size + alignment - 1 + sizeof(*block), caps);
    if (!block)
        return NULL;
    block->pointer = (void *)(((uintptr_t)(block + 1) + alignment - 1) & ~(alignment - 1));
    block->bytes = size;
    long irq = rt_hw_interrupt_disable();
    block->next = aligned;
    aligned = block;
    rt_hw_interrupt_enable(irq);
    return block->pointer;
}
void *heap_caps_aligned_calloc(size_t alignment, size_t n, size_t size, uint32_t caps)
{
    if (__builtin_mul_overflow(n, size, &size))
        return NULL;
    void *p = heap_caps_aligned_alloc(alignment, size, caps);
    return p ? memset(p, 0, size) : NULL;
}
void heap_caps_free(void *p)
{
    if (!p)
        return;
    struct aligned_block *b = lookup(p, true);
    if (b)
        p = b;
    if (in_psram(p)) {
        rt_memheap_free(p);
    } else {
        free(p);
    }
}

void *heap_caps_realloc(void *p, size_t size, uint32_t caps)
{
    if (!p) {
        return heap_caps_malloc(size, caps);
    }
    if (!size) {
        heap_caps_free(p);
        return NULL;
    }
    struct aligned_block *b = lookup(p, false);
    if (b) {
        void *q = heap_caps_malloc(size, caps);
        if (q) {
            memcpy(q, p, b->bytes < size ? b->bytes : size);
            heap_caps_free(p);
        }
        return q;
    }
    if (!supported(caps) || in_psram(p) != !!(caps & MALLOC_CAP_SPIRAM) || size > PSRAM_DATA_SIZE) {
        return NULL;
    }
    return in_psram(p) ? rt_memheap_realloc(&external, p, size) : realloc(p, size);
}

static size_t available(uint32_t caps, bool minimum)
{
    if (!supported(caps)) {
        return 0;
    }
    if (caps & MALLOC_CAP_SPIRAM) {
        return minimum ? external.pool_size - external.max_used_size : external.available_size;
    }
    rt_uint32_t total, used, peak;
    rt_memory_info(&total, &used, &peak);
    return total - (minimum ? peak : used);
}

size_t heap_caps_get_free_size(uint32_t caps) { return available(caps, false); }
size_t heap_caps_get_minimum_free_size(uint32_t caps) { return available(caps, true); }
uint32_t esp_get_free_heap_size(void) { return available(MALLOC_CAP_DEFAULT, false); }
uint32_t esp_get_minimum_free_heap_size(void) { return available(MALLOC_CAP_DEFAULT, true); }

void _esp_error_check_failed_without_abort(esp_err_t rc, const char *file, int line, const char *fn, const char *expr)
{
    printf("%s:%d %s: %s: %s (0x%x)\n", file, line, fn, expr, esp_err_to_name(rc), rc);
}

void _esp_error_check_failed(esp_err_t rc, const char *file, int line, const char *fn, const char *expr)
{
    _esp_error_check_failed_without_abort(rc, file, line, fn, expr);
    abort();
}

#ifdef BSP_USING_SDMMC1
void *sf_radio_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
void *sf_radio_realloc(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }
void sf_radio_free(void *p) { heap_caps_free(p); }
void sf_radio_supply(bool on)
{
    const sifli_slot_t *slot = sifli_wifi_slot();
    if (slot)
        slot->supply(on);
}
void sf_radio_bus_connect(void)
{
    const sifli_slot_t *slot = sifli_wifi_slot();
    if (slot)
        slot->bus_connect();
}
bool sf_radio_off(void)
{
    const sifli_slot_t *slot = sifli_wifi_slot();
    return slot && slot->off();
}
#endif

#include "esp_random.h"
void esp_fill_random(void *out, size_t size)
{
    RNG_HandleTypeDef rng = {.Instance = TRNG};
    if (!out && size)
        abort();
    rt_enter_critical();
    if (HAL_RNG_Init(&rng) != HAL_OK)
        abort();
    uint32_t word;
    if (HAL_RNG_Generate(&rng, &word, 1) != HAL_OK)
        abort();
    while (size) {
        if (HAL_RNG_Generate(&rng, &word, 0) != HAL_OK)
            abort();
        size_t n = size < 4 ? size : 4;
        memcpy(out, &word, n);
        out = (uint8_t *)out + n;
        size -= n;
    }
    HAL_RNG_DeInit(&rng);
    rt_exit_critical();
}
uint32_t esp_random(void)
{
    uint32_t n;
    esp_fill_random(&n, sizeof n);
    return n;
}

#include <sys/time.h>
#include "esp_timer.h"
static int64_t epoch_us;
int __wrap_gettimeofday(struct timeval *tv, void *zone)
{
    long irq = rt_hw_interrupt_disable();
    int64_t us = epoch_us + esp_timer_get_time();
    rt_hw_interrupt_enable(irq);
    tv->tv_sec = us / 1000000;
    tv->tv_usec = us % 1000000;
    return 0;
}
time_t __wrap_time(time_t *out)
{
    struct timeval now;
    __wrap_gettimeofday(&now, NULL);
    if (out)
        *out = now.tv_sec;
    return now.tv_sec;
}
int __wrap_settimeofday(const struct timeval *tv, const void *zone)
{
    if (!tv || tv->tv_usec < 0 || tv->tv_usec >= 1000000)
        return -1;
    long irq = rt_hw_interrupt_disable();
    epoch_us = (int64_t)tv->tv_sec * 1000000 + tv->tv_usec - esp_timer_get_time();
    rt_hw_interrupt_enable(irq);
    return 0;
}
#include <bf0_hal_pmu.h>
static esp_reset_reason_t reason;
static int read_boot_reason(void)
{
    PMU_BootModeTypeDef mode;
    uint32_t source;
    if (HAL_PMU_CheckBootMode(&mode, &source) == HAL_OK)
        reason = mode == PMU_REBOOT_BOOT ? ESP_RST_SW : mode == PMU_COLD_BOOT ? ESP_RST_POWERON : ESP_RST_DEEPSLEEP;
    return RT_EOK;
}
INIT_PREV_EXPORT(read_boot_reason);
esp_reset_reason_t esp_reset_reason(void) { return reason; }
// RT-Thread small_mem metadata prefix in the pinned SDK. Header size is
// queried at runtime because enabling allocation tracing extends it.
extern rt_uint32_t rt_mem_tail(void);
extern rt_uint32_t rt_mem_header_size(void);
struct small_block {
    uint16_t magic, used;
    struct small_block *next, *prev;
};
static void account(multi_heap_info_t *info, bool used, size_t size)
{
    if (used) {
        info->allocated_blocks++;
        info->total_allocated_bytes += size;
    } else {
        info->free_blocks++;
        info->total_free_bytes += size;
        if (size > info->largest_free_block)
            info->largest_free_block = size;
    }
    info->total_blocks++;
}
void heap_caps_get_info(multi_heap_info_t *info, uint32_t caps)
{
    if (!info)
        return;
    *info = (multi_heap_info_t){0};
    if (!supported(caps))
        return;
    rt_enter_critical();
    info->minimum_free_bytes = available(caps, true);
    if (caps & MALLOC_CAP_SPIRAM) {
        struct rt_memheap_item *item = external.block_list;
        while (item->next != external.block_list) {
            size_t size = (uintptr_t)item->next - (uintptr_t)item - RT_ALIGN(sizeof(*item), RT_ALIGN_SIZE);
            account(info, item->magic & 1, size);
            item = item->next;
        }
    } else {
        uintptr_t end = rt_mem_tail();
        size_t header = RT_ALIGN(rt_mem_header_size(), RT_ALIGN_SIZE);
        for (struct small_block *p = (void *)rt_mem_base(); (uintptr_t)p < end; p = p->next) {
            if ((uintptr_t)p->next > end || (uintptr_t)p->next < (uintptr_t)p + header)
                break;
            account(info, p->used & 1, (uintptr_t)p->next - (uintptr_t)p - header);
        }
    }
    rt_exit_critical();
}
size_t heap_caps_get_largest_free_block(uint32_t caps)
{
    multi_heap_info_t info;
    heap_caps_get_info(&info, caps);
    return info.largest_free_block;
}
size_t heap_caps_get_total_size(uint32_t caps)
{
    if (!supported(caps))
        return 0;
    if (caps & MALLOC_CAP_SPIRAM)
        return external.pool_size;
    rt_uint32_t total, used, peak;
    rt_memory_info(&total, &used, &peak);
    return total;
}
#include "esp_mac.h"
extern esp_err_t sf_wifi_sta_mac(uint8_t *) __attribute__((weak));
esp_err_t esp_read_mac(uint8_t *mac, esp_mac_type_t type)
{
    if (!mac)
        return ESP_ERR_INVALID_ARG;
    if (type == ESP_MAC_WIFI_STA)
        return sf_wifi_sta_mac ? sf_wifi_sta_mac(mac) : ESP_ERR_NOT_SUPPORTED;
    if (type != ESP_MAC_BASE)
        return ESP_ERR_NOT_SUPPORTED;
    uint8_t uid[16];
    if (rt_flash_get_uid(HCPU_FLASH_CODE_START_ADDR, uid, 16) < 6)
        return ESP_FAIL;
    memcpy(mac, uid, 6);
    mac[0] = (mac[0] & 0xfc) | 2;
    return ESP_OK;
}
