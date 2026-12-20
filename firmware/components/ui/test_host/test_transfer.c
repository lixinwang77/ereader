/*
 * Host test for the 传书 screen (components/ui/ui_transfer.c).
 *
 *   ./test_transfer block      native sizes from test fonts made here (every glyph inks its
 *                              whole advance, so text past a margin shows up as ink)
 *   ./test_transfer fallback   no font files: built-in 16 px font × 2
 *   ./test_transfer fonts      real font files in ./fonts (tools/gen_font_bin.py output)
 *   add --out PREFIX to write PREFIX-waiting.ppm and PREFIX-connected.ppm
 *
 * Checks, for both badge states: every line of text is drawn whole (not cut at
 * the right margin) and inside the margins; text, the QR box and the badge do
 * not overlap; nothing but the footer sits below the footer rule; only black
 * and white are used (the fast waveform shows no yellow); every
 * character is in the built-in font (so no missing-glyph boxes, with or
 * without font files); the only QR code is the transfer page address.
 *
 * font_draw_text / font_draw_text_right / gfx_draw_dashed_rect are wrapped
 * with -Wl,--wrap to record what ui_transfer.c draws.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "font.h"
#include "font_data.h"
#include "gfx.h"
#include "qrcode.h"
#include "transfer.h"
#include "ui_layout.h"
#include "ui_transfer.h"

static int s_fail;

static void fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "FAIL: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    s_fail++;
}

/* ---- Recording wrappers ---- */

typedef struct {
    char text[96];
    int x, y, w, h;   /* cell box of the whole string */
    int drawn_w;      /* what font_draw_text advanced */
    int max_x;
} text_rec_t;

#define MAX_TEXT 64
static text_rec_t s_text[MAX_TEXT];
static int s_ntext;
static int s_box_x, s_box_y, s_box_w, s_box_h, s_nbox;

int __real_font_draw_text(gfx_t *g, int x, int y, const char *utf8, const font_style_t *style,
                          int max_x);
int __real_font_draw_text_right(gfx_t *g, int right_x, int y, const char *utf8,
                                const font_style_t *style);
void __real_gfx_draw_dashed_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color, int dash,
                                 int gap);

static void record(int x, int y, const char *utf8, int scale, int drawn_w, int max_x)
{
    if (s_ntext >= MAX_TEXT) {
        fail("too many text calls");
        return;
    }
    text_rec_t *r = &s_text[s_ntext++];
    snprintf(r->text, sizeof(r->text), "%s", utf8);
    r->x = x;
    r->y = y;
    r->w = font_text_width(utf8, scale);
    r->h = font_cell_px(scale);
    r->drawn_w = drawn_w;
    r->max_x = max_x;
}

int __wrap_font_draw_text(gfx_t *g, int x, int y, const char *utf8, const font_style_t *style,
                          int max_x)
{
    int w = __real_font_draw_text(g, x, y, utf8, style, max_x);
    record(x, y, utf8, style->scale, w, max_x);
    return w;
}

int __wrap_font_draw_text_right(gfx_t *g, int right_x, int y, const char *utf8,
                                const font_style_t *style)
{
    int w = __real_font_draw_text_right(g, right_x, y, utf8, style);
    record(right_x - font_text_width(utf8, style->scale), y, utf8, style->scale, w, 0);
    return w;
}

void __wrap_gfx_draw_dashed_rect(gfx_t *g, int x, int y, int w, int h, uint8_t color, int dash,
                                 int gap)
{
    __real_gfx_draw_dashed_rect(g, x, y, w, h, color, dash, gap);
    s_box_x = x;
    s_box_y = y;
    s_box_w = w;
    s_box_h = h;
    s_nbox++;
}

/* ---- Test fonts ---- */

static void put_u16(FILE *f, unsigned v)
{
    fputc(v & 0xFF, f);
    fputc((v >> 8) & 0xFF, f);
}

static void put_u32(FILE *f, uint32_t v)
{
    put_u16(f, v & 0xFFFF);
    put_u16(f, v >> 16);
}

/* EFN1 file holding the built-in charset; each glyph inks its whole advance. */
static void write_block_font(const char *dir, int px)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/f%d.bin", dir, px);
    FILE *f = fopen(path, "wb");
    if (!f) {
        fail("cannot write %s: %s", path, strerror(errno));
        return;
    }
    int row_bytes = (px + 7) / 8;
    fwrite("EFN1", 1, 4, f);
    put_u16(f, (unsigned)px);
    put_u16(f, (unsigned)row_bytes);
    put_u32(f, FONT_GLYPH_COUNT);
    put_u32(f, 0);
    for (uint32_t i = 0; i < FONT_GLYPH_COUNT; i++) {
        put_u32(f, FONT_GLYPHS[i].cp);
    }
    uint8_t *bits = malloc((size_t)row_bytes * px);
    for (uint32_t i = 0; i < FONT_GLYPH_COUNT; i++) {
        int adv = FONT_GLYPHS[i].cp < 0x80 ? px * 5 / 8 : px;
        memset(bits, 0, (size_t)row_bytes * px);
        if (FONT_GLYPHS[i].cp != 0x20 && FONT_GLYPHS[i].cp != 0x3000) {
            for (int r = 1; r < px - 1; r++) {
                for (int c = 1; c < adv - 1; c++) {
                    bits[r * row_bytes + c / 8] |= (uint8_t)(0x80 >> (c % 8));
                }
            }
        }
        fwrite(bits, 1, (size_t)row_bytes * px, f);
    }
    free(bits);
    fclose(f);
}

