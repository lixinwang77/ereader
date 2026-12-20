#include "font.h"

#include "font_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "font";

/* ---- Native-size font files (see tools/gen_font_bin.py) ---- */

#define EXT_CACHE_N 512
#define EXT_MAX_PX 64

typedef struct {
    FILE *f;
    int px;
    int row_bytes;
    int gbytes;
    uint32_t count;
    uint32_t *cps;
    long data_off;
    uint32_t cache_cp[EXT_CACHE_N]; /* 0 = empty slot */
    uint8_t *cache_bits;            /* EXT_CACHE_N × gbytes */
    uint32_t used;                  /* LRU tick */
} ext_font_t;

/* Up to four sizes stay open at once (reading body, footer, list titles…);
 * the least recently used one is replaced. s_ext is the slot of the size
 * selected last. Each slot: ~40 KB index + up to 100 KB glyph cache, PSRAM. */
#define EXT_SLOTS 4
static ext_font_t s_slots[EXT_SLOTS];
static ext_font_t *s_cur = &s_slots[0];
static uint32_t s_tick;
#define s_ext (*s_cur)
static uint64_t s_ext_fail_mask; /* bit px set: no file for that size */
static uint64_t s_ext_ok_mask;   /* bit px set: file seen by font_ext_available() */

static void *big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

static void ext_close(void)
{
    if (s_ext.f) {
        fclose(s_ext.f);
    }
    free(s_ext.cps);
    free(s_ext.cache_bits);
    memset(&s_ext, 0, sizeof(s_ext));
}

/* Folders searched for f<px>.bin; host tests point this at their own folder. */
#ifndef FONT_EXT_ROOTS
#define FONT_EXT_ROOTS "/storage/fonts", "/sdcard/fonts"
#endif

static FILE *ext_open_file(int px)
{
    static const char *const roots[] = {FONT_EXT_ROOTS};
    char path[48];
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        snprintf(path, sizeof(path), "%s/f%d.bin", roots[i], px);
        FILE *f = fopen(path, "rb");
        if (f) {
            return f;
        }
    }
    return NULL;
}

/* Make px the loaded native font. Only one size is kept open at a time. */
static bool ext_select(int px)
{
    if (px < FONT_EXT_MIN_PX || px > EXT_MAX_PX) {
        return false;
    }
    for (int i = 0; i < EXT_SLOTS; i++) {
        if (s_slots[i].f && s_slots[i].px == px) {
            s_cur = &s_slots[i];
            s_cur->used = ++s_tick;
            return true;
        }
    }
    if (s_ext_fail_mask & (1ULL << px)) {
        return false;
    }
    int64_t t0 = esp_timer_get_time();
    FILE *f = ext_open_file(px);
    uint8_t hdr[16];
    if (!f || fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) || memcmp(hdr, "EFN1", 4) != 0) {
        if (f) {
            fclose(f);
        }
        s_ext_fail_mask |= 1ULL << px;
        ESP_LOGW(TAG, "no native font f%d.bin", px);
        return false;
    }
    int fpx = hdr[4] | (hdr[5] << 8);
    int row_bytes = hdr[6] | (hdr[7] << 8);
    uint32_t count = hdr[8] | (hdr[9] << 8) | ((uint32_t)hdr[10] << 16) | ((uint32_t)hdr[11] << 24);
    if (fpx != px || row_bytes != (px + 7) / 8 || count == 0 || count > 70000) {
        fclose(f);
        s_ext_fail_mask |= 1ULL << px;
        ESP_LOGW(TAG, "bad header in f%d.bin", px);
        return false;
    }
    ext_font_t *victim = &s_slots[0];
    for (int i = 1; i < EXT_SLOTS; i++) {
        if (!s_slots[i].f || (victim->f && s_slots[i].used < victim->used)) {
            victim = &s_slots[i];
        }
    }
    s_cur = victim;
    ext_close();
    s_ext.used = ++s_tick;
    s_ext.cps = big_alloc(count * sizeof(uint32_t));
    s_ext.cache_bits = big_alloc((size_t)EXT_CACHE_N * row_bytes * px);
    if (!s_ext.cps || !s_ext.cache_bits ||
        fread(s_ext.cps, sizeof(uint32_t), count, f) != count) {
        fclose(f);
        ext_close();
        s_ext_fail_mask |= 1ULL << px;
        ESP_LOGE(TAG, "f%d.bin: load failed", px);
        return false;
    }
    s_ext.f = f;
    s_ext.px = px;
    s_ext.row_bytes = row_bytes;
    s_ext.gbytes = row_bytes * px;
    s_ext.count = count;
    s_ext.data_off = 16 + (long)count * 4;
    ESP_LOGI(TAG, "native font %d px: %u glyphs, index %lld ms", px, (unsigned)count,
             (long long)((esp_timer_get_time() - t0) / 1000));
    return true;
}

