// Adapted from SiFli-EPD-Platform for IDF board callbacks and PSRAM.
// SPDX-License-Identifier: Apache-2.0
#ifndef SF_WLAN_LOG_H
#define SF_WLAN_LOG_H

#include <stdbool.h>

/* AIC SDK logs start at WARN; verbose enables compiled-in INFO/VRB logs. */
void wlan_log_set_verbose(bool verbose);

#endif