/* ---- Checks ---- */

static const char *utf8_next(const char *s, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    if (p[0] < 0x80) {
        *cp = p[0];
        return s + 1;
    }
    if ((p[0] & 0xE0) == 0xC0) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return s + 2;
    }
    if ((p[0] & 0xF0) == 0xE0) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return s + 3;
    }
    *cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
          ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
    return s + 4;
}

static bool builtin_has(uint32_t cp)
{
    int lo = 0, hi = (int)FONT_GLYPH_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (FONT_GLYPHS[mid].cp == cp) {
            return true;
        }
        if (FONT_GLYPHS[mid].cp < cp) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return false;
}

static bool overlap(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh)
{
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static int ink_count(const gfx_t *g, int x0, int y0, int x1, int y1)
{
    int n = 0;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            n += gfx_get_pixel(g, x, y) != EPD_COLOR_WHITE;
        }
    }
    return n;
}

static void check_screen(const gfx_t *g, const char *state, int sta_count)
{
    const int ntext = s_ntext; /* the badge probe below records more */
    const int right = GFX_W - UI_MARGIN_X;
    const int footer_top = GFX_H - UI_FOOTER_H;
    int bx, by, bw, bh;
    gfx_t tmp = {0};
    tmp.buf = calloc(1, GFX_FRAME_BYTES);
    tmp.w = GFX_W;
    tmp.h = GFX_H;
    ui_transfer_draw_badge(&tmp, sta_count, &bx, &by, &bw, &bh);
    free(tmp.buf);
    if (bx < GFX_W / 2 || bx + bw > right || by < 4 || by + bh > UI_HEADER_H - 4) {
        fail("[%s] badge %d,%d %dx%d outside the right of the header", state, bx, by, bw, bh);
    }
    /* 已连接 is a solid black badge, 等待连接 a frame: the middle of the badge's
     * left padding tells them apart. */
    uint8_t pad = gfx_get_pixel(g, bx + 6, by + bh / 2);
    if (pad != (sta_count > 0 ? EPD_COLOR_BLACK : EPD_COLOR_WHITE)) {
        fail("[%s] badge padding colour %u", state, (unsigned)pad);
    }

    for (int i = 0; i < ntext; i++) {
        const text_rec_t *r = &s_text[i];
        if (r->drawn_w != r->w) {
            fail("[%s] \"%s\" cut off: %d of %d px drawn (x=%d, limit %d)", state, r->text,
                 r->drawn_w, r->w, r->x, r->max_x);
        }
        if (r->x < UI_MARGIN_X || r->x + r->w > right) {
            fail("[%s] \"%s\" spans x %d..%d, outside margins %d..%d", state, r->text, r->x,
                 r->x + r->w, UI_MARGIN_X, right);
        }
        if (r->y < 0 || r->y + r->h > GFX_H) {
            fail("[%s] \"%s\" spans y %d..%d, off screen", state, r->text, r->y, r->y + r->h);
        }
        bool footer = r->y > footer_top;
        if (!footer && r->y + r->h > footer_top) {
            fail("[%s] \"%s\" (y %d..%d) runs into the footer at %d", state, r->text, r->y,
                 r->y + r->h, footer_top);
        }
        if (s_nbox && overlap(r->x, r->y, r->w, r->h, s_box_x, s_box_y, s_box_w, s_box_h)) {
            fail("[%s] \"%s\" overlaps the QR box", state, r->text);
        }
        for (int j = i + 1; j < ntext; j++) {
            const text_rec_t *o = &s_text[j];
            if (overlap(r->x, r->y, r->w, r->h, o->x, o->y, o->w, o->h)) {
                fail("[%s] \"%s\" overlaps \"%s\"", state, r->text, o->text);
            }
        }
        for (const char *p = r->text; *p;) {
            uint32_t cp;
            p = utf8_next(p, &cp);
            if (!builtin_has(cp)) {
                fail("[%s] \"%s\": U+%04X not in the built-in font", state, r->text,
                     (unsigned)cp);
            }
        }
    }

    if (s_nbox != 1) {
        fail("[%s] expected one QR box, got %d", state, s_nbox);
    } else if (s_box_x < UI_MARGIN_X || s_box_x + s_box_w > right ||
               s_box_y + s_box_h > footer_top) {
        fail("[%s] QR box %d,%d %dx%d off the page", state, s_box_x, s_box_y, s_box_w, s_box_h);
    }
    if (host_qr_count != 1 || strcmp(host_qr_text[0], "http://192.168.7.1/") != 0) {
        fail("[%s] expected one QR with the page address, got %d (first \"%s\")", state,
             host_qr_count, host_qr_count ? host_qr_text[0] : "");
    }
    for (int i = 0; i < host_qr_count && i < HOST_QR_MAX; i++) {
        if (strncmp(host_qr_text[i], "WIFI:", 5) == 0) {
            fail("[%s] a Wi-Fi join QR code is still drawn", state);
        }
    }

    /* The screen goes out with the fast waveform, which shows only black and white. */
    for (int y = 0; y < GFX_H; y++) {
        for (int x = 0; x < GFX_W; x++) {
            uint8_t c = gfx_get_pixel(g, x, y);
            if (c != EPD_COLOR_BLACK && c != EPD_COLOR_WHITE) {
                fail("[%s] colour %u at %d,%d: the fast refresh shows only black and white",
                     state, (unsigned)c, x, y);
                y = GFX_H;
                break;
            }
        }
    }

    /* Margins stay clear of ink (header and footer rules start at the margin). */
    if (ink_count(g, 0, 0, UI_MARGIN_X, GFX_H) || ink_count(g, right, 0, GFX_W, GFX_H)) {
        fail("[%s] ink in the side margins", state);
    }
}

