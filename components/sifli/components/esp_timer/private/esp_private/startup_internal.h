#pragma once
#include "esp_err.h"
// RT-Thread initialization stages, before C++ constructors and before the app.
#define SF_INIT_CORE ".rti_fn.24"
#define SF_INIT_SECONDARY ".rti_fn.65"
#define ESP_SYSTEM_INIT_FN(fn, stage, cores, priority)                                                                 \
    static esp_err_t fn(void);                                                                                         \
    static esp_err_t (*const init_##fn)(void) __attribute__((used, section(SF_INIT_##stage))) = fn;                    \
    static esp_err_t fn(void)
