// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>

static inline uint32_t esp_cpu_get_cycle_count(void)
{
    *(volatile uint32_t *)0xe000edfc |= 1U << 24;
    *(volatile uint32_t *)0xe0001000 |= 1U;
    return *(volatile uint32_t *)0xe0001004;
}
static inline int esp_cpu_get_core_id(void) { return 0; }
static inline void esp_cpu_wait_for_intr(void) { __asm__ volatile("wfi" ::: "memory"); }
