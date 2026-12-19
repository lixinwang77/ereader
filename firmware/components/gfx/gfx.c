#include "gfx.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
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

/* Clip a rect to the canvas; false when nothing is left. */
static bool clip_rect(const gfx_t *g, int *x, int *y, int *w, int *h)
{
    if (*x < 0) {
        *w += *x;
        *x = 0;
    }
    if (*y < 0) {
        *h += *y;
        *y = 0;
    }
    if (*x + *w > g->w) {
        *w = g->w - *x;
    }
    if (*y + *h > g->h) {
        *h = g->h - *y;
    }
    return *w > 0 && *h > 0;
}

/*
 * Byte-wise span fill: partial first / last byte by mask, whole bytes in
 * between by memset. Used for clears, opaque glyph cells and lines; the old
 * per-pixel loop was a large part of the ~320 ms page render.
 */
void gfx_fill_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color)
{
    if (!g || !g->buf || !clip_rect(g, &x, &y, &w, &h)) {
        return;
    }
    const uint8_t c = color & 0x03;
    const uint8_t pat = (uint8_t)(c * 0x55);
    const int row_bytes = g->w / 4;
    const int x1 = x + w; /* exclusive */
    const int b0 = x / 4;
    const int b1 = (x1 - 1) / 4;
    /* Masks of the pixels covered in the first / last byte (MSB = left). */
    const uint8_t m0 = (uint8_t)(0xFFu >> (2 * (x & 3)));
    const uint8_t m1 = (uint8_t)(0xFFu << (2 * (3 - ((x1 - 1) & 3))));
    for (int yy = y; yy < y + h; yy++) {
        uint8_t *row = g->buf + (size_t)yy * row_bytes;
        if (b0 == b1) {
            const uint8_t m = m0 & m1;
            row[b0] = (uint8_t)((row[b0] & ~m) | (pat & m));
            continue;
        }
        row[b0] = (uint8_t)((row[b0] & ~m0) | (pat & m0));
        if (b1 - b0 > 1) {
            memset(row + b0 + 1, pat, (size_t)(b1 - b0 - 1));
        }
        row[b1] = (uint8_t)((row[b1] & ~m1) | (pat & m1));
    }
}

void gfx_draw_hline(gfx_t *g, int x, int y, int w, uint8_t color)
{
    gfx_fill_rect(g, x, y, w, 1, color);
}

void gfx_draw_vline(gfx_t *g, int x, int y, int h, uint8_t color)
{
    gfx_fill_rect(g, x, y, 1, h, color);
}

void gfx_draw_bitmap1(gfx_t *g, int x, int y, const uint8_t *bits, int w, int h, int row_bytes,
                      uint8_t color)
{
    if (!g || !g->buf || !bits || w <= 0 || h <= 0) {
        return;
    }
    /* Clip once, then write pixels without per-pixel bounds checks. */
    int sx0 = 0, sy0 = 0;
    int cx = x, cy = y, cw = w, ch = h;
    if (!clip_rect(g, &cx, &cy, &cw, &ch)) {
        return;
    }
    sx0 = cx - x;
    sy0 = cy - y;
    const uint8_t c = color & 0x03;
    const int dst_stride = g->w / 4;
    for (int r = 0; r < ch; r++) {
        const uint8_t *src = bits + (size_t)(sy0 + r) * row_bytes;
        uint8_t *dst = g->buf + (size_t)(cy + r) * dst_stride;
        for (int i = 0; i < cw; i++) {
            const int sx = sx0 + i;
            if (!(src[sx >> 3] & (0x80u >> (sx & 7)))) {
                continue;
            }
            const int dx = cx + i;
            const int shift = 6 - 2 * (dx & 3);
            uint8_t *d = &dst[dx >> 2];
            *d = (uint8_t)((*d & ~(0x03u << shift)) | (c << shift));
        }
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

/*
 * 90° CW rotation by 4×4 pixel blocks. A block is one source byte from each
 * of four logical rows (ly..ly+3, columns lx..lx+3) and becomes one byte in
 * each of four panel rows (py = GFX_W-1-lx-j). s_rot[k][v] holds, for source
 * row k with byte value v, the 2-bit pixels already placed for all four
 * destination bytes (byte j in bits 8j..8j+7), so a block is four lookups.
 */
static uint32_t s_rot[4][256];
static bool s_rot_ready;
static uint8_t *s_panel; /* EPD_FRAME_BYTES, allocated once, reused every flush */

static void rot_tables_init(void)
{
    for (int k = 0; k < 4; k++) {
        for (int v = 0; v < 256; v++) {
            uint32_t w = 0;
            for (int j = 0; j < 4; j++) {
                uint32_t pix = (uint32_t)((v >> (6 - 2 * j)) & 0x03);
                w |= (pix << (6 - 2 * k)) << (8 * j);
            }
            s_rot[k][v] = w;
        }
    }
    s_rot_ready = true;
}

void gfx_rotate_to_panel(const uint8_t *src, uint8_t *panel)
{
    if (!s_rot_ready) {
        rot_tables_init();
    }
    const int src_stride = GFX_W / 4;        /* 138 */
    const int dst_stride = EPD_VISIBLE_W / 4; /* 192 */
    for (int a = 0; a < GFX_H / 4; a++) {    /* panel byte column = 4 logical rows */
        const uint8_t *r0 = src + (size_t)(4 * a) * src_stride;
        const uint8_t *r1 = r0 + src_stride;
        const uint8_t *r2 = r1 + src_stride;
        const uint8_t *r3 = r2 + src_stride;
        for (int b = 0; b < src_stride; b++) {
            const uint32_t w = s_rot[0][r0[b]] | s_rot[1][r1[b]] | s_rot[2][r2[b]] |
                               s_rot[3][r3[b]];
            /* lx = 4b + j  →  py = GFX_W-1-4b-j */
            uint8_t *d = panel + (size_t)(GFX_W - 1 - 4 * b) * dst_stride + a;
            d[0] = (uint8_t)w;
            d[-dst_stride] = (uint8_t)(w >> 8);
            d[-2 * dst_stride] = (uint8_t)(w >> 16);
            d[-3 * dst_stride] = (uint8_t)(w >> 24);
        }
    }
}

static esp_err_t gfx_flush_mode(const gfx_t *g, bool use_fast)
{
    if (!g || !g->buf) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_panel) {
        s_panel = heap_caps_malloc(EPD_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_panel) {
            s_panel = heap_caps_malloc(EPD_FRAME_BYTES, MALLOC_CAP_8BIT);
        }
        if (!s_panel) {
            epd_fast_cancel_warmup();
            return ESP_ERR_NO_MEM;
        }
    }

    int64_t t0 = esp_timer_get_time();
    gfx_rotate_to_panel(g->buf, s_panel);
    epd_perf_note(EPD_PERF_ROTATE, esp_timer_get_time() - t0);

    return use_fast ? epd_display_fast(s_panel) : epd_display_full(s_panel);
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
