/*
 * Text access and line breaking: the body window of streaming books, UTF-8
 * decoding, the reflow of hard-wrapped lines and the wrapping of one page.
 * Shared by pagination (reader.c) and the page drawing in the UI, so both
 * break lines the same way. Builds on the host for the unit tests.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "font.h"
#include "reader.h"
#include "reader_priv.h"

static const char *TAG = "reader";

static FILE *s_pin_file; /* pinned during streaming full-book scans */

void rd_pin_end(void)
{
    if (s_pin_file) {
        fclose(s_pin_file);
        s_pin_file = NULL;
    }
}

void rd_pin_begin(reader_t *rd)
{
    rd_pin_end();
    if (rd && rd->text_streaming && rd->text_path[0]) {
        s_pin_file = fopen(rd->text_path, "rb");
        if (!s_pin_file) {
            ESP_LOGE(TAG, "stream pin fopen failed: %s", rd->text_path);
        }
    }
}

/* Closing punctuation may hang past the right margin instead of starting a
 * line (its ink sits in the left half of the cell). */
bool reader_is_hanging_punct(uint32_t cp)
{
    switch (cp) {
    case 0x3001: /* 、 */
    case 0x3002: /* 。 */
    case 0xFF0C: /* ， */
    case 0xFF0E: /* ． */
    case 0xFF1A: /* ： */
    case 0xFF1B: /* ； */
    case 0xFF01: /* ！ */
    case 0xFF1F: /* ？ */
    case 0x300D: /* 」 */
    case 0x300F: /* 』 */
    case 0x300B: /* 》 */
    case 0x3009: /* 〉 */
    case 0xFF09: /* ） */
    case 0x201D: /* ” */
    case 0x2019: /* ’ */
        return true;
    default:
        return false;
    }
}

/* One code point; malformed bytes decode one at a time as U+FFFD, so a broken
 * sequence never swallows the newline or letter after it. */
static const char *utf8_next_cp(const char *s, const char *end, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    if (s >= end) {
        *cp = 0;
        return s;
    }
    uint8_t c = p[0];
    if (c < 0x80) {
        *cp = c;
        return s + 1;
    }
    int n;
    uint32_t v;
    if (c >= 0xC2 && c < 0xE0) {
        n = 1;
        v = c & 0x1F;
    } else if (c >= 0xE0 && c < 0xF0) {
        n = 2;
        v = c & 0x0F;
    } else if (c >= 0xF0 && c < 0xF5) {
        n = 3; /* CJK Extension B and up, emoji */
        v = c & 0x07;
    } else {
        goto bad;
    }
    if (end - s <= n) {
        goto bad;
    }
    for (int i = 1; i <= n; i++) {
        if ((p[i] & 0xC0) != 0x80) {
            goto bad;
        }
        v = (v << 6) | (p[i] & 0x3F);
    }
    if ((n == 2 && v < 0x800) || (n == 3 && (v < 0x10000 || v > 0x10FFFF)) ||
        (v >= 0xD800 && v <= 0xDFFF)) {
        goto bad;
    }
    *cp = v;
    return s + n + 1;
bad:
    *cp = 0xFFFD;
    return s + 1;
}

bool rd_is_cjk_digit(uint32_t cp)
{
    switch (cp) {
    case 0x4E00: /* 一 */
    case 0x4E8C: /* 二 */
    case 0x4E09: /* 三 */
    case 0x56DB: /* 四 */
    case 0x4E94: /* 五 */
    case 0x516D: /* 六 */
    case 0x4E03: /* 七 */
    case 0x516B: /* 八 */
    case 0x4E5D: /* 九 */
    case 0x96F6: /* 零 */
    case 0x3007: /* 〇 */
    case 0x5341: /* 十 */
    case 0x767E: /* 百 */
    case 0x5343: /* 千 */
    case 0x4E24: /* 两 */
        return true;
    default:
        return (cp >= '0' && cp <= '9');
    }
}

bool rd_is_chapter_unit(uint32_t cp)
{
    return cp == 0x56DE /* 回 */ || cp == 0x7AE0 /* 章 */ || cp == 0x8282 /* 节 */ ||
           cp == 0x5377 /* 卷 */;
}

