#pragma once
#include <sys/types.h>
#include <errno.h>
#include "esp_random.h"
static inline ssize_t getrandom(void *buf, size_t size, unsigned flags)
{
    if (flags) {
        errno = EINVAL;
        return -1;
    }
    esp_fill_random(buf, size);
    return size;
}
