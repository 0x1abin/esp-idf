// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_netif.h"

bool lan_ready(void);
void lan_watch_join(void);
void lan_finish_join(bool connected, unsigned round, unsigned attempt, bool associated);
void lan_prepare(unsigned round, const esp_netif_ip_info_t *ip);
esp_err_t lan_worker(unsigned round, unsigned worker, unsigned *attempts);