/* ---- Reflow of hard-wrapped plain text ----
 *
 * Many .txt books (Project Gutenberg in particular) break every line at a
 * fixed column, so a page showed lines ending half-way across the screen.
 * A newline is treated as a soft wrap, and the text continues on the same
 * displayed line, when:
 *   - the next line is not empty and is not a chapter heading (第…回/章);
 *   - the previous line holds CJK text (a "-----" rule never joins);
 *   - the previous line is about as wide as the widest of the 6 lines up to
 *     it (stopping at a blank line, skipping lines without CJK) and the next
 *     one: within 2 CJK characters, and at least 20 of them. Wrap width
 *     varies inside one book, hence the local window;
 *   - an indented next line (new paragraph) only joins inside an indented
 *     block, where every line is indented; then only indented lines count
 *     for the width and the repeated indent is skipped.
 * Widths are in columns: CJK 2, ASCII 1. The text and its byte offsets are
 * untouched, so saved progress and bookmarks stay valid.
 */

#define REFLOW_MIN_COLS 40
#define REFLOW_SLACK_COLS 4
#define REFLOW_WINDOW 6
#define READER_TEXT_WIN_LOOKBACK (REFLOW_WINDOW * REFLOW_LINE_MAX + 1024u)

typedef struct {
    uint32_t start_off;
    uint32_t before_off; /* start of line above; 0 until looked up */
    uint32_t stop_off;   /* offset of line end ('\n' or scan cap) */
    int16_t width;
    bool indent;
    bool cjk;
    bool valid; /* filled in (a reset cache is all zeros, start_off 0 included) */
} line_info_t;

static line_info_t s_line_cache[16];
static unsigned s_line_next;

bool reader_text_ensure(reader_t *rd, uint32_t need_lo, uint32_t need_hi)
{
    if (!rd->text_streaming) {
        return need_lo <= rd->text_len;
    }
    if (need_hi > rd->text_len) {
        need_hi = (uint32_t)rd->text_len;
    }
    if (need_lo >= need_hi) {
        return need_lo <= rd->text_len;
    }
    if (rd->text_win && need_lo >= rd->text_win_base &&
        need_hi <= rd->text_win_base + (uint32_t)rd->text_win_len) {
        return true;
    }
    uint32_t lo = need_lo > READER_TEXT_WIN_LOOKBACK ? need_lo - READER_TEXT_WIN_LOOKBACK : 0;
    uint32_t hi = lo + READER_TEXT_WIN_SIZE;
    if (hi > rd->text_len) {
        hi = (uint32_t)rd->text_len;
    }
    if (hi - lo < READER_TEXT_WIN_SIZE && lo > 0) {
        uint32_t extra = READER_TEXT_WIN_SIZE - (hi - lo);
        lo = lo > extra ? lo - extra : 0;
    }
    size_t want = hi - lo;
    FILE *f = s_pin_file;
    bool close_f = false;
    if (!f) {
        f = fopen(rd->text_path, "rb");
        close_f = true;
    }
    if (!f) {
        return false;
    }
    if (fseek(f, (long)(rd->text_file_off + lo), SEEK_SET) != 0) {
        if (close_f) {
            fclose(f);
        }
        return false;
    }
    size_t got = fread(rd->text_win, 1, want, f);
    if (close_f) {
        fclose(f);
    }
    rd->text_win_base = lo;
    rd->text_win_len = got;
    rd_line_cache_reset();
    if (got == 0 || need_lo < lo || need_lo >= lo + got) {
        return false;
    }
    /* Callers may pass a large need_hi for prefetch; only need_lo must be readable. */
    if (need_hi > rd->text_len) {
        need_hi = (uint32_t)rd->text_len;
    }
    if (need_hi <= need_lo) {
        return true;
    }
    return need_hi <= lo + got;
}

const char *rd_text_at(reader_t *rd, uint32_t off)
{
    if (!rd || off > rd->text_len) {
        return NULL;
    }
    if (!rd->text_streaming) {
        return (const char *)rd->text + off;
    }
    if (!reader_text_ensure(rd, off, off + 1)) {
        return NULL;
    }
    return (const char *)rd->text_win + (off - rd->text_win_base);
}

