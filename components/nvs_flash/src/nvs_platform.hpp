/*
 * SPDX-FileCopyrightText: 2015-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "esp_err.h"
#ifndef LINUX_TARGET
#include <sys/lock.h>
#endif

namespace nvs
{
    class Lock
    {
    public:
        Lock();
        ~Lock();
        static esp_err_t init();
        static void uninit();
#if !defined(LINUX_TARGET) && !defined(CONFIG_IDF_TARGET_SF32LB57)
    private:
        static _lock_t mSemaphore;
#endif
    };
} // namespace nvs
