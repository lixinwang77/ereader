/* Host stand-in: the SD card is compiled out in the host test (sdkconfig.h). */
#pragma once
#include <stdint.h>
#include "esp_err.h"
static inline esp_err_t esp_vfs_fat_info(const char *base, uint64_t *total, uint64_t *free_b)
{
    (void)base;
    *total = 0;
    *free_b = 0;
    return ESP_FAIL;
}