/* Bitmap of cp in the selected native font, or NULL if it has no such glyph. */
static const uint8_t *ext_glyph(uint32_t cp)
{
    unsigned slot = (cp * 2654435761u) >> 23; /* 9 bits → 0..511 */
    uint8_t *bits = s_ext.cache_bits + (size_t)slot * s_ext.gbytes;
    if (s_ext.cache_cp[slot] == cp && cp != 0) {
        return bits;
    }
    int lo = 0;
    int hi = (int)s_ext.count - 1;
    int idx = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t mcp = s_ext.cps[mid];
        if (mcp == cp) {
            idx = mid;
            break;
        }
        if (mcp < cp) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (idx < 0) {
        return NULL;
    }
    if (fseek(s_ext.f, s_ext.data_off + (long)idx * s_ext.gbytes, SEEK_SET) != 0 ||
        fread(bits, 1, s_ext.gbytes, s_ext.f) != (size_t)s_ext.gbytes) {
        s_ext.cache_cp[slot] = 0;
        return NULL;
    }
    s_ext.cache_cp[slot] = cp;
    return bits;
}

bool font_ext_available(int px)
{
    /* Probe without switching the loaded size (the 字号 menu asks for all). */
    if (px < FONT_EXT_MIN_PX || px > EXT_MAX_PX) {
        return false;
    }
    bool open = false;
    for (int i = 0; i < EXT_SLOTS; i++) {
        open |= (s_slots[i].f && s_slots[i].px == px);
    }
    if (open || (s_ext_ok_mask & (1ULL << px))) {
        return true;
    }
    if (s_ext_fail_mask & (1ULL << px)) {
        return false;
    }
    FILE *f = ext_open_file(px);
    if (!f) {
        s_ext_fail_mask |= 1ULL << px;
        return false;
    }
    fclose(f);
    s_ext_ok_mask |= 1ULL << px;
    return true;
}

void font_ext_reset(void)
{
    for (int i = 0; i < EXT_SLOTS; i++) {
        s_cur = &s_slots[i];
        ext_close();
    }
    s_cur = &s_slots[0];
    s_ext_fail_mask = 0;
    s_ext_ok_mask = 0;
}

/* Built-in scale used when a native size is requested but missing. */
static int fallback_scale(int px)
{
    int s = (px + 8) / 16;
    return s < 1 ? 1 : (s > 3 ? 3 : s);
}

int font_cell_px(int scale)
{
    if (scale >= FONT_EXT_MIN_PX) {
        if (ext_select(scale)) {
            return scale;
        }
        scale = fallback_scale(scale);
    }
    if (scale < 1) {
        scale = 1;
    }
    return FONT_GLYPH_PX * scale;
}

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
    int cell = font_cell_px(scale);
    if (cp < 0x80) {
        /* Latin roughly half-width of CJK cell */
        return (cell * 5) / 8;
    }
    return cell;
}

static void draw_ext_glyph(gfx_t *g, int x, int y, uint32_t cp, const font_style_t *st)
{
    int px = s_ext.px;
    if (st->opaque) {
        gfx_fill_rect(g, x, y, font_glyph_advance(cp, px), px, st->bg);
    }
    const uint8_t *bits = ext_glyph(cp);
    if (!bits) {
        gfx_draw_rect(g, x + 2, y + 2, px - 4, px - 4, st->fg);
        return;
    }
    gfx_draw_bitmap1(g, x, y, bits, px, px, s_ext.row_bytes, st->fg);
}

static void draw_glyph(gfx_t *g, int x, int y, uint32_t cp, const font_style_t *st)
{
    int scale = st->scale < 1 ? 1 : st->scale;
    if (scale >= FONT_EXT_MIN_PX) {
        if (ext_select(scale)) {
            draw_ext_glyph(g, x, y, cp, st);
            return;
        }
        scale = fallback_scale(scale);
    }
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
    if (scale == 1) {
        gfx_draw_bitmap1(g, x, y, gl->bits, FONT_GLYPH_PX, FONT_GLYPH_PX, 2, st->fg);
        return;
    }
    for (int row = 0; row < FONT_GLYPH_PX; row++) {
        for (int col = 0; col < FONT_GLYPH_PX; col++) {
            uint8_t byte = gl->bits[row * 2 + (col / 8)];
            if (byte & (0x80 >> (col % 8))) {
                gfx_fill_rect(g, x + col * scale, y + row * scale, scale, scale, st->fg);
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
