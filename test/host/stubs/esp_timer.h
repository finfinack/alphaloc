// Stands in for ESP-IDF in the host tests, which set the time.
#pragma once
#include <stdint.h>
int64_t esp_timer_get_time(void);
