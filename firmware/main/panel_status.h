#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Full-refresh a short ASCII status page on the e-ink panel.
 * Uses a tiny 5x7 font (Latin only). Full refresh is slow — call sparingly.
 */
esp_err_t panel_status_show(const char *line1, const char *line2, const char *line3);

#ifdef __cplusplus
}
#endif
