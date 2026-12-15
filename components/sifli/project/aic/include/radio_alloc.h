// Adapted from SiFli-EPD-Platform for IDF board callbacks and PSRAM.
// SPDX-License-Identifier: Apache-2.0
/* SPDX-License-Identifier: Apache-2.0 */
#ifndef SF_WLAN_ALLOC_H
#define SF_WLAN_ALLOC_H

#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "radio_mem.h"

/* Applied only to the official Wi-Fi port. Keep RT objects and thread stacks
 * on the native allocator; payloads and driver workspaces share RAM1. The SDK
 * SDIO driver retains its DMA alignment and cache-maintenance path. */
static inline void *sf_wlan_malloc(size_t bytes)
{
    return sf_radio_alloc(bytes);
}

static inline void *sf_wlan_calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size) return NULL;
    size_t bytes = count * size;
    void *memory = sf_wlan_malloc(bytes);
    if (memory) memset(memory, 0, bytes);
    return memory;
}

static inline void *sf_wlan_realloc(void *memory, size_t bytes)
{
    return sf_radio_realloc(memory, bytes);
}

#define malloc sf_wlan_malloc
#define calloc sf_wlan_calloc
#define realloc sf_wlan_realloc
#define free sf_radio_free
#endif
