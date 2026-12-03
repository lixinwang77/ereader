#include "font.h"

#include "font_data.h"

#include <string.h>

static const font_glyph_t *find_glyph(uint32_t cp)
{
    int lo = 0;
    int hi = (int)FONT_GLYPH_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t mcp = FONT_GLYPHS[mid].cp;
        if (mcp == cp) {
            return &FONT_GLYPHS[mid];
        }
        if (mcp < cp) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return NULL;
}

static const char *utf8_next(const char *s, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    if (!p || !*p) {
        *cp = 0;
        return s;
    }
    if (p[0] < 0x80) {
        *cp = p[0];
        return s + 1;
    }
    if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return s + 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return s + 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        *cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
              ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return s + 4;
    }
    *cp = 0xFFFD;
    return s + 1;
}

void font_style_default(font_style_t *s)
{
    if (!s) {
        return;
    }
    s->fg = EPD_COLOR_BLACK;
    s->bg = EPD_COLOR_WHITE;
    s->opaque = false;
    s->scale = 2;
}

int font_glyph_advance(uint32_t cp, int scale)
{
    if (scale < 1) {
        scale = 1;
    }
    if (cp < 0x80) {
        /* Latin roughly half-width of CJK cell */
        return (FONT_GLYPH_PX * scale * 5) / 8;
    }
    return FONT_GLYPH_PX * scale;
}

static void draw_glyph(gfx_t *g, int x, int y, uint32_t cp, const font_style_t *st)
{
    int scale = st->scale < 1 ? 1 : st->scale;
    int cell = FONT_GLYPH_PX * scale;
    const font_glyph_t *gl = find_glyph(cp);
    if (st->opaque) {
        gfx_fill_rect(g, x, y, font_glyph_advance(cp, scale), cell, st->bg);
    }
    if (!gl) {
        /* Missing: hollow box */
        gfx_draw_rect(g, x + 1, y + 1, cell - 2, cell - 2, st->fg);
        return;
    }
    for (int row = 0; row < FONT_GLYPH_PX; row++) {
        for (int col = 0; col < FONT_GLYPH_PX; col++) {
            uint8_t byte = gl->bits[row * 2 + (col / 8)];
            if (byte & (0x80 >> (col % 8))) {
                for (int dy = 0; dy < scale; dy++) {
                    for (int dx = 0; dx < scale; dx++) {
                        gfx_set_pixel(g, x + col * scale + dx, y + row * scale + dy, st->fg);
                    }
                }
            }
        }
    }
}

int font_draw_text(gfx_t *g, int x, int y, const char *utf8, const font_style_t *style, int max_x)
{
    font_style_t st;
    if (style) {
        st = *style;
    } else {
        font_style_default(&st);
    }
    if (!utf8) {
        return 0;
    }
    int cx = x;
    const char *p = utf8;
    while (*p) {
        uint32_t cp = 0;
        const char *next = utf8_next(p, &cp);
        if (!cp) {
            break;
        }
        int adv = font_glyph_advance(cp, st.scale);
        if (max_x > 0 && cx + adv > max_x) {
            break;
        }
        draw_glyph(g, cx, y, cp, &st);
        cx += adv;
        p = next;
    }
    return cx - x;
}

int font_text_width(const char *utf8, int scale)
{
    if (!utf8) {
        return 0;
    }
    if (scale < 1) {
        scale = 1;
    }
    int w = 0;
    const char *p = utf8;
    while (*p) {
        uint32_t cp = 0;
        p = utf8_next(p, &cp);
        if (!cp) {
            break;
        }
        w += font_glyph_advance(cp, scale);
    }
    return w;
}

int font_draw_text_right(gfx_t *g, int right_x, int y, const char *utf8, const font_style_t *style)
{
    font_style_t st;
    if (style) {
        st = *style;
    } else {
        font_style_default(&st);
    }
    int w = font_text_width(utf8, st.scale);
    return font_draw_text(g, right_x - w, y, utf8, &st, 0);
}