uint32_t reader_next_cp(reader_t *rd, uint32_t off, uint32_t *cp)
{
    if (off >= rd->text_len) {
        *cp = 0;
        return off;
    }
    if (!reader_text_ensure(rd, off, off + 4)) {
        *cp = 0;
        return off;
    }
    const char *s = rd_text_at(rd, off);
    uint32_t win_end = rd->text_streaming ? rd->text_win_base + (uint32_t)rd->text_win_len
                                        : (uint32_t)rd->text_len;
    const char *end = rd->text_streaming
                          ? (const char *)rd->text_win + (win_end - rd->text_win_base)
                          : (const char *)rd->text + rd->text_len;
    const char *next = utf8_next_cp(s, end, cp);
    if (!next || next <= s) {
        return off + 1;
    }
    return off + (uint32_t)(next - s);
}

void rd_line_cache_reset(void)
{
    memset(s_line_cache, 0, sizeof(s_line_cache));
    s_line_next = 0;
}

static bool cp_is_indent(uint32_t cp)
{
    return cp == 0x3000 || cp == ' ' || cp == '\t';
}

/* Width and kind of the line starting at off. Cached for pagination/reflow. */
static line_info_t line_info_at(reader_t *rd, uint32_t off)
{
    for (int i = 0; i < 16; i++) {
        if (s_line_cache[i].valid && s_line_cache[i].start_off == off) {
            return s_line_cache[i];
        }
    }
    line_info_t li = {.start_off = off};
    uint32_t line_end = off + REFLOW_LINE_MAX;
    if (line_end > rd->text_len) {
        line_end = (uint32_t)rd->text_len;
    }
    (void)reader_text_ensure(rd, off, line_end);
    const uint8_t *p = (const uint8_t *)rd_text_at(rd, off);
    if (!p) {
        return li;
    }
    uint32_t avail = line_end - off;
    if (rd->text_streaming) {
        uint32_t win_end = rd->text_win_base + (uint32_t)rd->text_win_len;
        if (off + avail > win_end) {
            avail = win_end - off;
        }
    }
    const uint8_t *e = p + avail;
    if (p < e) {
        li.indent = (*p == ' ' || *p == '\t' ||
                     (e - p >= 3 && p[0] == 0xE3 && p[1] == 0x80 && p[2] == 0x80));
    }
    int w = 0;
    bool cjk = false;
    uint32_t scan = off;
    while (scan < line_end) {
        const uint8_t *bp = (const uint8_t *)rd_text_at(rd, scan);
        if (!bp) {
            break;
        }
        uint8_t c = *bp;
        if (c < 0x80) {
            if (c == '\n') {
                li.stop_off = scan;
                break;
            }
            w += (c != '\r');
            scan++;
        } else if (c < 0xE0) {
            w += 1;
            scan += 2;
        } else if (c < 0xF0) {
            bool wide;
            if (c >= 0xE3 && c <= 0xED) {
                wide = true;
                const uint8_t *b2 = (const uint8_t *)rd_text_at(rd, scan + 1);
                const uint8_t *b3 = (const uint8_t *)rd_text_at(rd, scan + 2);
                if (!(c == 0xE3 && b2 && b3 && b2[0] == 0x80 && b3[0] == 0x80)) {
                    cjk = true;
                }
            } else if (c == 0xEF) {
                const uint8_t *b2 = (const uint8_t *)rd_text_at(rd, scan + 1);
                wide = b2 && ((b2[0] >= 0xA4 && b2[0] <= 0xAB) || b2[0] == 0xBC || b2[0] == 0xBD);
            } else {
                wide = false;
            }
            w += wide ? 2 : 1;
            scan += 3;
        } else {
            w += 2;
            cjk = true;
            scan += 4;
        }
    }
    li.width = (int16_t)w;
    if (li.stop_off == 0) {
        li.stop_off = scan;
    }
    li.cjk = cjk && (scan < line_end || line_end == rd->text_len);
    li.valid = true;
    s_line_cache[s_line_next++ & 15] = li;
    return li;
}

