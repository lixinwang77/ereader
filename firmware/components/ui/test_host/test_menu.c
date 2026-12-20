/*
 * Host test for the reading menu and the screens it opens (components/ui/ui_menu.c):
 * the 阅读菜单 panel, the 目录 / 书签 lists and 跳转进度.
 *
 *   ./test_menu block      native sizes from test fonts made here (every glyph inks its
 *                          whole advance, so text past a margin shows up as ink)
 *   ./test_menu fallback   no font files: built-in 16 px font
 *   ./test_menu fonts      real font files in ./fonts (tools/gen_font_bin.py output)
 *   add --out PREFIX to write PREFIX-menu.ppm, PREFIX-toc.ppm, PREFIX-bookmarks.ppm
 *   and PREFIX-jump.ppm
 *
 * Checks, on every screen: text is drawn whole inside the margins (a list row
 * that is too long ends in "…" at the right margin); no two pieces of text
 * overlap; the inverted cursor row covers its text; only black and white
 * are used; every character is in the built-in font. With native fonts, no
 * text is smaller than UI_PX_SMALL, and row text uses UI_PX_ITEM (the size of
 * book titles on the shelf).
 *
 * font_draw_text / font_draw_text_right are wrapped with -Wl,--wrap to record
 * what ui_menu.c draws.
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
#include "ui_layout.h"
#include "ui_menu.h"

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
    int x, y, w, h; /* cell box of the whole string */
    int drawn_w;    /* what font_draw_text advanced */
    int max_x;
    int scale;
    uint8_t fg;
} text_rec_t;

#define MAX_TEXT 64
static text_rec_t s_text[MAX_TEXT];
static int s_ntext;
static bool s_recording;

int __real_font_draw_text(gfx_t *g, int x, int y, const char *utf8, const font_style_t *style,
                          int max_x);
int __real_font_draw_text_right(gfx_t *g, int right_x, int y, const char *utf8,
                                const font_style_t *style);

static void record(int x, int y, const char *utf8, const font_style_t *st, int drawn_w,
                   int max_x)
{
    if (!s_recording) {
        return;
    }
    if (s_ntext >= MAX_TEXT) {
        fail("too many text calls");
        return;
    }
    text_rec_t *r = &s_text[s_ntext++];
    snprintf(r->text, sizeof(r->text), "%s", utf8);
    r->x = x;
    r->y = y;
    r->w = font_text_width(utf8, st->scale);
    r->h = font_cell_px(st->scale);
    r->drawn_w = drawn_w;
    r->max_x = max_x;
    r->scale = st->scale;
    r->fg = st->fg;
}

int __wrap_font_draw_text(gfx_t *g, int x, int y, const char *utf8, const font_style_t *style,
                          int max_x)
{
    int w = __real_font_draw_text(g, x, y, utf8, style, max_x);
    record(x, y, utf8, style, w, max_x);
    return w;
}

