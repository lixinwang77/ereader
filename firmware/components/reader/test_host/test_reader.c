/*
 * Host unit tests for components/reader: line breaking (closing punctuation
 * hanging in the margin, joining of hard-wrapped lines), page index, page
 * cache, TOC and the lazy index of streaming books.
 *
 *   make -C firmware/components/reader/test_host
 *
 * The font is a stand-in: CJK and other non-ASCII = one cell (scale px),
 * ASCII = 5/8 cell, as the firmware's built-in fallback. With scale 36 on the
 * 552 px screen and 24 px margins a line holds exactly 14 CJK characters.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_app_desc.h"
#include "font.h"
#include "reader.h"
#include "reader_priv.h"
#include "storage.h"

/* ---- Minimal test harness ---- */

static int g_checks, g_failed;
static const char *g_test;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] CHECK(%s) failed\n", __FILE__, __LINE__, g_test, #cond);   \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        long long a_ = (long long)(a), b_ = (long long)(b);                                        \
        g_checks++;                                                                                \
        if (a_ != b_) {                                                                            \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] %s == %s failed: %lld != %lld\n", __FILE__, __LINE__,      \
                    g_test, #a, #b, a_, b_);                                                       \
        }                                                                                          \
    } while (0)

#define RUN(fn)                                                                                    \
    do {                                                                                           \
        g_test = #fn;                                                                              \
        int before_ = g_failed;                                                                    \
        fn();                                                                                      \
        printf("%s %s\n", g_failed == before_ ? "ok  " : "FAIL", #fn);                             \
    } while (0)

/* ---- Stand-ins for the firmware pieces the reader links against ---- */

static char g_dir[64];

esp_err_t storage_book_path(const char *id, char *buf, size_t buflen)
{
    int n = snprintf(buf, buflen, "%s/%s.ebk", g_dir, id);
    return (n > 0 && (size_t)n < buflen) ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t d = {.app_elf_sha256 = {1, 2, 3}};
    return &d;
}

int font_glyph_advance(uint32_t cp, int scale)
{
    return cp < 0x80 ? scale * 5 / 8 : scale;
}

/* ---- Helpers ---- */

#define CJK "字"     /* 3 bytes, 2 columns, one cell */
#define CJK_BYTES 3
#define LINE_CHARS 14 /* CJK characters per displayed line */

typedef struct {
    char *s;
    size_t len, cap;
} buf_t;

static void put(buf_t *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->len + n + 1) * 2;
        b->s = realloc(b->s, b->cap);
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = '\0';
}

static void puts_(buf_t *b, const char *s)
{
    put(b, s, strlen(s));
}

static void putf(buf_t *b, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    put(b, tmp, (size_t)n);
}

static void rep(buf_t *b, const char *unit, int n)
{
    for (int i = 0; i < n; i++) {
        puts_(b, unit);
    }
}