static void write_ppm(const gfx_t *g, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fail("cannot write %s", path);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", GFX_W, GFX_H);
    static const uint8_t rgb[4][3] = {
        {0x1a, 0x1a, 0x1a}, /* black */
        {0xf2, 0xf0, 0xe6}, /* white */
        {0xe6, 0xc2, 0x1e}, /* yellow */
        {0xb8, 0x2a, 0x22}, /* red */
    };
    for (int y = 0; y < GFX_H; y++) {
        for (int x = 0; x < GFX_W; x++) {
            fwrite(rgb[gfx_get_pixel(g, x, y) & 3], 1, 3, f);
        }
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "block";
    const char *out = NULL;
    for (int i = 2; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--out") == 0) {
            out = argv[i + 1];
        }
    }

    /* font.c looks in ./fonts (FONT_EXT_ROOTS in the Makefile). */
    if (strcmp(mode, "block") == 0) {
        char dir[] = "/tmp/ui_transfer_fontsXXXXXX";
        if (!mkdtemp(dir) || chdir(dir) != 0 || mkdir("fonts", 0755) != 0) {
            fprintf(stderr, "temp dir: %s\n", strerror(errno));
            return 2;
        }
        static const int sizes[] = {UI_PX_TITLE, UI_PX_ITEM, UI_PX_META, UI_PX_SMALL};
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            write_block_font("fonts", sizes[i]);
        }
    } else if (strcmp(mode, "fallback") == 0) {
        char dir[] = "/tmp/ui_transfer_nofontXXXXXX";
        if (!mkdtemp(dir) || chdir(dir) != 0) {
            fprintf(stderr, "temp dir: %s\n", strerror(errno));
            return 2;
        }
    } else if (strcmp(mode, "fonts") != 0) {
        fprintf(stderr, "usage: %s block|fallback|fonts [--out PREFIX]\n", argv[0]);
        return 2;
    }
    if (out && out[0] != '/') {
        fprintf(stderr, "--out needs an absolute path\n");
        return 2;
    }

    bool native = font_ext_available(UI_PX_META);
    if (native != (strcmp(mode, "fallback") != 0)) {
        fail("[%s] native fonts %s", mode, native ? "found" : "missing");
    }

    transfer_ap_info_t ap = {0};
    strncpy(ap.ssid, TRANSFER_AP_SSID, sizeof(ap.ssid) - 1);
    strncpy(ap.password, TRANSFER_AP_PASSWORD, sizeof(ap.password) - 1);
    strncpy(ap.ip, TRANSFER_AP_IP, sizeof(ap.ip) - 1);

    gfx_t g;
    if (gfx_create(&g) != ESP_OK) {
        return 2;
    }
    static const char *const states[2] = {"waiting", "connected"};
    for (int s = 0; s < 2; s++) {
        s_ntext = 0;
        s_nbox = 0;
        host_qr_count = 0;
        ui_transfer_render(&g, &ap, s);
        char label[48];
        snprintf(label, sizeof(label), "%s/%s", mode, states[s]);
        check_screen(&g, label, s);
        if (out) {
            char path[512];
            snprintf(path, sizeof(path), "%s-%s.ppm", out, states[s]);
            write_ppm(&g, path);
        }
    }
    gfx_destroy(&g);

    if (s_fail) {
        fprintf(stderr, "%s: %d check(s) failed\n", mode, s_fail);
        return 1;
    }
    printf("transfer screen (%s): ok\n", mode);
    return 0;
}