static uint32_t line_start_before_off(reader_t *rd, uint32_t nl_off)
{
    if (nl_off == 0) {
        return 0;
    }
    uint32_t p = nl_off;
    uint32_t back = 0;
    while (p > 0 && back < REFLOW_LINE_MAX) {
        p--;
        back++;
        const char *c = rd_text_at(rd, p);
        if (c && *c == '\n') {
            return p + 1;
        }
    }
    return 0;
}

static uint32_t line_above_off(reader_t *rd, uint32_t ls_off)
{
    if (ls_off == 0) {
        return 0;
    }
    return line_start_before_off(rd, ls_off - 1);
}

static bool line_is_heading_at(reader_t *rd, uint32_t off)
{
    uint32_t cp = 0;
    uint32_t q = reader_next_cp(rd, off, &cp);
    if (cp != 0x7B2C) {
        return false;
    }
    bool got_num = false;
    while (q < rd->text_len) {
        uint32_t n = reader_next_cp(rd, q, &cp);
        if (rd_is_cjk_digit(cp)) {
            got_num = true;
            q = n;
            continue;
        }
        return got_num && rd_is_chapter_unit(cp);
    }
    return false;
}

/* ---- How the whole book is laid out in its source ----
 * Worked out once per book from the lines of its first BOOK_SCAN_BYTES:
 *  - hard-wrapped (TXT that breaks every line at a fixed width): at least half of the long CJK
 *    lines sit at one or two widths. Only such books get their line ends joined; a book with one paragraph per line
 *    (EPUB, most web TXT) never does, however long a paragraph is.
 *  - indent starts paragraphs: indented lines are often followed by unindented ones (the rest
 *    of a hard-wrapped paragraph), so an indented line always starts a new paragraph. Without
 *    that (every line indented: verse, quotations) indented lines may join.
 *  - unindented: its paragraphs almost never start with spaces (EPUB import strips them), so
 *    every paragraph gets a two-cell indent when laid out. */
#define BOOK_SCAN_BYTES     (96u * 1024u)
#define BOOK_WRAP_COLS_MAX  240 /* widest source wrap considered, in half-width columns */
#define BOOK_INDENT_MIN_PAR 8   /* paragraphs needed before adding indents */

typedef struct {
    bool scanned;
    bool hard_wrapped;
    bool indent_starts_par;
    bool auto_indent;
} book_shape_t;

static book_shape_t s_book;

void rd_book_reset(void)
{
    memset(&s_book, 0, sizeof(s_book));
}

/* Line that can start a paragraph of body text: CJK, or an opening mark before CJK. */
static bool cp_starts_cjk_text(uint32_t cp)
{
    if ((cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) || cp >= 0x20000) {
        return true;
    }
    switch (cp) {
    case 0x300C: /* 「 */
    case 0x300E: /* 『 */
    case 0x201C: /* “ */
    case 0x2018: /* ‘ */
    case 0x300A: /* 《 */
    case 0x3008: /* 〈 */
    case 0xFF08: /* （ */
    case 0x3010: /* 【 */
    case 0x2014: /* — */
    case 0x2026: /* … */
        return true;
    default:
        return false;
    }
}