static void put_cp(buf_t *b, uint32_t cp)
{
    char t[4];
    size_t n;
    if (cp < 0x80) {
        t[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        t[0] = (char)(0xC0 | (cp >> 6));
        t[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        t[0] = (char)(0xE0 | (cp >> 12));
        t[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        t[0] = (char)(0xF0 | (cp >> 18));
        t[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        t[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    put(b, t, n);
}

static const reader_layout_t k_layout = {
    .font_scale = 36, .line_extra = 0, .lines = 13, .width = 552, .margin_x = 24,
};

/* Reader over an in-RAM body, as reader_open() leaves it before pagination. */
static void ram_reader(reader_t *rd, const char *text, size_t len, int lines)
{
    memset(rd, 0, sizeof(*rd));
    rd->text = malloc(len + 1);
    memcpy(rd->text, text, len);
    rd->text[len] = '\0';
    rd->text_len = len;
    rd->layout = k_layout;
    rd->layout.lines = lines;
    rd_line_cache_reset();
    rd_book_reset();
}

/* End of the page starting at 0. */
static uint32_t first_page_end(const char *text, int lines)
{
    reader_t rd;
    ram_reader(&rd, text, strlen(text), lines);
    uint32_t end = rd_paginate_one(&rd, 0, (uint32_t)rd.text_len);
    reader_close(&rd);
    return end;
}

/* reader_soft_break() at the n-th newline (0-based) of text. */
static uint32_t soft_break_at(const char *text, int nth, uint32_t *nl_out)
{
    reader_t rd;
    ram_reader(&rd, text, strlen(text), 13);
    const char *p = text;
    for (int i = 0; i <= nth; i++) {
        p = strchr(i ? p + 1 : p, '\n');
    }
    uint32_t nl = (uint32_t)(p - text);
    if (nl_out) {
        *nl_out = nl;
    }
    uint32_t r = reader_soft_break(&rd, nl);
    reader_close(&rd);
    return r;
}

typedef struct {
    uint32_t pos;
    const char *title;
} toc_entry_t;

static uint32_t crc32_of(const char *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint8_t)p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

/* Same layout as the 传书 page writes (see ebk_read_info / load_toc_from_ebk). */
static void write_ebk(const char *id, const char *title, const char *text, size_t len,
                      const toc_entry_t *toc, uint32_t n_toc)
{
    char path[160];
    storage_book_path(id, path, sizeof(path));
    FILE *f = fopen(path, "wb");
    uint16_t version = 1, flags = 0, tl = (uint16_t)strlen(title), al = 0;
    fwrite("EBK1", 1, 4, f);
    fwrite(&version, 2, 1, f);
    fwrite(&flags, 2, 1, f);
    fwrite(&tl, 2, 1, f);
    fwrite(title, 1, tl, f);
    fwrite(&al, 2, 1, f);
    long fields = ftell(f);
    uint32_t zero[5] = {0};
    fwrite(zero, 4, 5, f); /* chapter_cnt, toc_offset, text_offset, text_len, crc */
    uint32_t toc_off = (uint32_t)ftell(f);
    for (uint32_t i = 0; i < n_toc; i++) {
        uint16_t l = (uint16_t)strlen(toc[i].title);
        fwrite(&toc[i].pos, 4, 1, f);
        fwrite(&l, 2, 1, f);
        fwrite(toc[i].title, 1, l, f);
    }
    uint32_t text_off = (uint32_t)ftell(f);
    fwrite(text, 1, len, f);
    uint32_t hdr[5] = {n_toc, toc_off, text_off, (uint32_t)len, crc32_of(text, len)};
    fseek(f, fields, SEEK_SET);
    fwrite(hdr, 4, 5, f);
    fclose(f);
}

static void remove_book(const char *id)
{
    char path[200];
    snprintf(path, sizeof(path), "%s/%s.ebk", g_dir, id);
    unlink(path);
    snprintf(path, sizeof(path), "%s/%s.pages", g_dir, id);
    unlink(path);
}

static bool file_exists(const char *id, const char *ext)
{
    char path[200];
    snprintf(path, sizeof(path), "%s/%s%s", g_dir, id, ext);
    struct stat st;
    return stat(path, &st) == 0;
}

/* Pages cover the body in order, each start inside it. */
static void check_page_index(const reader_t *rd)
{
    CHECK(rd->page_count > 0);
    CHECK_EQ(rd->page_starts[0], 0);
    for (size_t i = 1; i < rd->page_count; i++) {
        if (rd->page_starts[i] <= rd->page_starts[i - 1] || rd->page_starts[i] >= rd->text_len) {
            CHECK(!"page starts ascending and inside the body");
            return;
        }
    }
}

/* A long book: chapters of hard-wrapped (20 CJK per source line) paragraphs. */
static void make_book(buf_t *b, int chapters, int paras_per_chapter)
{
    static const char *nums[] = {"一", "二", "三", "四", "五", "六", "七", "八", "九", "十"};
    for (int c = 0; c < chapters; c++) {
        if (c < 10) {
            putf(b, "第%s章 标题%d\n\n", nums[c], c + 1);
        } else {
            putf(b, "第%d章 标题%d\n\n", c + 1, c + 1);
        }
        for (int p = 0; p < paras_per_chapter; p++) {
            puts_(b, "　　");
            rep(b, CJK, 18);
            puts_(b, "\n");
            for (int l = 0; l < 3; l++) {
                rep(b, CJK, 20);
                puts_(b, "\n");
            }
            rep(b, CJK, 7 + (p % 5));
            puts_(b, "。\n\n");
        }
    }
}

/* ---- Line end: closing punctuation hangs in the margin ---- */

static void test_line_fits_fourteen(void)
{
    buf_t b = {0};
    rep(&b, CJK, 20);
    CHECK_EQ(first_page_end(b.s, 1), LINE_CHARS * CJK_BYTES);
    free(b.s);
}

static void test_closing_punct_hangs(void)
{
    static const uint32_t hang[] = {0x3001, 0x3002, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF01,
                                    0xFF1F, 0x300D, 0x300F, 0x300B, 0x3009, 0xFF09, 0x201D,
                                    0x2019};
    for (size_t i = 0; i < sizeof(hang) / sizeof(hang[0]); i++) {
        buf_t b = {0};
        rep(&b, CJK, LINE_CHARS);
        put_cp(&b, hang[i]);
        rep(&b, CJK, 3);
        size_t mark = b.len - 3 * CJK_BYTES;
        CHECK(reader_is_hanging_punct(hang[i]));
        CHECK_EQ(first_page_end(b.s, 1), mark); /* the mark stays on the full line */
        free(b.s);
    }
}

static void test_opening_punct_does_not_hang(void)
{
    static const uint32_t open[] = {0x300C /* 「 */, 0x300E /* 『 */, 0x300A /* 《 */,
                                    0xFF08 /* （ */, 0x201C /* “ */, 0x5B57 /* 字 */};
    for (size_t i = 0; i < sizeof(open) / sizeof(open[0]); i++) {
        buf_t b = {0};
        rep(&b, CJK, LINE_CHARS);
        put_cp(&b, open[i]);
        rep(&b, CJK, 3);
        CHECK(!reader_is_hanging_punct(open[i]));
        CHECK_EQ(first_page_end(b.s, 1), LINE_CHARS * CJK_BYTES);
        free(b.s);
    }
}

static void test_only_one_mark_hangs(void)
{
    buf_t b = {0};
    rep(&b, CJK, LINE_CHARS);
    puts_(&b, "。”字");
    /* 。 could hang, but ” may not start a line either: the last 字 moves down with both. */
    CHECK_EQ(first_page_end(b.s, 1), (LINE_CHARS - 1) * CJK_BYTES);
    free(b.s);
}

static void test_ascii_width(void)
{
    /* ASCII is 22 px at scale 36: 22 fit in 504 px. */
    buf_t b = {0};
    rep(&b, "a", 40);
    CHECK_EQ(first_page_end(b.s, 1), 22);
    free(b.s);
}

/* ---- Line breaking: words, punctuation rules, 4-byte UTF-8 ---- */

#define LINE_W (552 - 2 * 24)

/* Line ends of text, laid out one line at a time. */
static int line_ends(const char *text, uint32_t *ends, int max)
{
    reader_t rd;
    ram_reader(&rd, text, strlen(text), 13);
    int n = 0;
    uint32_t p = 0;
    while (p < rd.text_len && n < max) {
        uint32_t q = reader_layout_line(&rd, p, (uint32_t)rd.text_len, LINE_W, 36, NULL, NULL);
        if (q <= p) {
            break;
        }
        ends[n++] = q;
        p = q;
    }
    reader_close(&rd);
    return n;
}

typedef struct {
    uint32_t cp[64];
    int x[64];
    int n;
} glyphs_t;

static void collect_glyph(void *ctx, uint32_t cp, int x)
{
    glyphs_t *g = ctx;
    if (g->n < 64) {
        g->cp[g->n] = cp;
        g->x[g->n] = x;
        g->n++;
    }
}

/* Glyphs of the first line of text. */
static uint32_t first_line_glyphs(const char *text, glyphs_t *g)
{
    reader_t rd;
    ram_reader(&rd, text, strlen(text), 13);
    memset(g, 0, sizeof(*g));
    uint32_t q = reader_layout_line(&rd, 0, (uint32_t)rd.text_len, LINE_W, 36, collect_glyph, g);
    reader_close(&rd);
    return q;
}

static bool is_alpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static void test_english_words_stay_whole(void)
{
    const char *text = "The quick brown fox jumps over the lazy dog, and then the "
                       "extraordinarily patient reader turns another page (slowly).";
    uint32_t ends[32];
    int n = line_ends(text, ends, 32);
    CHECK(n >= 4);
    size_t len = strlen(text);
    for (int i = 0; i < n; i++) {
        uint32_t e = ends[i];
        if (e >= len) {
            continue;
        }
        /* Every line ends after a space, never inside a word or before its comma. */
        CHECK(text[e - 1] == ' ');
        CHECK(text[e] != ' ');
        CHECK(is_alpha(text[e]) || text[e] == '(');
    }
    CHECK_EQ(ends[n - 1], len);
}

static void test_long_word_is_cut(void)
{
    buf_t b = {0};
    rep(&b, "a", 60);
    uint32_t ends[8];
    int n = line_ends(b.s, ends, 8);
    CHECK_EQ(n, 3);
    CHECK_EQ(ends[0], 22);
    CHECK_EQ(ends[1], 44);
    free(b.s);
}

static void test_word_moves_after_cjk(void)
{
    /* 12 CJK = 432 px; "hello" (110 px) would overflow: it starts the next line whole. */
    buf_t b = {0};
    rep(&b, CJK, 12);
    puts_(&b, "hello world");
    CHECK_EQ(first_page_end(b.s, 1), 12 * CJK_BYTES);
    free(b.s);
}

static void test_hyphen_breaks(void)
{
    /* "aaaaaaaaaaaaaaaaaa-bbbbbbbbbb": the line may end after the hyphen. */
    buf_t b = {0};
    rep(&b, "a", 18);
    puts_(&b, "-bbbbbbbbbb");
    CHECK_EQ(first_page_end(b.s, 1), 19);
    free(b.s);
}

static void test_opening_punct_moves_down(void)
{
    static const uint32_t open[] = {0x201C /* “ */, 0x300C /* 「 */, 0xFF08 /* （ */,
                                    0x300A /* 《 */, 0x3010 /* 【 */};
    for (size_t i = 0; i < sizeof(open) / sizeof(open[0]); i++) {
        /* 13 字 + opener fill the line exactly; the next 字 does not fit. */
        buf_t b = {0};
        rep(&b, CJK, LINE_CHARS - 1);
        put_cp(&b, open[i]);
        rep(&b, CJK, 3);
        CHECK_EQ(first_page_end(b.s, 1), (LINE_CHARS - 1) * CJK_BYTES);
        free(b.s);
    }
}

static void test_two_openers_move_down(void)
{
    buf_t b = {0};
    rep(&b, CJK, LINE_CHARS - 2);
    puts_(&b, "“「字字");
    CHECK_EQ(first_page_end(b.s, 1), (LINE_CHARS - 2) * CJK_BYTES);
    free(b.s);
}

static void test_closer_that_cannot_hang(void)
{
    /* 】 does not hang: the 字 before it moves down with it. */
    buf_t b = {0};
    rep(&b, CJK, LINE_CHARS);
    puts_(&b, "】字");
    CHECK_EQ(first_page_end(b.s, 1), (LINE_CHARS - 1) * CJK_BYTES);
    free(b.s);
}

static void test_ellipsis_stays_together(void)
{
    /* 13 字 + …… : the second … does not fit, …… cannot be split nor start a line. */
    buf_t b = {0};
    rep(&b, CJK, LINE_CHARS - 1);
    puts_(&b, "……字");
    CHECK_EQ(first_page_end(b.s, 1), (LINE_CHARS - 2) * CJK_BYTES);
    free(b.s);
}

static void test_no_line_starts_with_closer(void)
{
    /* Dialogue-heavy text: no line may start with closing or end with opening punctuation. */
    buf_t b = {0};
    for (int i = 0; i < 40; i++) {
        rep(&b, CJK, i % 9 + 1);
        puts_(&b, i % 3 ? "：“" : "，");
        rep(&b, CJK, i % 7 + 2);
        puts_(&b, i % 2 ? "。”" : "！」");
    }
    reader_t rd;
    ram_reader(&rd, b.s, b.len, 13);
    uint32_t p = 0;
    int lines = 0;
    while (p < rd.text_len) {
        uint32_t q = reader_layout_line(&rd, p, (uint32_t)rd.text_len, LINE_W, 36, NULL, NULL);
        CHECK(q > p);
        if (q <= p) {
            break;
        }
        uint32_t cp = 0;
        if (q < rd.text_len) {
            reader_next_cp(&rd, q, &cp);
            CHECK(cp != 0x3002 && cp != 0x201D && cp != 0xFF0C && cp != 0xFF01 && cp != 0x300D &&
                  cp != 0xFF1A);
        }
        /* Last character of the line. */
        uint32_t s = q;
        do {
            s--;
        } while (s > p && (b.s[s] & 0xC0) == 0x80);
        reader_next_cp(&rd, s, &cp);
        CHECK(cp != 0x201C && cp != 0x300C);
        p = q;
        lines++;
    }
    CHECK(lines > 20);
    reader_close(&rd);
    free(b.s);
}

static void test_four_byte_utf8(void)
{
    /* 𠮷 (U+20BB7) and an emoji are one glyph each, of 4 bytes. */
    glyphs_t g;
    const char *text = "字\xF0\xA0\xAE\xB7字\xF0\x9F\x98\x80字";
    uint32_t end = first_line_glyphs(text, &g);
    CHECK_EQ(end, strlen(text));
    CHECK_EQ(g.n, 5);
    CHECK_EQ(g.cp[1], 0x20BB7);
    CHECK_EQ(g.cp[3], 0x1F600);
    CHECK_EQ(g.x[1], 36);
    CHECK_EQ(g.x[4], 4 * 36);

    reader_t rd;
    ram_reader(&rd, text, strlen(text), 13);
    uint32_t cp = 0;
    CHECK_EQ(reader_next_cp(&rd, 3, &cp), 7);
    CHECK_EQ(cp, 0x20BB7);
    reader_close(&rd);
}

static void test_bad_utf8_keeps_newline(void)
{
    /* A cut-off sequence decodes byte by byte; the newline after it still ends the line. */
    reader_t rd;
    const char *text = "\xE5\xAD\nab\xF0\x9F\n";
    ram_reader(&rd, text, strlen(text), 13);
    uint32_t cp = 0;
    CHECK_EQ(reader_next_cp(&rd, 0, &cp), 1);
    CHECK_EQ(cp, 0xFFFD);
    uint32_t q = reader_layout_line(&rd, 0, (uint32_t)rd.text_len, LINE_W, 36, NULL, NULL);
    CHECK_EQ(q, 3);
    CHECK_EQ(reader_next_cp(&rd, 5, &cp), 6);
    CHECK_EQ(cp, 0xFFFD);
    reader_close(&rd);
}

static void test_invisible_marks_skipped(void)
{
    /* BOM, variation selector 16 and a zero-width joiner draw nothing and take no room. */
    glyphs_t g;
    first_line_glyphs("\xEF\xBB\xBF字\xEF\xB8\x8F\xE2\x80\x8D字", &g);
    CHECK_EQ(g.n, 2);
    CHECK_EQ(g.x[1], 36);
}

static void test_glyphs_match_line(void)
{
    /* The drawing pass hands out exactly the line pagination measured, spaces left out. */
    glyphs_t g;
    const char *text = "Hello world, this line wraps somewhere";
    uint32_t end = first_line_glyphs(text, &g);
    int letters = 0;
    for (uint32_t i = 0; i < end; i++) {
        letters += text[i] != ' ';
    }
    CHECK_EQ(g.n, letters);
    CHECK(g.x[g.n - 1] + 22 <= LINE_W);
}

/* ---- Hard line breaks: when a newline only wraps a line ---- */

static void test_wrapped_lines_join(void)
{
    buf_t b = {0};
    rep(&b, CJK, 25);
    puts_(&b, "\n");
    rep(&b, CJK, 25);
    puts_(&b, "\n");
    rep(&b, CJK, 25);
    uint32_t nl;
    uint32_t r = soft_break_at(b.s, 1, &nl);
    CHECK_EQ(r, nl + 1);
    free(b.s);
}

static void test_blank_line_breaks(void)
{
    buf_t b = {0};
    rep(&b, CJK, 25);
    puts_(&b, "\n\n");
    rep(&b, CJK, 25);
    CHECK_EQ(soft_break_at(b.s, 0, NULL), READER_NO_BREAK);
    free(b.s);
}

static void test_heading_breaks(void)
{
    static const char *heads[] = {"第二章 归来", "第十二回 夜宴", "第3节", "第一百零八卷"};
    for (size_t i = 0; i < sizeof(heads) / sizeof(heads[0]); i++) {
        buf_t b = {0};
        rep(&b, CJK, 25);
        puts_(&b, "\n");
        rep(&b, CJK, 25);
        puts_(&b, "\n");
        puts_(&b, heads[i]);
        CHECK_EQ(soft_break_at(b.s, 1, NULL), READER_NO_BREAK);
        free(b.s);
    }
    /* 第 + number + another word is ordinary text and joins. */
    buf_t b = {0};
    rep(&b, CJK, 25);
    puts_(&b, "\n");
    rep(&b, CJK, 25);
    puts_(&b, "\n第二天他来了");
    uint32_t nl;
    CHECK_EQ(soft_break_at(b.s, 1, &nl), nl + 1);
    free(b.s);
}

static void test_short_lines_break(void)
{
    /* 19 CJK = 38 columns: below the 40-column minimum, a real line break. */
    buf_t b = {0};
    for (int i = 0; i < 4; i++) {
        rep(&b, CJK, 19);
        puts_(&b, "\n");
    }
    CHECK_EQ(soft_break_at(b.s, 1, NULL), READER_NO_BREAK);
    free(b.s);
    /* 20 CJK = 40 columns joins. */
    buf_t c = {0};
    for (int i = 0; i < 4; i++) {
        rep(&c, CJK, 20);
        puts_(&c, "\n");
    }
    uint32_t nl;
    CHECK_EQ(soft_break_at(c.s, 1, &nl), nl + 1);
    free(c.s);
}

static void test_paragraph_end_breaks(void)
{
    /* Line before the newline must be within 4 columns of the widest nearby line. */
    struct {
        int last;
        bool joins;
    } cases[] = {{10, false}, {22, false}, {23, true}, {25, true}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        buf_t b = {0};
        rep(&b, CJK, 25);
        puts_(&b, "\n");
        rep(&b, CJK, 25);
        puts_(&b, "\n");
        rep(&b, CJK, cases[i].last);
        puts_(&b, "\n");
        rep(&b, CJK, 25);
        uint32_t nl;
        uint32_t r = soft_break_at(b.s, 2, &nl);
        if (cases[i].joins) {
            CHECK_EQ(r, nl + 1);
        } else {
            CHECK_EQ(r, READER_NO_BREAK);
        }
        free(b.s);
    }
}

static void test_indent_starts_paragraph(void)
{
    buf_t b = {0};
    rep(&b, CJK, 25);
    puts_(&b, "\n");
    rep(&b, CJK, 25);
    puts_(&b, "\n　　");
    rep(&b, CJK, 25);
    CHECK_EQ(soft_break_at(b.s, 1, NULL), READER_NO_BREAK);
    free(b.s);
}

static void test_indented_block_joins_without_indent(void)
{
    /* Every line indented (verse, quotation): join and skip the repeated indent. */
    buf_t b = {0};
    for (int i = 0; i < 3; i++) {
        puts_(&b, "　　");
        rep(&b, CJK, 24);
        puts_(&b, "\n");
    }
    uint32_t nl;
    uint32_t r = soft_break_at(b.s, 1, &nl);
    CHECK_EQ(r, nl + 1 + 2 * CJK_BYTES);
    free(b.s);
}

/* Newlines of text that reader_soft_break() joins. */
static int joined_newlines(const char *text)
{
    reader_t rd;
    ram_reader(&rd, text, strlen(text), 13);
    int n = 0;
    for (const char *p = strchr(text, '\n'); p; p = strchr(p + 1, '\n')) {
        n += reader_soft_break(&rd, (uint32_t)(p - text)) != READER_NO_BREAK;
    }
    reader_close(&rd);
    return n;
}

/* One paragraph per line of 5..64 CJK, uneven like a novel's: many paragraphs are longer
 * than the ones around them, which the old local width rule took for wrapped lines. */
static void make_par_per_line(buf_t *b, int paras, bool indent)
{
    for (int p = 0; p < paras; p++) {
        if (indent) {
            puts_(b, "　　");
        }
        rep(b, CJK, 5 + (p * 37) % 60);
        puts_(b, "。\n");
    }
}

static void test_par_per_line_never_joins(void)
{
    buf_t a = {0}, b = {0};
    make_par_per_line(&a, 60, true);
    make_par_per_line(&b, 60, false);
    CHECK_EQ(joined_newlines(a.s), 0);
    CHECK_EQ(joined_newlines(b.s), 0);
    free(a.s);
    free(b.s);
}

/* Hard-wrapped book (24 CJK a line), indented paragraphs: one that fits on a single full line is
 * still its own paragraph when the next is indented too. */
static void test_indented_par_after_full_line_breaks(void)
{
    buf_t b = {0};
    for (int p = 0; p < 10; p++) {
        puts_(&b, "　　");
        rep(&b, CJK, 22);
        puts_(&b, "\n");
        rep(&b, CJK, 24);
        puts_(&b, "\n");
        rep(&b, CJK, 3 + p);
        puts_(&b, "。\n");
    }
    size_t one_line = b.len;
    puts_(&b, "　　");
    rep(&b, CJK, 21);
    puts_(&b, "。\n　　");
    rep(&b, CJK, 22);
    puts_(&b, "\n");
    rep(&b, CJK, 10);
    puts_(&b, "。\n");
    /* Every wrap joins (2 per paragraph, 1 in the last); the one-line paragraph stays. */
    CHECK_EQ(joined_newlines(b.s), 21);
    reader_t rd;
    ram_reader(&rd, b.s, b.len, 13);
    uint32_t nl = (uint32_t)(strchr(b.s + one_line, '\n') - b.s);
    CHECK_EQ(reader_soft_break(&rd, nl), READER_NO_BREAK);
    reader_close(&rd);
    free(b.s);
}

static void test_two_wrap_widths_join(void)
{
    /* Parts wrapped at 30, 35 and 40 CJK (no width has half the lines): still hard-wrapped. */
    static const int widths[] = {30, 35, 40};
    buf_t b = {0};
    for (int part = 0; part < 3; part++) {
        for (int p = 0; p < 4; p++) {
            puts_(&b, "　　");
            rep(&b, CJK, widths[part] - 2);
            puts_(&b, "\n");
            rep(&b, CJK, widths[part]);
            puts_(&b, "\n");
            rep(&b, CJK, 5);
            puts_(&b, "。\n");
        }
    }
    CHECK_EQ(joined_newlines(b.s), 24);
    free(b.s);
}

static void test_unindented_pars_get_indent(void)
{
    const int scale = k_layout.font_scale;
    buf_t b = {0};
    puts_(&b, "第一章 开始\n");
    make_par_per_line(&b, 12, false);
    reader_t rd;
    ram_reader(&rd, b.s, b.len, 13);
    const char *second = strchr(b.s, '\n') + 1;
    const char *third = strchr(second, '\n') + 1;
    CHECK_EQ(reader_para_indent(&rd, 0, scale), 0); /* the heading */
    CHECK_EQ(reader_para_indent(&rd, (uint32_t)(second - b.s), scale), 2 * scale);
    CHECK_EQ(reader_para_indent(&rd, (uint32_t)(third - b.s), scale), 2 * scale);
    CHECK_EQ(reader_para_indent(&rd, (uint32_t)(third - b.s) + CJK_BYTES, scale), 0);
    /* The page wraps after the indent: a 12 + 2 cell first line (third line: 42 CJK). */
    uint32_t p = (uint32_t)(third - b.s);
    rd.layout.lines = 1;
    CHECK_EQ(rd_paginate_one(&rd, p, (uint32_t)rd.text_len), p + 12 * CJK_BYTES);
    reader_close(&rd);
    free(b.s);

    /* Paragraphs that carry their own indent get none added. */
    buf_t c = {0};
    make_par_per_line(&c, 12, true);
    ram_reader(&rd, c.s, c.len, 13);
    const char *l2 = strchr(c.s, '\n') + 1;
    CHECK_EQ(reader_para_indent(&rd, (uint32_t)(l2 - c.s), scale), 0);
    reader_close(&rd);
    free(c.s);

    /* Hard-wrapped and unindented: the paragraph start is indented, its wrapped lines are not
     * starts at all. */
    buf_t d = {0};
    for (int i = 0; i < 10; i++) {
        rep(&d, CJK, 25);
        puts_(&d, "\n");
        rep(&d, CJK, 25);
        puts_(&d, "\n");
        rep(&d, CJK, 4);
        puts_(&d, "。\n\n");
    }
    ram_reader(&rd, d.s, d.len, 13);
    const char *wrap = strchr(d.s, '\n') + 1;
    const char *par2 = strstr(d.s, "\n\n") + 2;
    CHECK_EQ(reader_para_indent(&rd, 0, scale), 2 * scale);
    CHECK_EQ(reader_para_indent(&rd, (uint32_t)(wrap - d.s), scale), 0);
    CHECK_EQ(reader_para_indent(&rd, (uint32_t)(par2 - d.s), scale), 2 * scale);
    reader_close(&rd);
    free(d.s);

    /* A short text (fewer than 8 paragraphs) is left as written. */
    CHECK_EQ(first_page_end("字字字字字字字字字字字字字字字字", 1), LINE_CHARS * CJK_BYTES);
}

static void test_non_cjk_lines_break(void)
{
    buf_t a = {0};
    rep(&a, "a", 60);
    puts_(&a, "\n");
    rep(&a, "a", 60);
    CHECK_EQ(soft_break_at(a.s, 0, NULL), READER_NO_BREAK);
    free(a.s);

    buf_t d = {0};
    rep(&d, CJK, 25);
    puts_(&d, "\n");
    rep(&d, "-", 50);
    puts_(&d, "\n");
    rep(&d, CJK, 25);
    CHECK_EQ(soft_break_at(d.s, 1, NULL), READER_NO_BREAK); /* a rule never joins */
    free(d.s);
}

static void test_crlf_wrapped_lines_join(void)
{
    buf_t b = {0};
    rep(&b, CJK, 25);
    puts_(&b, "\r\n");
    rep(&b, CJK, 25);
    puts_(&b, "\r\n");
    rep(&b, CJK, 25);
    uint32_t nl;
    CHECK_EQ(soft_break_at(b.s, 1, &nl), nl + 1);
    CHECK_EQ(soft_break_at("字\r\n\r\n字", 0, NULL), READER_NO_BREAK);
    free(b.s);
}

static void test_first_line_joins(void)
{
    /* The book's first line (offset 0) follows the same rules as any other. */
    buf_t b = {0};
    rep(&b, CJK, 25);
    puts_(&b, "\n");
    rep(&b, CJK, 25);
    puts_(&b, "\n");
    rep(&b, CJK, 25);
    uint32_t nl;
    CHECK_EQ(soft_break_at(b.s, 0, &nl), nl + 1);
    free(b.s);

    buf_t c = {0};
    for (int i = 0; i < 3; i++) {
        puts_(&c, "　　");
        rep(&c, CJK, 24);
        puts_(&c, "\n");
    }
    CHECK_EQ(soft_break_at(c.s, 0, &nl), nl + 1 + 2 * CJK_BYTES);
    free(c.s);

    /* A short first line (a title) still stands alone. */
    buf_t d = {0};
    puts_(&d, "书名\n");
    rep(&d, CJK, 25);
    puts_(&d, "\n");
    rep(&d, CJK, 25);
    CHECK_EQ(soft_break_at(d.s, 0, NULL), READER_NO_BREAK);
    free(d.s);

    /* First page: 2 source lines × 20 CJK join into 3 displayed lines (14 + 14 + 12). */
    buf_t e = {0};
    rep(&e, CJK, 20);
    puts_(&e, "\n");
    rep(&e, CJK, 20);
    puts_(&e, "\n\n");
    rep(&e, CJK, 20);
    CHECK_EQ(first_page_end(e.s, 3), 2 * 20 * CJK_BYTES + 2);
    free(e.s);
}

static void test_page_uses_joined_lines(void)
{
    /* 5 source lines × 20 CJK = 100 CJK. Joined: 8 displayed lines (7 × 14 + 2).
     * Not joined it would take 10 (each 20 → 14 + 6). */
    buf_t b = {0};
    for (int i = 0; i < 5; i++) {
        rep(&b, CJK, 20);
        puts_(&b, "\n");
    }
    CHECK_EQ(first_page_end(b.s, 8), b.len);
    CHECK(first_page_end(b.s, 7) < b.len);
    /* Unjoinable (19 CJK) lines take 2 displayed lines each. */
    buf_t c = {0};
    for (int i = 0; i < 5; i++) {
        rep(&c, CJK, 19);
        puts_(&c, "\n");
    }
    CHECK_EQ(first_page_end(c.s, 10), c.len);
    CHECK(first_page_end(c.s, 9) < c.len);
    free(b.s);
    free(c.s);
}

/* ---- Streaming window gives the same pages as the body in RAM ---- */

static void test_stream_window_matches_ram(void)
{
    buf_t b = {0};
    make_book(&b, 12, 120); /* ~700 KB: several 256 KB window loads */
    CHECK(b.len > 3 * READER_TEXT_WIN_SIZE / 2);

    reader_t ram;
    ram_reader(&ram, b.s, b.len, 13);
    size_t n_ram = 0, cap = 4096;
    uint32_t *pages = malloc(cap * sizeof(uint32_t));
    for (uint32_t p = 0; p < ram.text_len;) {
        if (n_ram == cap) {
            cap *= 2;
            pages = realloc(pages, cap * sizeof(uint32_t));
        }
        pages[n_ram++] = p;
        uint32_t q = rd_paginate_one(&ram, p, (uint32_t)ram.text_len);
        p = q > p ? q : p + 1;
    }
    reader_close(&ram);

    char path[160];
    snprintf(path, sizeof(path), "%s/stream.txt", g_dir);
    FILE *f = fopen(path, "wb");
    fputs("HEADER", f);
    fwrite(b.s, 1, b.len, f);
    fclose(f);
    reader_t st;
    memset(&st, 0, sizeof(st));
    st.text_streaming = true;
    st.text_len = b.len;
    snprintf(st.text_path, sizeof(st.text_path), "%s", path);
    st.text_file_off = 6;
    st.text_win = malloc(READER_TEXT_WIN_SIZE);
    st.layout = k_layout;
    rd_line_cache_reset();
    size_t n = 0;
    bool same = true;
    for (uint32_t p = 0; p < st.text_len;) {
        if (n >= n_ram || pages[n] != p) {
            same = false;
            break;
        }
        n++;
        uint32_t q = rd_paginate_one(&st, p, (uint32_t)st.text_len);
        p = q > p ? q : p + 1;
    }
    CHECK(same);
    CHECK_EQ(n, n_ram);
    reader_close(&st);
    unlink(path);
    free(pages);
    free(b.s);
}

/* ---- Chapter holding an offset (目录 opens on the chapter being read) ---- */

static void test_chapter_for_offset(void)
{
    reader_chapter_t ch[4] = {
        {.text_pos = 100}, {.text_pos = 500}, {.text_pos = 500}, {.text_pos = 2000}};
    reader_t rd = {.chapters = ch, .chapter_count = 4};
    CHECK_EQ(reader_chapter_for_offset(&rd, 0), 0);    /* preface before chapter 1 */
    CHECK_EQ(reader_chapter_for_offset(&rd, 100), 0);
    CHECK_EQ(reader_chapter_for_offset(&rd, 499), 0);
    CHECK_EQ(reader_chapter_for_offset(&rd, 500), 2);  /* empty chapter: the later one */
    CHECK_EQ(reader_chapter_for_offset(&rd, 1999), 2);
    CHECK_EQ(reader_chapter_for_offset(&rd, 2000), 3);
    CHECK_EQ(reader_chapter_for_offset(&rd, 900000), 3);

    /* TOC listed out of order: still the nearest heading above. */
    reader_chapter_t mix[3] = {{.text_pos = 0}, {.text_pos = 3000}, {.text_pos = 1000}};
    reader_t m = {.chapters = mix, .chapter_count = 3};
    CHECK_EQ(reader_chapter_for_offset(&m, 1500), 2);
    CHECK_EQ(reader_chapter_for_offset(&m, 3500), 1);
    CHECK_EQ(reader_chapter_for_offset(&m, 500), 0);

    reader_t none = {0};
    CHECK_EQ(reader_chapter_for_offset(&none, 1234), 0);
}

/* ---- Opening books: page index, cache, TOC, turning ---- */

static void test_open_ram_book(void)
{
    buf_t b = {0};
    make_book(&b, 3, 40);
    write_ebk("ram1", "测试书", b.s, b.len, NULL, 0);

    reader_t rd = {.layout = k_layout};
    char title[STORAGE_TITLE_MAX];
    CHECK_EQ(reader_open(&rd, "ram1", title, sizeof(title)), ESP_OK);
    CHECK(strcmp(title, "测试书") == 0);
    CHECK(reader_has_body(&rd));
    CHECK(!reader_is_lazy(&rd));
    CHECK(!reader_index_pending(&rd));
    CHECK_EQ(rd.text_len, b.len);
    check_page_index(&rd);
    CHECK(file_exists("ram1", ".pages"));

    /* Heuristic TOC: the three 第…章 lines. */
    CHECK_EQ(rd.chapter_count, 3);
    if (rd.chapter_count == 3) {
        CHECK_EQ(rd.chapters[0].text_pos, 0);
        CHECK(strcmp(rd.chapters[0].title, "第一章 标题1") == 0);
        CHECK(strcmp(rd.chapters[2].title, "第三章 标题3") == 0);
        CHECK(memcmp(b.s + rd.chapters[1].text_pos, "第二章", strlen("第二章")) == 0);

        /* Reading the last page: the TOC opens on 第三章, not 第一章. */
        reader_goto(&rd, (uint32_t)rd.text_len - 1);
        CHECK_EQ(reader_chapter_for_offset(&rd, (uint32_t)rd.text_offset), 2);
        reader_goto(&rd, (rd.chapters[1].text_pos + rd.chapters[2].text_pos) / 2);
        CHECK_EQ(reader_chapter_for_offset(&rd, (uint32_t)rd.text_offset), 1);
    }

    /* Each page holds no more than lines × 14 CJK of text. */
    for (size_t i = 0; i + 1 < rd.page_count; i++) {
        CHECK(rd.page_starts[i + 1] - rd.page_starts[i] <= 13u * 15u * CJK_BYTES + 13u);
    }

    /* Turn through every page and back. */
    reader_goto(&rd, 0);
    size_t turns = 0;
    while (reader_turn(&rd, +1)) {
        turns++;
    }
    CHECK_EQ(turns, rd.page_count - 1);
    CHECK_EQ(rd.text_offset, rd.page_starts[rd.page_count - 1]);
    uint32_t s, e;
    CHECK(reader_page_range(&rd, &s, &e));
    CHECK_EQ(s, rd.page_starts[rd.page_count - 1]);
    CHECK_EQ(e, rd.text_len);
    while (reader_turn(&rd, -1)) {
        turns--;
    }
    CHECK_EQ(turns, 0);
    CHECK_EQ(rd.text_offset, 0);

    /* goto lands on the page holding the offset. */
    uint32_t mid = (uint32_t)(b.len / 2);
    reader_goto(&rd, mid);
    CHECK(rd.text_offset <= mid);
    CHECK(reader_page_range(&rd, &s, &e));
    CHECK(s == rd.text_offset && mid < e);
    CHECK_EQ(reader_page_for_offset(&rd, mid), rd.page_index);

    /* Fewer lines per page: more pages, still on the page holding the offset. */
    size_t pages13 = rd.page_count;
    uint32_t keep = (uint32_t)rd.text_offset;
    rd.layout.lines = 6;
    reader_relayout(&rd);
    CHECK(rd.page_count > pages13 * 2);
    check_page_index(&rd);
    CHECK(reader_page_range(&rd, &s, &e));
    CHECK(s <= keep && keep < e);
    reader_close(&rd);
    CHECK(!reader_has_body(&rd));
    CHECK_EQ(rd.id[0], '\0');
    free(b.s);
}

static void test_page_cache_reused(void)
{
    buf_t b = {0};
    make_book(&b, 2, 30);
    write_ebk("cache1", "缓存", b.s, b.len, NULL, 0);
    reader_t rd = {.layout = k_layout};
    CHECK_EQ(reader_open(&rd, "cache1", NULL, 0), ESP_OK);
    size_t n = rd.page_count;
    uint32_t *first = malloc(n * sizeof(uint32_t));
    memcpy(first, rd.page_starts, n * sizeof(uint32_t));
    size_t chapters = rd.chapter_count;
    reader_close(&rd);

    /* Reopen: TOC and pages come from {id}.pages and match. */
    CHECK_EQ(reader_open(&rd, "cache1", NULL, 0), ESP_OK);
    CHECK_EQ(rd.page_count, n);
    CHECK(rd.page_count == n && memcmp(rd.page_starts, first, n * sizeof(uint32_t)) == 0);
    CHECK_EQ(rd.chapter_count, chapters);
    reader_close(&rd);

    /* Another layout: cached TOC kept, pages rebuilt for the new layout. */
    rd.layout.lines = 7;
    CHECK_EQ(reader_open(&rd, "cache1", NULL, 0), ESP_OK);
    CHECK(rd.page_count > n);
    CHECK_EQ(rd.chapter_count, chapters);
    reader_close(&rd);
    free(first);
    free(b.s);
}

static void test_ebk_toc(void)
{
    buf_t b = {0};
    make_book(&b, 2, 10);
    toc_entry_t toc[] = {{0, "序"}, {100, "正文"}};
    write_ebk("toc2", "目录书", b.s, b.len, toc, 2);
    reader_t rd = {.layout = k_layout};
    CHECK_EQ(reader_open(&rd, "toc2", NULL, 0), ESP_OK);
    CHECK_EQ(rd.chapter_count, 2);
    if (rd.chapter_count == 2) {
        CHECK(strcmp(rd.chapters[0].title, "序") == 0);
        CHECK_EQ(rd.chapters[1].text_pos, 100);
    }
    reader_close(&rd);

    /* One stub chapter at 0 (minimal packer): the heading scan is used instead. */
    toc_entry_t stub[] = {{0, "全文"}};
    write_ebk("toc1", "单章", b.s, b.len, stub, 1);
    CHECK_EQ(reader_open(&rd, "toc1", NULL, 0), ESP_OK);
    CHECK_EQ(rd.chapter_count, 2);
    if (rd.chapter_count == 2) {
        CHECK(strcmp(rd.chapters[1].title, "第二章 标题2") == 0);
    }
    reader_close(&rd);
    free(b.s);
}

static void test_open_errors(void)
{
    reader_t rd = {.layout = k_layout};
    CHECK(reader_open(&rd, "missing", NULL, 0) != ESP_OK);
    CHECK(!reader_has_body(&rd));

    char path[160];
    storage_book_path("junk", path, sizeof(path));
    FILE *f = fopen(path, "wb");
    fputs("NOTANEBK", f);
    fclose(f);
    CHECK_EQ(reader_open(&rd, "junk", NULL, 0), ESP_ERR_INVALID_ARG);

    /* An empty book says so (it used to read as "too big"). */
    write_ebk("empty", "空", "", 0, NULL, 0);
    CHECK_EQ(reader_open(&rd, "empty", NULL, 0), READER_ERR_EMPTY);
    CHECK(READER_ERR_EMPTY != ESP_ERR_INVALID_SIZE);
    reader_close(&rd);
    remove_book("junk");
    remove_book("empty");
}


/* A title longer than the buffer is cut before a whole character, never in the middle
 * of one (the shelf showed a broken last character for titles of 43+ CJK characters). */
static void test_long_title_cut_whole_chars(void)
{
    buf_t t = {0};
    rep(&t, CJK, 60); /* 180 bytes: the 127-byte buffer ends inside the 43rd character */
    write_ebk("longtitle", t.s, "正文\n", strlen("正文\n"), NULL, 0);
    reader_t rd = {.layout = k_layout};
    char title[128];
    CHECK_EQ(reader_open(&rd, "longtitle", title, sizeof(title)), ESP_OK);
    size_t n = strlen(title);
    CHECK(n > 0 && n <= 127);
    CHECK_EQ(n % CJK_BYTES, 0); /* whole 3-byte characters only */
    CHECK(strncmp(title, t.s, n) == 0);
    reader_close(&rd);
    remove_book("longtitle");
    free(t.s);
}


/* A book replaced by another one of exactly the same text length (same id) must not
 * reuse the old one's cached TOC and pages: the cache is tied to the body's CRC. */
static void test_cache_not_reused_for_other_text(void)
{
    buf_t a = {0}, b = {0};
    rep(&a, "甲", 400);
    rep(&b, "乙", 400);
    CHECK_EQ(a.len, b.len);
    toc_entry_t ta[2] = {{0, "旧书上"}, {600, "旧书下"}};
    toc_entry_t tb[2] = {{0, "新书上"}, {300, "新书下"}};

    write_ebk("swap", "书", a.s, a.len, ta, 2);
    reader_t rd = {.layout = k_layout};
    CHECK_EQ(reader_open(&rd, "swap", NULL, 0), ESP_OK);
    CHECK(rd.chapter_count == 2 && strcmp(rd.chapters[1].title, "旧书下") == 0);
    reader_close(&rd);

    write_ebk("swap", "书", b.s, b.len, tb, 2); /* the .pages file of the old one stays */
    CHECK_EQ(reader_open(&rd, "swap", NULL, 0), ESP_OK);
    CHECK(rd.chapter_count == 2 && strcmp(rd.chapters[1].title, "新书下") == 0);
    CHECK(rd.chapter_count == 2 && rd.chapters[1].text_pos == 300);
    reader_close(&rd);
    remove_book("swap");
    free(a.s);
    free(b.s);
}

/* ---- Streaming book: lazy sections and the background index ---- */

static int g_scan_begin, g_scan_progress;

static void on_begin(void *ctx)
{
    (void)ctx;
    g_scan_begin++;
}

static void on_progress(void *ctx, uint32_t done, uint32_t total)
{
    (void)ctx;
    if (done <= total) {
        g_scan_progress++;
    }
}

static void test_streaming_book_lazy_index(void)
{
    buf_t b = {0};
    while (b.len <= READER_TEXT_RAM_MAX + 64 * 1024) {
        make_book(&b, 10, 60);
    }
    write_ebk("big", "大书", b.s, b.len, NULL, 0);

    reader_t rd = {.layout = k_layout,
                   .hooks = {.toc_scan_begin = on_begin, .toc_scan_progress = on_progress}};
    CHECK_EQ(reader_open(&rd, "big", NULL, 0), ESP_OK);
    CHECK(rd.text_streaming);
    CHECK(reader_is_lazy(&rd));
    CHECK_EQ(g_scan_begin, 1);
    CHECK(g_scan_progress > 0);
    CHECK(rd.chapter_count >= 10);
    CHECK(reader_index_pending(&rd));

    /* Walk every page: offsets go up, the last page ends at the end of the body. */
    reader_goto(&rd, 0);
    CHECK_EQ(rd.text_offset, 0);
    size_t pages = 1;
    uint32_t prev = 0;
    bool ascending = true;
    while (reader_turn(&rd, +1)) {
        if (rd.text_offset <= prev) {
            ascending = false;
        }
        prev = (uint32_t)rd.text_offset;
        pages++;
    }
    CHECK(ascending);
    uint32_t s, e;
    CHECK(reader_page_range(&rd, &s, &e));
    CHECK_EQ(e, rd.text_len);

    /* Background index counts the same number of pages. */
    for (int i = 0; i < 100000 && reader_index_pending(&rd); i++) {
        reader_index_tick(&rd);
    }
    CHECK(!reader_index_pending(&rd));
    reader_lazy_pos_t pos;
    reader_lazy_pos(&rd, &pos);
    CHECK_EQ(pos.total, pages);
    CHECK_EQ(pos.number, pages); /* still on the last page */

    /* goto into the middle and back by one page. */
    uint32_t mid = (uint32_t)(b.len / 2);
    reader_goto(&rd, mid);
    CHECK(reader_page_range(&rd, &s, &e));
    CHECK(s <= mid && mid < e);
    reader_lazy_pos(&rd, &pos);
    uint32_t at = pos.number;
    CHECK(reader_turn(&rd, -1));
    reader_lazy_pos(&rd, &pos);
    CHECK_EQ(pos.number, at - 1);
    reader_save_index(&rd);
    reader_close(&rd);

    /* Reopen: TOC and page counts from {id}.pages, no heading scan. */
    g_scan_begin = 0;
    CHECK_EQ(reader_open(&rd, "big", NULL, 0), ESP_OK);
    CHECK_EQ(g_scan_begin, 0);
    CHECK(!reader_index_pending(&rd));
    reader_goto(&rd, 0);
    reader_lazy_pos(&rd, &pos);
    CHECK_EQ(pos.total, pages);
    CHECK_EQ(pos.number, 1);
    reader_close(&rd);
    remove_book("big");
    free(b.s);
}


/* The 传书 page deleted the streaming book while it was still open (or the card went):
 * the background index stops instead of turning every byte into a page and a warning,
 * and writes no cache file for the book that is gone. */
static void test_index_stops_when_book_deleted(void)
{
    buf_t b = {0};
    while (b.len <= READER_TEXT_RAM_MAX + 3 * 64 * 1024) {
        make_book(&b, 10, 60);
    }
    write_ebk("gone", "删掉的书", b.s, b.len, NULL, 0);
    free(b.s);

    reader_t rd = {.layout = k_layout};
    CHECK_EQ(reader_open(&rd, "gone", NULL, 0), ESP_OK);
    CHECK(reader_is_lazy(&rd));
    reader_goto(&rd, 0);
    CHECK(reader_turn(&rd, +1));
    CHECK(reader_index_pending(&rd));

    char ebk[160], pages[176];
    storage_book_path("gone", ebk, sizeof(ebk));
    snprintf(pages, sizeof(pages), "%s/gone.pages", g_dir);
    unlink(ebk);
    unlink(pages);

    int ticks = 0;
    while (ticks < 1000 && reader_index_pending(&rd)) {
        reader_index_tick(&rd);
        ticks++;
    }
    CHECK(!reader_index_pending(&rd));
    CHECK(ticks <= 2);
    reader_lazy_pos_t pos;
    reader_lazy_pos(&rd, &pos);
    CHECK_EQ(pos.total, 0); /* never claimed to have counted the whole book */
    reader_save_index(&rd);
    struct stat st;
    CHECK(stat(pages, &st) != 0);
    reader_close(&rd);
}

int main(void)
{
    snprintf(g_dir, sizeof(g_dir), "/tmp/reader-test-XXXXXX");
    if (!mkdtemp(g_dir)) {
        perror("mkdtemp");
        return 2;
    }

    RUN(test_line_fits_fourteen);
    RUN(test_closing_punct_hangs);
    RUN(test_opening_punct_does_not_hang);
    RUN(test_only_one_mark_hangs);
    RUN(test_ascii_width);
    RUN(test_english_words_stay_whole);
    RUN(test_long_word_is_cut);
    RUN(test_word_moves_after_cjk);
    RUN(test_hyphen_breaks);
    RUN(test_opening_punct_moves_down);
    RUN(test_two_openers_move_down);
    RUN(test_closer_that_cannot_hang);
    RUN(test_ellipsis_stays_together);
    RUN(test_no_line_starts_with_closer);
    RUN(test_four_byte_utf8);
    RUN(test_bad_utf8_keeps_newline);
    RUN(test_invisible_marks_skipped);
    RUN(test_glyphs_match_line);

    RUN(test_wrapped_lines_join);
    RUN(test_blank_line_breaks);
    RUN(test_heading_breaks);
    RUN(test_short_lines_break);
    RUN(test_paragraph_end_breaks);
    RUN(test_indent_starts_paragraph);
    RUN(test_indented_block_joins_without_indent);
    RUN(test_par_per_line_never_joins);
    RUN(test_indented_par_after_full_line_breaks);
    RUN(test_two_wrap_widths_join);
    RUN(test_unindented_pars_get_indent);
    RUN(test_non_cjk_lines_break);
    RUN(test_crlf_wrapped_lines_join);
    RUN(test_first_line_joins);
    RUN(test_page_uses_joined_lines);

    RUN(test_stream_window_matches_ram);
    RUN(test_chapter_for_offset);
    RUN(test_open_ram_book);
    RUN(test_page_cache_reused);
    RUN(test_ebk_toc);
    RUN(test_open_errors);
    RUN(test_long_title_cut_whole_chars);
    RUN(test_cache_not_reused_for_other_text);
    RUN(test_streaming_book_lazy_index);
    RUN(test_index_stops_when_book_deleted);

    remove_book("ram1");
    remove_book("cache1");
    remove_book("toc1");
    remove_book("toc2");
    rmdir(g_dir);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
