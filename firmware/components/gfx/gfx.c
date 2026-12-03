#include "gfx.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "qrcode.h"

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

esp_err_t gfx_blit_frame(gfx_t *g, const uint8_t *src, size_t len)
{
    if (!g || !g->buf || !src || len != GFX_FRAME_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(g->buf, src, GFX_FRAME_BYTES);
    return ESP_OK;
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

static void draw_dashed_span_h(gfx_t *g, int x, int y, int w, uint8_t color, int dash, int gap)
{
    if (dash < 1) {
        dash = 1;
    }
    if (gap < 1) {
        gap = 1;
    }
    int i = 0;
    while (i < w) {
        int run = dash;
        if (i + run > w) {
            run = w - i;
        }
        gfx_draw_hline(g, x + i, y, run, color);
        i += run + gap;
    }
}

static void draw_dashed_span_v(gfx_t *g, int x, int y, int h, uint8_t color, int dash, int gap)
{
    if (dash < 1) {
        dash = 1;
    }
    if (gap < 1) {
        gap = 1;
    }
    int i = 0;
    while (i < h) {
        int run = dash;
        if (i + run > h) {
            run = h - i;
        }
        gfx_draw_vline(g, x, y + i, run, color);
        i += run + gap;
    }
}

void gfx_draw_dashed_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color, int dash, int gap)
{
    if (!g || w <= 0 || h <= 0) {
        return;
    }
    draw_dashed_span_h(g, x, y, w, color, dash, gap);
    draw_dashed_span_h(g, x, y + h - 1, w, color, dash, gap);
    draw_dashed_span_v(g, x, y, h, color, dash, gap);
    draw_dashed_span_v(g, x + w - 1, y, h, color, dash, gap);
}

typedef struct {
    gfx_t *g;
    int x;
    int y;
    int module_px;
    int side_px;
} qr_draw_ctx_t;

static qr_draw_ctx_t s_qr_draw;

static void qr_display_cb(esp_qrcode_handle_t qrcode)
{
    if (!s_qr_draw.g || s_qr_draw.module_px <= 0) {
        s_qr_draw.side_px = -1;
        return;
    }
    int n = esp_qrcode_get_size(qrcode);
    if (n <= 0) {
        s_qr_draw.side_px = -1;
        return;
    }
    const int m = s_qr_draw.module_px;
    for (int yy = 0; yy < n; yy++) {
        for (int xx = 0; xx < n; xx++) {
            if (esp_qrcode_get_module(qrcode, xx, yy)) {
                gfx_fill_rect(s_qr_draw.g, s_qr_draw.x + xx * m, s_qr_draw.y + yy * m, m, m,
                              EPD_COLOR_BLACK);
            }
        }
    }
    s_qr_draw.side_px = n * m;
}

int gfx_draw_qrcode(gfx_t *g, int x, int y, int module_px, const char *text)
{
    if (!g || !text || module_px <= 0) {
        return -1;
    }
    s_qr_draw.g = g;
    s_qr_draw.x = x;
    s_qr_draw.y = y;
    s_qr_draw.module_px = module_px;
    s_qr_draw.side_px = -1;

    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func = qr_display_cb;
    cfg.max_qrcode_version = 8;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
    if (esp_qrcode_generate(&cfg, text) != ESP_OK) {
        return -1;
    }
    return s_qr_draw.side_px;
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

esp_err_t gfx_flush_region_fast(const gfx_t *g, int x, int y, int w, int h)
{
    if (!g || !g->buf || w <= 0 || h <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > g->w) {
        w = g->w - x;
    }
    if (y + h > g->h) {
        h = g->h - y;
    }
    if (w <= 0 || h <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * Portrait (lx,ly) → panel (px,py) = (ly, GFX_W-1-lx).
     * Panel window: px=y..y+h-1, py=(GFX_W-x-w)..(GFX_W-1-x).
     * epd_display_partial_fast needs panel_w multiple of 4.
     */
    int px = y;
    int pw = h;
    int py = GFX_W - x - w;
    int ph = w;
    if (pw & 3) {
        int grow = 4 - (pw & 3);
        if (px + pw + grow <= EPD_VISIBLE_W) {
            pw += grow;
        } else if (px >= grow) {
            px -= grow;
            pw += grow;
        } else {
            pw &= ~3;
        }
    }
    if (pw <= 0 || ph <= 0 || px < 0 || py < 0 ||
        px + pw > EPD_VISIBLE_W || py + ph > EPD_VISIBLE_H) {
        ESP_LOGW(TAG, "region_fast clip fail logical=%d,%d %dx%d → panel=%d,%d %dx%d",
                 x, y, w, h, px, py, pw, ph);
        return ESP_ERR_INVALID_ARG;
    }

    size_t nbytes = (size_t)pw * (size_t)ph / 4;
    uint8_t *win = heap_caps_malloc(nbytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!win) {
        win = heap_caps_malloc(nbytes, MALLOC_CAP_8BIT);
    }
    if (!win) {
        return ESP_ERR_NO_MEM;
    }
    memset(win, 0x55, nbytes); /* white */

    const int row_bytes = pw / 4;
    for (int j = 0; j < ph; j++) {
        int panel_y = py + j;
        int lx = GFX_W - 1 - panel_y;
        uint8_t *dst = win + (size_t)j * (size_t)row_bytes;
        for (int i = 0; i < pw; i++) {
            int panel_x = px + i;
            int ly = panel_x;
            uint8_t c = gfx_get_pixel(g, lx, ly);
            int shift = 6 - 2 * (i % 4);
            dst[i / 4] = (uint8_t)((dst[i / 4] & ~(0x03u << shift)) | ((c & 0x03) << shift));
        }
    }

    esp_err_t err = epd_display_partial_fast(px, py, pw, ph, win);
    free(win);
    return err;
}
