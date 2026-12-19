/* Panel calls made by gfx.c's flush functions; the host test never flushes. */
#include "epd_driver.h"

esp_err_t epd_display_full(const uint8_t *frame)
{
    (void)frame;
    return ESP_OK;
}

esp_err_t epd_display_fast(const uint8_t *frame)
{
    (void)frame;
    return ESP_OK;
}

esp_err_t epd_display_partial_fast(int x, int y, int w, int h, const uint8_t *data)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)data;
    return ESP_OK;
}

void epd_fast_cancel_warmup(void)
{
}

void epd_perf_note(epd_perf_stage_t stage, int64_t us)
{
    (void)stage;
    (void)us;
}
