// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
void esp_fill_random(void *, size_t);
uint32_t esp_random(void);
#ifdef __cplusplus
}
#endif
