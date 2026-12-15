// SPDX-License-Identifier: Apache-2.0
#pragma once
#include_next <sys/time.h>
#ifdef __cplusplus
extern "C" {
#endif
struct timezone;
int settimeofday(const struct timeval *, const struct timezone *);
#ifdef __cplusplus
}
#endif