static void book_scan(reader_t *rd)
{
    static uint16_t hist[BOOK_WRAP_COLS_MAX + 1];
    memset(hist, 0, sizeof(hist));
    uint32_t n_long = 0, n_par = 0, n_indented = 0, n_cont = 0;
    bool prev_indent = false;
    uint32_t end = rd->text_len < BOOK_SCAN_BYTES ? (uint32_t)rd->text_len : BOOK_SCAN_BYTES;
    (void)reader_text_ensure(rd, 0, end);
    uint32_t off = 0;
    while (off < end) {
        line_info_t li = line_info_at(rd, off);
        if (li.cjk && li.width >= REFLOW_MIN_COLS) {
            n_long++;
            if (li.width <= BOOK_WRAP_COLS_MAX) {
                hist[li.width]++;
            }
        }
        uint32_t cp = 0;
        (void)reader_next_cp(rd, off, &cp);
        if (li.indent) {
            n_par++;
            n_indented++;
        } else if (cp_starts_cjk_text(cp) && !line_is_heading_at(rd, off)) {
            n_par++;
            n_cont += prev_indent;
        }
        prev_indent = li.indent;
        uint32_t q = li.stop_off;
        while (q < rd->text_len) {
            const char *c = rd_text_at(rd, q);
            if (!c || *c == '\n') {
                break;
            }
            q++;
        }
        if (q < off) {
            break;
        }
        off = q + 1;
    }
    /* Lines within REFLOW_SLACK_COLS below a width, for the two busiest widths (some books are
     * wrapped at two widths, e.g. 66 and 70 columns). One paragraph per line spreads out. */
    uint32_t best = 0, best2 = 0;
    int best_w = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int w = REFLOW_MIN_COLS; w <= BOOK_WRAP_COLS_MAX; w++) {
            if (pass && w >= best_w - REFLOW_SLACK_COLS && w - REFLOW_SLACK_COLS <= best_w) {
                continue;
            }
            uint32_t n = 0;
            for (int k = w - REFLOW_SLACK_COLS; k <= w; k++) {
                n += hist[k];
            }
            if (!pass && n > best) {
                best = n;
                best_w = w;
            } else if (pass && n > best2) {
                best2 = n;
            }
        }
    }
    s_book.hard_wrapped = best >= 2 && (best + best2) * 2 >= n_long;
    s_book.indent_starts_par = n_cont >= BOOK_INDENT_MIN_PAR && n_cont * 10 >= n_indented;
    s_book.auto_indent = n_par >= BOOK_INDENT_MIN_PAR && n_indented * 10 < n_par;
    s_book.scanned = true;
    rd_line_cache_reset();
    ESP_LOGI(TAG, "book shape: hard_wrapped=%d (%u of %u long lines at the wrap widths), "
             "indent_starts_par=%d (%u indented lines go on unindented), "
             "auto_indent=%d (%u of %u lines indented)",
             s_book.hard_wrapped, (unsigned)(best + best2), (unsigned)n_long,
             s_book.indent_starts_par, (unsigned)n_cont, s_book.auto_indent,
             (unsigned)n_indented, (unsigned)n_par);
}

void rd_book_scan(reader_t *rd)
{
    rd_book_reset();
    book_scan(rd);
}

static const book_shape_t *book_shape(reader_t *rd)
{
    if (!s_book.scanned) {
        book_scan(rd);
    }
    return &s_book;
}

/* Soft wrap past nl_off, or READER_NO_BREAK for a hard break. */
uint32_t reader_soft_break(reader_t *rd, uint32_t nl_off)
{
    uint32_t next = nl_off + 1;
    if (next >= rd->text_len) {
        return READER_NO_BREAK;
    }
    const char *nc = rd_text_at(rd, next);
    if (!nc || *nc == '\n' || *nc == '\r' || line_is_heading_at(rd, next)) {
        return READER_NO_BREAK;
    }
    if (!book_shape(rd)->hard_wrapped) {
        return READER_NO_BREAK;
    }
    uint32_t ps_off = 0;
    for (int i = 0; i < 16; i++) {
        if (s_line_cache[i].valid && s_line_cache[i].stop_off == nl_off) {
            ps_off = s_line_cache[i].start_off;
            break;
        }
    }
    if (!ps_off) {
        ps_off = line_start_before_off(rd, nl_off);
    }
    line_info_t prev = line_info_at(rd, ps_off);
    if (!prev.cjk) {
        return READER_NO_BREAK;
    }
    line_info_t nx = line_info_at(rd, next);
    for (int i = 0; i < 16; i++) {
        if (s_line_cache[i].valid && s_line_cache[i].start_off == next) {
            s_line_cache[i].before_off = ps_off;
        }
    }
    if (nx.indent && (!prev.indent || s_book.indent_starts_par)) {
        return READER_NO_BREAK;
    }
    int wl = nx.width;
    uint32_t ls = ps_off;
    for (int k = 0; k < REFLOW_WINDOW; k++) {
        line_info_t li = (k == 0) ? prev : line_info_at(rd, ls);
        if (li.width == 0) {
            break;
        }
        if (li.cjk && (!nx.indent || li.indent)) {
            if (li.width > wl) {
                wl = li.width;
            }
        }
        if (ls == 0) {
            break;
        }
        ls = line_above_off(rd, ls);
    }
    if (wl < REFLOW_MIN_COLS || prev.width < wl - REFLOW_SLACK_COLS) {
        return READER_NO_BREAK;
    }
    if (nx.indent) {
        while (next < rd->text_len) {
            uint32_t cp = 0;
            uint32_t n = reader_next_cp(rd, next, &cp);
            if (!cp_is_indent(cp)) {
                break;
            }
            next = n;
        }
    }
    return next;
}

