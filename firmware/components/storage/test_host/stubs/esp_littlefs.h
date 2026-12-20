/* Host stand-in: the "partitions" are plain folders that the test creates. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
typedef struct {
    const char *base_path;
    const char *partition_label;
    bool format_if_mount_failed;
    bool dont_mount;
} esp_vfs_littlefs_conf_t;
static inline esp_err_t esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t *c)
{
    (void)c;
    return ESP_OK;
}
static inline esp_err_t esp_littlefs_info(const char *label, size_t *total, size_t *used)
{
    (void)label;
    *total = (size_t)1 << 30;
    *used = 0;
    return ESP_OK;
}
