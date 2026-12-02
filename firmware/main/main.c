/*
 * M1 bring-up: init JD79665AA (A1), draw BWRY colour blocks, log full-refresh ms.
 */
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "epd_driver.h"

static const char *TAG = "m1";

static void fill_rect_2bpp(uint8_t *buf, int W, int H,
                           int x0, int y0, int x1, int y1, uint8_t color)
{
    color &= 0x03;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            size_t bi = (size_t)y * (W / 4) + (size_t)(x / 4);
            int shift = 6 - 2 * (x % 4);
            buf[bi] = (uint8_t)((buf[bi] & ~(0x03u << shift)) | (color << shift));
        }
    }
}

static void draw_color_blocks(uint8_t *buf, int W, int H)
{
    /* White background */
    memset(buf, 0x55, (size_t)W / 4 * H); /* 0b01 repeated = white */

    int qw = W / 2;
    int qh = H / 2;
    /* TL black, TR white, BL yellow, BR red */
    fill_rect_2bpp(buf, W, H, 0, 0, qw, qh, EPD_COLOR_BLACK);
    fill_rect_2bpp(buf, W, H, qw, 0, W, qh, EPD_COLOR_WHITE);
    fill_rect_2bpp(buf, W, H, 0, qh, qw, H, EPD_COLOR_YELLOW);
    fill_rect_2bpp(buf, W, H, qw, qh, W, H, EPD_COLOR_RED);

    /* Thin black crosshair so orientation is obvious */
    fill_rect_2bpp(buf, W, H, qw - 2, 0, qw + 2, H, EPD_COLOR_BLACK);
    fill_rect_2bpp(buf, W, H, 0, qh - 2, W, qh + 2, EPD_COLOR_BLACK);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_LOGI(TAG, "eReader M1 bring-up (JD79665AA default A1)");
    ESP_LOGW(TAG, "TEMP: software init candidates (BUSY after PON)");
    ESP_LOGI(TAG, "pins: MOSI=%d SCK=%d CS=%d DC=%d RST=%d BUSY=%d",
             CONFIG_EPD_PIN_MOSI, CONFIG_EPD_PIN_SCK, CONFIG_EPD_PIN_CS,
             CONFIG_EPD_PIN_DC, CONFIG_EPD_PIN_RST, CONFIG_EPD_PIN_BUSY);

    err = epd_init(NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epd_init failed: %s", esp_err_to_name(err));
        return;
    }

    const epd_info_t *info = epd_get_info();
    ESP_LOGI(TAG, "panel %s visible %ux%u, frame %lu bytes",
             info->name, (unsigned)info->width, (unsigned)info->height,
             (unsigned long)info->frame_bytes);

    uint8_t *frame = heap_caps_malloc(info->frame_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!frame) {
        frame = heap_caps_malloc(info->frame_bytes, MALLOC_CAP_8BIT);
    }
    if (!frame) {
        ESP_LOGE(TAG, "frame alloc failed (%lu bytes)", (unsigned long)info->frame_bytes);
        return;
    }

    draw_color_blocks(frame, info->width, info->height);
    ESP_LOGI(TAG, "colour blocks ready; starting full refresh (expect ~15-25 s)");
    ESP_LOGI(TAG, "BUSY level before refresh: %d (0=busy if active-low)",
             epd_busy_level());

    int64_t t0 = esp_timer_get_time();
    err = epd_display_full(frame);
    int64_t elapsed_ms = (esp_timer_get_time() - t0) / 1000;

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "FULL_REFRESH_MS=%lld", (long long)elapsed_ms);
        ESP_LOGI(TAG, "Look at panel: TL black, TR white, BL yellow, BR red");
    } else if (err == ESP_ERR_TIMEOUT) {
        ESP_LOGE(TAG, "BUSY stuck / timeout after %lld ms — likely NFC MCU still on boost board",
                 (long long)elapsed_ms);
    } else {
        ESP_LOGE(TAG, "display failed: %s (elapsed %lld ms)",
                 esp_err_to_name(err), (long long)elapsed_ms);
    }

    free(frame);

    /* Keep logging heartbeat so monitor shows the board is alive */
    while (1) {
        ESP_LOGI(TAG, "idle; last FULL_REFRESH_MS=%lld BUSY=%d",
                 (long long)elapsed_ms, epd_busy_level());
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