int reader_para_indent(reader_t *rd, uint32_t off, int scale)
{
    if (off >= rd->text_len || !book_shape(rd)->auto_indent) {
        return 0;
    }
    if (off > 0) {
        const char *c = rd_text_at(rd, off - 1);
        if (!c || *c != '\n' || reader_soft_break(rd, off - 1) != READER_NO_BREAK) {
            return 0;
        }
    }
    uint32_t cp = 0;
    (void)reader_next_cp(rd, off, &cp);
    if (!cp_starts_cjk_text(cp) || line_is_heading_at(rd, off)) {
        return 0;
    }
    return 2 * font_glyph_advance(0x3000, scale);
}

/* ---- Line breaking ----
 *
 * Greedy, with break opportunities:
 *   - after spaces (spaces never push a line over: they hang, unseen);
 *   - between CJK characters, and between CJK and Latin text;
 *   - not inside a Latin word ("hello," and "(see" stay whole), except after
 *     a hyphen; a word wider than the line is cut where it overflows;
 *   - never before closing punctuation (。，」）… : 行首禁则) and never after
 *     opening punctuation (“「（《 : 行尾禁则), nor inside —— or …….
 * When the character that overflows cannot start a line, the line ends at the
 * last opportunity, so "字。」" or "“字" move down together. One closing mark
 * may still hang past the margin (reader_is_hanging_punct), as before.
 */

/* Shown as nothing: zero-width spaces and joiners, variation selectors, BOM. */
static bool cp_is_invisible(uint32_t cp)
{
    return (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x2060 && cp <= 0x2064) ||
           (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF || (cp >= 0xE0100 && cp <= 0xE01EF);
}

/* May not start a line. */
static bool cp_no_line_start(uint32_t cp)
{
    if (reader_is_hanging_punct(cp)) {
        return true;
    }
    switch (cp) {
    case '!':
    case ')':
    case ',':
    case '.':
    case ':':
    case ';':
    case '?':
    case ']':
    case '}':
    case 0x2025: /* ‥ */
    case 0x2026: /* … */
    case 0x3011: /* 】 */
    case 0x3015: /* 〕 */
    case 0x3017: /* 〗 */
    case 0x3019: /* 〙 */
    case 0x301B: /* 〛 */
    case 0x301E: /* 〞 */
    case 0x301F: /* 〟 */
    case 0xFF3D: /* ］ */
    case 0xFF5D: /* ｝ */
        return true;
    default:
        return false;
    }
}

/* May not end a line. */
static bool cp_no_line_end(uint32_t cp)
{
    switch (cp) {
    case '(':
    case '[':
    case '{':
    case 0x2018: /* ‘ */
    case 0x201C: /* “ */
    case 0x3008: /* 〈 */
    case 0x300A: /* 《 */
    case 0x300C: /* 「 */
    case 0x300E: /* 『 */
    case 0x3010: /* 【 */
    case 0x3014: /* 〔 */
    case 0x3016: /* 〖 */
    case 0x3018: /* 〘 */
    case 0x301A: /* 〚 */
    case 0x301D: /* 〝 */
    case 0xFF08: /* （ */
    case 0xFF3B: /* ［ */
    case 0xFF5B: /* ｛ */
        return true;
    default:
        return false;
    }
}

/* Part of a Latin word (Latin, Greek, Cyrillic, ASCII signs, curly quotes). */
static bool cp_is_word(uint32_t cp)
{
    return (cp > ' ' && cp < 0x2000) || (cp >= 0x2018 && cp <= 0x201D);
}

static bool cp_is_letter(uint32_t cp)
{
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= 0xC0 && cp < 0x2000);
}

