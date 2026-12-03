#include "gfx.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "gfx";

esp_err_t gfx_create(gfx_t *g)
{
    if (!g) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(g, 0, sizeof(*g));
    g->w = GFX_W;
    g->h = GFX_H;
    g->buf = heap_caps_malloc(GFX_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!g->buf) {
        g->buf = heap_caps_malloc(GFX_FRAME_BYTES, MALLOC_CAP_8BIT);
    }
    if (!g->buf) {
        ESP_LOGE(TAG, "alloc %u failed", (unsigned)GFX_FRAME_BYTES);
        return ESP_ERR_NO_MEM;
    }
    gfx_clear(g, EPD_COLOR_WHITE);
    return ESP_OK;
}

void gfx_destroy(gfx_t *g)
{
    if (!g) {
        return;
    }
    free(g->buf);
    g->buf = NULL;
}

void gfx_clear(gfx_t *g, uint8_t color)
{
    if (!g || !g->buf) {
        return;
    }
    uint8_t c = color & 0x03;
    uint8_t b = (uint8_t)((c << 6) | (c << 4) | (c << 2) | c);
    memset(g->buf, b, GFX_FRAME_BYTES);
}

void gfx_set_pixel(gfx_t *g, int x, int y, uint8_t color)
{
    if (!g || !g->buf || x < 0 || y < 0 || x >= g->w || y >= g->h) {
        return;
    }
    size_t bi = (size_t)y * (g->w / 4) + (size_t)(x / 4);
    int shift = 6 - 2 * (x % 4);
    g->buf[bi] = (uint8_t)((g->buf[bi] & ~(0x03u << shift)) | ((color & 0x03) << shift));
}

uint8_t gfx_get_pixel(const gfx_t *g, int x, int y)
{
    if (!g || !g->buf || x < 0 || y < 0 || x >= g->w || y >= g->h) {
        return EPD_COLOR_WHITE;
    }
    size_t bi = (size_t)y * (g->w / 4) + (size_t)(x / 4);
    int shift = 6 - 2 * (x % 4);
    return (uint8_t)((g->buf[bi] >> shift) & 0x03);
}

void gfx_fill_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color)
{
    if (!g || w <= 0 || h <= 0) {
        return;
    }
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            gfx_set_pixel(g, xx, yy, color);
        }
    }
}

void gfx_draw_hline(gfx_t *g, int x, int y, int w, uint8_t color)
{
    for (int i = 0; i < w; i++) {
        gfx_set_pixel(g, x + i, y, color);
    }
}

void gfx_draw_vline(gfx_t *g, int x, int y, int h, uint8_t color)
{
    for (int i = 0; i < h; i++) {
        gfx_set_pixel(g, x, y + i, color);
    }
}

void gfx_draw_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    gfx_draw_hline(g, x, y, w, color);
    gfx_draw_hline(g, x, y + h - 1, w, color);
    gfx_draw_vline(g, x, y, h, color);
    gfx_draw_vline(g, x + w - 1, y, h, color);
}

void gfx_invert_rect(gfx_t *g, int x, int y, int w, int h)
{
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            uint8_t c = gfx_get_pixel(g, xx, yy);
            if (c == EPD_COLOR_BLACK) {
                gfx_set_pixel(g, xx, yy, EPD_COLOR_WHITE);
            } else if (c == EPD_COLOR_WHITE) {
                gfx_set_pixel(g, xx, yy, EPD_COLOR_BLACK);
            }
        }
    }
}

static esp_err_t gfx_flush_mode(const gfx_t *g, bool use_fast)
{
    if (!g || !g->buf) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t *panel = heap_caps_malloc(EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!panel) {
        panel = heap_caps_malloc(EPD_FRAME_BYTES, MALLOC_CAP_8BIT);
    }
    if (!panel) {
        return ESP_ERR_NO_MEM;
    }
    memset(panel, 0x55, EPD_FRAME_BYTES);

    /*
     * 90° CW: panel(px,py) = (ly, GFX_W-1-lx)
     * Process logical rows; pack panel columns along py for each px=ly.
     */
    const int row_bytes = GFX_W / 4;
    for (int ly = 0; ly < GFX_H; ly++) {
        const uint8_t *src = g->buf + (size_t)ly * row_bytes;
        int px = ly;
        for (int lx = 0; lx < GFX_W; lx++) {
            int py = GFX_W - 1 - lx;
            uint8_t c = (src[lx / 4] >> (6 - 2 * (lx % 4))) & 0x03;
            size_t bi = (size_t)py * (EPD_VISIBLE_W / 4) + (size_t)(px / 4);
            int shift = 6 - 2 * (px % 4);
            panel[bi] = (uint8_t)((panel[bi] & ~(0x03u << shift)) | (c << shift));
        }
    }

    esp_err_t err = use_fast ? epd_display_fast(panel) : epd_display_full(panel);
    free(panel);
    return err;
}

esp_err_t gfx_flush(const gfx_t *g)
{
    return gfx_flush_mode(g, true);
}

esp_err_t gfx_flush_fast(const gfx_t *g)
{
    return gfx_flush_mode(g, true);
}

esp_err_t gfx_flush_full(const gfx_t *g)
{
    return gfx_flush_mode(g, false);
}
