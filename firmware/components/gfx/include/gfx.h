#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "epd_driver.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Logical portrait canvas matching UI design (552×768). */
#define GFX_W 552
#define GFX_H 768
#define GFX_FRAME_BYTES ((GFX_W / 4) * GFX_H)

typedef struct {
    uint8_t *buf; /* 2bpp packed, logical portrait */
    int w;
    int h;
} gfx_t;

esp_err_t gfx_create(gfx_t *g);
void gfx_destroy(gfx_t *g);

void gfx_clear(gfx_t *g, uint8_t color);
void gfx_set_pixel(gfx_t *g, int x, int y, uint8_t color);
uint8_t gfx_get_pixel(const gfx_t *g, int x, int y);

/** Copy a packed 2bpp portrait frame (must be GFX_FRAME_BYTES). */
esp_err_t gfx_blit_frame(gfx_t *g, const uint8_t *src, size_t len);

void gfx_fill_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color);
void gfx_draw_hline(gfx_t *g, int x, int y, int w, uint8_t color);
void gfx_draw_vline(gfx_t *g, int x, int y, int h, uint8_t color);
/**
 * Draw the set bits of a 1bpp bitmap (MSB = leftmost pixel, `row_bytes` per
 * row) in `color`; clear bits are left untouched. Clipped to the canvas.
 */
void gfx_draw_bitmap1(gfx_t *g, int x, int y, const uint8_t *bits, int w, int h, int row_bytes,
                      uint8_t color);
void gfx_draw_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color);
void gfx_draw_dashed_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color, int dash,
                          int gap);

/** Invert a rectangular region (black↔white; red/yellow unchanged). */
void gfx_invert_rect(gfx_t *g, int x, int y, int w, int h);

/**
 * Encode `text` as a QR and draw modules at (x,y) with `module_px`×`module_px` cells.
 * Returns the drawn side length in pixels (modules × module_px), or <0 on error.
 */
int gfx_draw_qrcode(gfx_t *g, int x, int y, int module_px, const char *text);

/**
 * Rotate portrait buffer → panel landscape 768×552 and display.
 * Rotation: panel(x,y) = (logical_y, GFX_W-1-logical_x) (90° CW).
 * `gfx_flush` / `gfx_flush_fast` use short R20 LUT (epd_display_fast).
 * `gfx_flush_full` uses OTP full refresh (slower, better for blank/cover).
 * `gfx_flush_region_fast` maps a portrait rect to panel glass and calls
 * epd_display_partial_fast (w aligned to 4 on the panel axis).
 */
esp_err_t gfx_flush(const gfx_t *g);
/** Rotate a portrait GFX_FRAME_BYTES buffer into a panel EPD_FRAME_BYTES buffer. */
void gfx_rotate_to_panel(const uint8_t *src, uint8_t *panel);
esp_err_t gfx_flush_fast(const gfx_t *g);
esp_err_t gfx_flush_full(const gfx_t *g);
esp_err_t gfx_flush_region_fast(const gfx_t *g, int x, int y, int w, int h);

#ifdef __cplusplus
}
#endif
