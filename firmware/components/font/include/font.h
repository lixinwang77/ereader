#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t fg;
    uint8_t bg;
    bool opaque; /* fill bg behind glyph */
    int scale;   /* integer ≥1; 16px glyph × scale */
} font_style_t;

void font_style_default(font_style_t *s);

/** Advance width of one UTF-8 codepoint at style.scale (missing → box). */
int font_glyph_advance(uint32_t cp, int scale);

/**
 * Draw UTF-8 text at (x,y). Returns pixels advanced in x.
 * Stops at NUL or when x would exceed max_x (if max_x > 0).
 */
int font_draw_text(gfx_t *g, int x, int y, const char *utf8, const font_style_t *style, int max_x);

/** Measure pixel width of UTF-8 string. */
int font_text_width(const char *utf8, int scale);

/** Draw text right-aligned so its right edge is at right_x. */
int font_draw_text_right(gfx_t *g, int right_x, int y, const char *utf8, const font_style_t *style);

#ifdef __cplusplus
}
#endif