int __wrap_font_draw_text_right(gfx_t *g, int right_x, int y, const char *utf8,
                                const font_style_t *style)
{
    int w = __real_font_draw_text_right(g, right_x, y, utf8, style);
    record(right_x - font_text_width(utf8, style->scale), y, utf8, style, w, 0);
    return w;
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

static bool s_native;

/* `rows`: texts whose size must be UI_PX_ITEM (menu labels, list rows).
 * `may_cut`: long list rows may stop early if "…" follows at the margin. */
static void check_screen(const gfx_t *g, const char *state, const char *const *rows, int nrows,
                         bool may_cut)
{
    const int right = GFX_W - UI_MARGIN_X;
    for (int i = 0; i < s_ntext; i++) {
        const text_rec_t *r = &s_text[i];
        int w = r->w;
        if (r->drawn_w != r->w) {
            const text_rec_t *n = i + 1 < s_ntext ? &s_text[i + 1] : NULL;
            if (!may_cut || !n || strcmp(n->text, "…") != 0 || n->x != r->x + r->drawn_w ||
                n->x + n->w > right || n->y != r->y) {
                fail("[%s] \"%s\" cut off: %d of %d px drawn (x=%d, limit %d)", state, r->text,
                     r->drawn_w, r->w, r->x, r->max_x);
            }
            w = r->drawn_w;
        }
        if (r->x < UI_MARGIN_X || r->x + w > right) {
            fail("[%s] \"%s\" spans x %d..%d, outside margins %d..%d", state, r->text, r->x,
                 r->x + w, UI_MARGIN_X, right);
        }
        if (r->y < 0 || r->y + r->h > GFX_H) {
            fail("[%s] \"%s\" spans y %d..%d, off screen", state, r->text, r->y, r->y + r->h);
        }
        for (int j = i + 1; j < s_ntext; j++) {
            const text_rec_t *o = &s_text[j];
            int ow = o->drawn_w != o->w ? o->drawn_w : o->w;
            if (overlap(r->x, r->y, w, r->h, o->x, o->y, ow, o->h)) {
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
        /* Text on the inverted cursor row: the black band covers the cell. */
        if (r->fg == EPD_COLOR_WHITE) {
            int x = UI_MARGIN_X / 2;
            if (gfx_get_pixel(g, x, r->y - 1) != EPD_COLOR_BLACK ||
                gfx_get_pixel(g, x, r->y + r->h) != EPD_COLOR_BLACK) {
                fail("[%s] \"%s\" (y %d..%d) sticks out of the cursor row", state, r->text, r->y,
                     r->y + r->h);
            }
        }
        if (s_native) {
            bool row = false;
            for (int k = 0; k < nrows; k++) {
                row |= strcmp(r->text, rows[k]) == 0;
            }
            int want = row ? UI_PX_ITEM : UI_PX_SMALL;
            if (r->scale < FONT_EXT_MIN_PX) {
                fail("[%s] \"%s\": built-in 16 px font x%d although native fonts are there",
                     state, r->text, r->scale);
            } else if (strcmp(r->text, "…") != 0 && (row ? r->scale != want : r->scale < want)) {
                fail("[%s] \"%s\" at %d px, want %s%d", state, r->text, r->scale,
                     row ? "" : "at least ", want);
            }
        }
    }

    for (int y = 0; y < GFX_H; y++) {
        for (int x = 0; x < GFX_W; x++) {
            uint8_t c = gfx_get_pixel(g, x, y);
            if (c != EPD_COLOR_BLACK && c != EPD_COLOR_WHITE) {
                fail("[%s] colour %u at %d,%d: only black and white", state, (unsigned)c, x, y);
                return;
            }
        }
    }
}

/* Two rows with the same y centre are on one menu row. */
static void check_menu_rows(const char *state, const char *const *labels,
                            const char *const *values, int n)
{
    for (int i = 0; i < n; i++) {
        if (!values[i] || !values[i][0]) {
            continue;
        }
        const text_rec_t *l = NULL, *v = NULL;
        for (int k = 0; k < s_ntext; k++) {
            if (!l && strcmp(s_text[k].text, labels[i]) == 0) {
                l = &s_text[k];
            } else if (!v && strcmp(s_text[k].text, values[i]) == 0) {
                v = &s_text[k];
            }
        }
        if (!l || !v) {
            fail("[%s] row %d: \"%s\" / \"%s\" not drawn", state, i, labels[i], values[i]);
            continue;
        }
        int dl = 2 * l->y + l->h, dv = 2 * v->y + v->h;
        if (abs(dl - dv) > 4) {
            fail("[%s] \"%s\" and \"%s\" not centred on one row", state, labels[i], values[i]);
        }
    }
}

static void write_ppm(const gfx_t *g, const char *out, const char *name)
{
    if (!out) {
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s-%s.ppm", out, name);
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

/* ---- Screens ---- */

static const char *const k_toc[] = {
    "第一回 靈根育孕源流出 心性修持大道生",
    "第二回 悟徹菩提真妙理 斷魔歸本合元神",
    "第三回 四海千山皆拱伏 九幽十類盡除名",
    "第四回",
    "第五回 亂蟠桃大聖偷丹 反天宮諸神捉怪",
    "序",
    "第七回 八卦爐中逃大聖 五行山下定心猿",
    "第八回 我佛造經傳極樂 觀音奉旨上長安",
    "第九回 陳光蕊赴任逢災 江流僧復讎報本",
    "第十回 老龍王拙計犯天條 魏丞相遺書託冥吏",
};

static void toc_row(void *ctx, int index, char *buf, size_t len)
{
    (void)ctx;
    snprintf(buf, len, "%s", k_toc[index % 10]);
}

static const char *const k_bm[] = {"添加此处书签", "页1234 · 100%", "页12 · 3%", "56%"};

static void bm_row(void *ctx, int index, char *buf, size_t len)
{
    (void)ctx;
    snprintf(buf, len, "%s", k_bm[index % 4]);
}

/* Reading page behind the menu (screenshots only; not recorded). */
static void draw_page(gfx_t *g)
{
    static const char *const lines[] = {
        "蓋聞天地之數，有十二萬九千",
        "六百歲為一元。將一元分為十",
        "二會，乃子、丑、寅、卯、辰",
        "、巳、午、未、申、酉、戌、",
        "亥之十二支也。每會該一萬八",
        "百歲。且就一日而論：子時得",
        "陽氣，而丑則雞鳴；寅不通光",
        "，而卯則日出；辰時食後，而",
        "巳則挨排；日午天中，而未則",
        "西蹉；申時晡，而日落酉，戌",
        "黃昏，而人定亥。譬於大數，",
        "若到戌會之終，則天地昏曚而",
        "萬物否矣。再去五千四百歲，",
    };
    gfx_clear(g, EPD_COLOR_WHITE);
    font_style_t st;
    font_style_default(&st);
    st.scale = font_ext_available(36) ? 36 : 2;
    int lh = font_cell_px(st.scale) * 3 / 2 + 2;
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        font_draw_text(g, UI_MARGIN_X, 28 + (int)i * lh, lines[i], &st, GFX_W - UI_MARGIN_X);
    }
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
        char dir[] = "/tmp/ui_menu_fontsXXXXXX";
        if (!mkdtemp(dir) || chdir(dir) != 0 || mkdir("fonts", 0755) != 0) {
            fprintf(stderr, "temp dir: %s\n", strerror(errno));
            return 2;
        }
        static const int sizes[] = {UI_PX_TITLE, UI_PX_ITEM, UI_PX_META, UI_PX_SMALL};
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            write_block_font("fonts", sizes[i]);
        }
    } else if (strcmp(mode, "fallback") == 0) {
        char dir[] = "/tmp/ui_menu_nofontXXXXXX";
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

    s_native = font_ext_available(UI_PX_META);
    if (s_native != (strcmp(mode, "fallback") != 0)) {
        fail("[%s] native fonts %s", mode, s_native ? "found" : "missing");
    }

    gfx_t g;
    if (gfx_create(&g) != ESP_OK) {
        return 2;
    }
    char label[64];

    /* Menu panel: every cursor position, the widest values. */
    static const char *const labels[] = {"目录", "书签", "跳转进度", "字号",
                                         "行距", "清屏", "返回阅读"};
    static const char *const values[] = {NULL, NULL, NULL, "大 40", "更宽", "每100页", NULL};
    const int nrows = (int)(sizeof(labels) / sizeof(labels[0]));
    for (int c = 0; c < nrows; c++) {
        draw_page(&g);
        s_ntext = 0;
        s_recording = true;
        ui_menu_draw_panel(&g, labels, values, nrows, c);
        s_recording = false;
        snprintf(label, sizeof(label), "%s/menu cursor %d", mode, c);
        check_screen(&g, label, labels, nrows, false);
        check_menu_rows(label, labels, values, nrows);
        if (c == 3) {
            write_ppm(&g, out, "menu");
        }
    }

    /* 目录: a full page with long titles, and a short last page. */
    for (int p = 0; p < 2; p++) {
        s_ntext = 0;
        s_recording = true;
        ui_list_draw(&g, "目录", "共 1234 章", 1234, p ? 1232 : 2, p ? 123 : 0, toc_row, NULL);
        s_recording = false;
        snprintf(label, sizeof(label), "%s/toc page %d", mode, p);
        check_screen(&g, label, k_toc, 10, true);
        if (p == 0) {
            write_ppm(&g, out, "toc");
        }
    }

    s_ntext = 0;
    s_recording = true;
    ui_list_draw(&g, "书签", "共 3 个", 4, 0, 0, bm_row, NULL);
    s_recording = false;
    snprintf(label, sizeof(label), "%s/bookmarks", mode);
    check_screen(&g, label, k_bm, 4, false);
    write_ppm(&g, out, "bookmarks");

    s_ntext = 0;
    s_recording = true;
    ui_jump_draw(&g, 100);
    s_recording = false;
    snprintf(label, sizeof(label), "%s/jump", mode);
    check_screen(&g, label, NULL, 0, false);
    write_ppm(&g, out, "jump");

    gfx_destroy(&g);
    if (s_fail) {
        fprintf(stderr, "%s: %d check(s) failed\n", mode, s_fail);
        return 1;
    }
    printf("reading menu screens (%s): ok\n", mode);
    return 0;
}
