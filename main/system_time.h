#pragma once

#include <stdint.h>
#include "esp_err.h"

esp_err_t system_time_init(void);
// UTC Unix milliseconds for an uptime in this boot, or zero before sync.
int64_t system_time_at_ms(int64_t uptime_ms);
int64_t system_time_now_ms(void);
