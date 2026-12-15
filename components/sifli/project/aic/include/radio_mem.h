// Adapted from SiFli-EPD-Platform for IDF board callbacks and PSRAM.
// SPDX-License-Identifier: Apache-2.0
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdbool.h>
void *sf_radio_alloc(size_t);
void *sf_radio_realloc(void *,size_t);
void sf_radio_free(void *);
void sf_radio_supply(bool);
bool sf_radio_off(void);
void sf_radio_bus_connect(void);
