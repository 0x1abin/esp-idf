// SPDX-License-Identifier: Apache-2.0
#include <mbedtls/platform.h>
#include <mbedtls/platform_time.h>
#include <mbedtls/threading.h>
#include <psa/crypto.h>
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include <rtthread.h>
#include <stdlib.h>

int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t *bits, unsigned char *output, size_t size)
{
    esp_fill_random(output, size);
    *bits = size * 8;
    return 0;
}
mbedtls_ms_time_t mbedtls_ms_time(void) { return esp_timer_get_time() / 1000; }

static int create(rt_mutex_t *m)
{
    *m = rt_mutex_create("tls", RT_IPC_FLAG_PRIO);
    return *m ? 0 : MBEDTLS_ERR_THREADING_MUTEX_ERROR;
}
static void destroy(rt_mutex_t *m) { rt_mutex_delete(*m); }
static int lock(rt_mutex_t *m) { return rt_mutex_take(*m, RT_WAITING_FOREVER) ? MBEDTLS_ERR_THREADING_MUTEX_ERROR : 0; }
static int unlock(rt_mutex_t *m) { return rt_mutex_release(*m) ? MBEDTLS_ERR_THREADING_MUTEX_ERROR : 0; }

// Keep one semaphore per waiting thread. Register before dropping the mutex
// so a signal between unlock and take is retained for this exact waiter.
struct sf_waiter {
    struct rt_semaphore sem;
    struct sf_waiter *next;
};
typedef mbedtls_platform_condition_variable_t condition;
static int init_cond(condition *c)
{
    *c = NULL;
    return 0;
}
static void destroy_cond(condition *c) { RT_ASSERT(!*c); }
static int notify(condition *c, bool all)
{
    rt_enter_critical();
    while (*c) {
        struct sf_waiter *w = *c;
        *c = w->next;
        rt_sem_release(&w->sem);
        if (!all)
            break;
    }
    rt_exit_critical();
    return 0;
}
static int signal_one(condition *c) { return notify(c, false); }
static int broadcast(condition *c) { return notify(c, true); }
static int wait_cond(condition *c, rt_mutex_t *m)
{
    struct sf_waiter waiter;
    if (rt_sem_init(&waiter.sem, "tls_cv", 0, RT_IPC_FLAG_FIFO))
        return MBEDTLS_ERR_THREADING_MUTEX_ERROR;
    rt_enter_critical();
    waiter.next = *c;
    *c = &waiter;
    int rc = unlock(m);
    if (rc)
        *c = waiter.next;
    rt_exit_critical();
    if (!rc) {
        while (rt_sem_take(&waiter.sem, RT_WAITING_FOREVER) != RT_EOK) {
        }
        rc = lock(m);
    }
    rt_sem_detach(&waiter.sem);
    return rc;
}
// Two handshakes also allocate many sub-kilobyte certificate and bignum
// buffers. Keep space in SRAM for RT-Thread stacks, SDMMC DMA and Wi-Fi.
static void *tls_calloc(size_t n, size_t size)
{
    size_t bytes;
    if (__builtin_mul_overflow(n, size, &bytes))
        return NULL;
    void *buffer = heap_caps_aligned_calloc(8, 1, bytes, MALLOC_CAP_SPIRAM);
    return buffer ? buffer : calloc(n, size);
}

void __attribute__((constructor(101))) sf_psa_init(void)
{
    if (mbedtls_platform_set_calloc_free(tls_calloc, heap_caps_free))
        abort();
    mbedtls_threading_set_alt(create, destroy, lock, unlock, init_cond, destroy_cond, signal_one, broadcast, wait_cond);
    if (psa_crypto_init() != PSA_SUCCESS)
        abort();
}