/* A line may end between a and b (both visible, not spaces). */
static bool can_break_between(uint32_t a, uint32_t b)
{
    if (cp_no_line_start(b) || cp_no_line_end(a)) {
        return false;
    }
    if (a == b && (a == 0x2014 || a == 0x2026 || a == 0x2025)) {
        return false; /* —— and …… stay on one line */
    }
    if (cp_is_word(a) && cp_is_word(b)) {
        return a == '-' && cp_is_letter(b);
    }
    return true;
}

static bool cp_is_space(uint32_t cp)
{
    return cp == ' ' || cp == '\t';
}

uint32_t reader_layout_line(reader_t *rd, uint32_t p, uint32_t limit, int max_w, int scale,
                            reader_glyph_fn glyph, void *ctx)
{
    uint32_t start = p;
    uint32_t end;
    uint32_t brk = 0; /* last break opportunity, once the line has ink */
    bool have_brk = false;
    bool ink = false;
    uint32_t prev_cp = 0;
    int indent = reader_para_indent(rd, start, scale);
    int x = indent;
    for (;;) {
        if (p >= limit) {
            end = p;
            break;
        }
        uint32_t cp = 0;
        uint32_t next = reader_next_cp(rd, p, &cp);
        if (next == p) {
            ESP_LOGW(TAG, "page index: byte stall at %u", (unsigned)p);
            end = p + 1;
            break;
        }
        if (cp == '\n') {
            uint32_t cont = reader_soft_break(rd, p);
            if (cont != READER_NO_BREAK && cont <= limit) {
                p = cont;
                continue;
            }
            end = next;
            break;
        }
        if (cp == '\r' || cp_is_invisible(cp)) {
            if (cp == 0x200B && ink) {
                brk = next;
                have_brk = true;
            }
            p = next;
            continue;
        }
        int adv = font_glyph_advance(cp, scale);
        if (cp_is_space(cp)) {
            x += adv;
            p = next;
            if (ink) {
                brk = p;
                have_brk = true;
            }
            prev_cp = ' ';
            continue;
        }
        if (ink && prev_cp != ' ' && can_break_between(prev_cp, cp)) {
            brk = p;
            have_brk = true;
        }
        if (ink && x + adv > max_w) {
            if (x <= max_w && reader_is_hanging_punct(cp)) {
                x += adv; /* hangs past the margin */
                prev_cp = cp;
                p = next;
                continue;
            }
            end = have_brk ? brk : p;
            break;
        }
        x += adv;
        ink = true;
        prev_cp = cp;
        p = next;
    }
    if (end > limit) {
        end = limit;
    }
    if (!glyph) {
        return end;
    }
    /* Second pass: hand out the glyphs of [start, end), joining lines as above. */
    x = indent;
    p = start;
    while (p < end) {
        uint32_t cp = 0;
        uint32_t next = reader_next_cp(rd, p, &cp);
        if (next == p) {
            break;
        }
        if (cp == '\n') {
            uint32_t cont = reader_soft_break(rd, p);
            if (cont == READER_NO_BREAK || cont > end) {
                break;
            }
            p = cont;
            continue;
        }
        if (cp == '\r' || cp_is_invisible(cp)) {
            p = next;
            continue;
        }
        if (!cp_is_space(cp)) {
            glyph(ctx, cp, x);
        }
        x += font_glyph_advance(cp, scale);
        p = next;
    }
    return end;
}

/* Wrap one page starting at p; returns the offset after it (never past limit). */
uint32_t rd_paginate_one(reader_t *rd, uint32_t p, uint32_t limit)
{
    int max_w = rd->layout.width - 2 * rd->layout.margin_x;
    int lines = rd->layout.lines;
    int scale = rd->layout.font_scale;
    (void)reader_text_ensure(rd, p, p + 512u);
    for (int line = 0; line < lines && p < limit; line++) {
        p = reader_layout_line(rd, p, limit, max_w, scale, NULL, NULL);
    }
    return p > limit ? limit : p;
}
