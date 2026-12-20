/*
 * Book reader: .ebk loading, page index (whole book for in-RAM bodies, lazy
 * section by section for streaming ones) and the page index cache.
 * Line breaking itself is in reader_layout.c, the TOC in reader_toc.c.
 */
#include "reader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reader_priv.h"
#include "storage.h"

static const char *TAG = "reader";

static int64_t s_last_scan_yield_us;

static void lz_reset(void);

/** Yield during multi-second full-book scans so IDLE / TWDT can run (large EBK1). */
void rd_scan_yield(uint32_t step)
{
    int64_t now = esp_timer_get_time();
    bool every_250ms = (now - s_last_scan_yield_us) >= 250000;
    if (!every_250ms && (step & 15u) != 0) {
        return;
    }
    s_last_scan_yield_us = now;
    vTaskDelay(1);
    (void)esp_task_wdt_reset();
}

bool reader_has_body(const reader_t *rd)
{
    return rd && rd->text_len > 0 && (rd->text != NULL || rd->text_streaming);
}

static void text_body_close(reader_t *rd)
{
    if (!rd) {
        return;
    }
    rd_pin_end();
    lz_reset();
    rd_book_reset();
    free(rd->text);
    rd->text = NULL;
    free(rd->text_win);
    rd->text_win = NULL;
    rd->text_streaming = false;
    rd->text_path[0] = '\0';
    rd->text_file_off = 0;
    rd->text_win_base = 0;
    rd->text_win_len = 0;
}

/* ---- Minimal .ebk body + TOC loader ---- */

static esp_err_t ebk_read_info(FILE *f, ebk_info_t *info, char *title, size_t title_len)
{
    char magic[4];
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "EBK1", 4) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    uint16_t version = 0, flags = 0, title_field = 0, author_field = 0;
    uint32_t chapter_cnt = 0, toc_offset = 0, text_offset = 0, text_len = 0, text_crc = 0;
    if (fread(&version, 2, 1, f) != 1 || fread(&flags, 2, 1, f) != 1 ||
        fread(&title_field, 2, 1, f) != 1) {
        return ESP_FAIL;
    }
    (void)version;
    (void)flags;
    if (title_len && title) {
        title[0] = '\0';
        size_t n = title_field;
        if (n >= title_len) {
            n = title_len - 1;
        }
        if (n && fread(title, 1, n, f) != n) {
            return ESP_FAIL;
        }
        title[n] = '\0';
        if (title_field > n) {
            title[storage_utf8_fit(title, n)] = '\0'; /* no half character at the cut */
            fseek(f, (long)(title_field - n), SEEK_CUR);
        }
    } else {
        fseek(f, title_field, SEEK_CUR);
    }
    if (fread(&author_field, 2, 1, f) != 1) {
        return ESP_FAIL;
    }
    fseek(f, author_field, SEEK_CUR);
    if (fread(&chapter_cnt, 4, 1, f) != 1 || fread(&toc_offset, 4, 1, f) != 1 ||
        fread(&text_offset, 4, 1, f) != 1 || fread(&text_len, 4, 1, f) != 1 ||
        fread(&text_crc, 4, 1, f) != 1) {
        return ESP_FAIL;
    }
    info->text_offset = text_offset;
    info->text_len = text_len;
    info->chapter_cnt = chapter_cnt;
    info->toc_offset = toc_offset;
    info->text_crc = text_crc;
    return ESP_OK;
}

static void log_load_book_fail(const char *id, const char *path, esp_err_t err,
                               const ebk_info_t *info, const char *detail)
{
    uint32_t text_len = info ? info->text_len : 0;
    ESP_LOGW(TAG, "load_book %s: %s%s%s", id, esp_err_to_name(err),
             detail ? " — " : "", detail ? detail : "");
    if (path && path[0]) {
        ESP_LOGW(TAG, "  path=%s", path);
    }
    if (text_len || err == ESP_ERR_NO_MEM) {
        ESP_LOGW(TAG, "  text_len=%u need_body=%u free_psram=%u free_int=%u",
                 (unsigned)text_len, (unsigned)text_len,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
}

/* ---- Per-book TOC + page index cache ({id}.pages) --------------------------
 * Opening a long book re-scans the text for chapters and re-wraps every page
 * (~2.6 s for 红楼梦). Both depend only on the text, the layout settings and
 * the firmware (font / wrap rules), so keep them next to the book and reuse. */
#define PAGE_CACHE_MAGIC 0x32434750u /* "PGC2": + text_crc */

typedef struct {
    uint32_t magic;
    uint32_t text_len;
    uint32_t fw_key;      /* firmware build: font / wrapping rules */
    uint32_t layout_key;  /* font scale, spacing, lines, width */
    uint32_t chapter_count;
    uint32_t page_count;
    uint32_t text_crc;    /* same length is not the same book: a replaced copy must not reuse it */
} page_cache_hdr_t;

static uint32_t fnv1a(uint32_t h, const void *data, size_t len)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

static uint32_t cache_fw_key(void)
{
    const esp_app_desc_t *d = esp_app_get_description();
    return fnv1a(2166136261u, d->app_elf_sha256, sizeof(d->app_elf_sha256));
}

static uint32_t cache_layout_key(const reader_t *rd)
{
    /* Last entry: layout rules version (2 = reflow of hard-wrapped lines, 3 = last line without
     * bottom spacing, 4 = the book's first line can join the next, 5 = Latin words stay whole,
     * opening / closing punctuation rules, 4-byte UTF-8,
     * 6 = only hard-wrapped books join lines, unindented paragraphs get an indent). */
    const reader_layout_t *l = &rd->layout;
    int32_t v[6] = {l->font_scale, l->line_extra, l->lines, l->width, l->margin_x, 6};
    return fnv1a(2166136261u, v, sizeof(v));
}

static bool cache_path(const char *id, char *buf, size_t len)
{
    char ebk[160];
    if (storage_book_path(id, ebk, sizeof(ebk)) != ESP_OK) {
        return false;
    }
    char *dot = strrchr(ebk, '.');
    if (!dot) {
        return false;
    }
    *dot = '\0';
    return snprintf(buf, len, "%s.pages", ebk) < (int)len;
}

static void cache_save(const reader_t *rd)
{
    char path[176];
    if (!rd->id[0] || !reader_has_body(rd) || !cache_path(rd->id, path, sizeof(path))) {
        return;
    }
    page_cache_hdr_t h = {
        .magic = PAGE_CACHE_MAGIC,
        .text_len = (uint32_t)rd->text_len,
        .fw_key = cache_fw_key(),
        .layout_key = cache_layout_key(rd),
        .chapter_count = (uint32_t)rd->chapter_count,
        .page_count = (uint32_t)rd->page_count,
        .text_crc = rd->text_crc,
    };
    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1;
    if (ok && h.chapter_count) {
        ok = fwrite(rd->chapters, sizeof(reader_chapter_t), h.chapter_count, f) == h.chapter_count;
    }
    if (ok && h.page_count) {
        ok = fwrite(rd->page_starts, sizeof(uint32_t), h.page_count, f) == h.page_count;
    }
    fclose(f);
    if (!ok) {
        unlink(path);
        ESP_LOGW(TAG, "page cache write failed");
    }
}

static bool page_index_reserve(reader_t *rd, size_t need);
static void free_page_index(reader_t *rd);

/* Load what is still valid: TOC needs the same text + firmware; pages also the layout. */
static void cache_load(reader_t *rd, const char *id, bool *toc_ok, bool *pages_ok)
{
    *toc_ok = false;
    *pages_ok = false;
    char path[176];
    if (!cache_path(id, path, sizeof(path))) {
        return;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return;
    }
    page_cache_hdr_t h;
    if (fread(&h, sizeof(h), 1, f) != 1 || h.magic != PAGE_CACHE_MAGIC ||
        h.text_len != rd->text_len || h.text_crc != rd->text_crc || h.fw_key != cache_fw_key() ||
        h.chapter_count > READER_CHAPTERS_MAX || h.page_count > rd->text_len + 1) {
        fclose(f);
        return;
    }
    if (rd_alloc_chapters(rd, h.chapter_count) == ESP_OK &&
        (h.chapter_count == 0 ||
         fread(rd->chapters, sizeof(reader_chapter_t), h.chapter_count, f) == h.chapter_count)) {
        rd->chapter_count = h.chapter_count;
        *toc_ok = true;
    } else {
        rd_free_chapters(rd);
        fclose(f);
        return;
    }
    if (h.layout_key == cache_layout_key(rd) && h.page_count > 0) {
        free_page_index(rd);
        if (page_index_reserve(rd, h.page_count) &&
            fread(rd->page_starts, sizeof(uint32_t), h.page_count, f) == h.page_count) {
            rd->page_count = h.page_count;
            *pages_ok = true;
        } else {
            free_page_index(rd);
        }
    }
    fclose(f);
}

static void free_page_index(reader_t *rd)
{
    free(rd->page_starts);
    rd->page_starts = NULL;
    rd->page_cap = 0;
    rd->page_count = 0;
    rd->page_index = 0;
}

/* Ensure room for at least `need` entries; PSRAM first, internal RAM fallback. */
static bool page_index_reserve(reader_t *rd, size_t need)
{
    if (need <= rd->page_cap) {
        return true;
    }
    size_t cap = rd->page_cap ? rd->page_cap : 256;
    while (cap < need) {
        cap *= 2;
    }
    uint32_t *n = heap_caps_realloc(rd->page_starts, cap * sizeof(uint32_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!n) {
        n = realloc(rd->page_starts, cap * sizeof(uint32_t));
    }
    if (!n) {
        ESP_LOGE(TAG, "page index alloc failed (%u pages)", (unsigned)cap);
        return false;
    }
    rd->page_starts = n;
    rd->page_cap = cap;
    return true;
}

/* Whole-book index; only for in-RAM bodies (streaming books paginate lazily). */
static void build_page_index(reader_t *rd)
{
    rd->page_count = 0;
    if (!reader_has_body(rd)) {
        return;
    }
    uint32_t len = (uint32_t)rd->text_len;
    uint32_t p = 0;
    int64_t t0 = esp_timer_get_time();
    rd_line_cache_reset();

    (void)page_index_reserve(rd, rd->text_len / 512 + 16);

    while (p < len) {
        uint32_t page_start = p;
        rd_scan_yield((uint32_t)rd->page_count);
        if (!page_index_reserve(rd, rd->page_count + 1)) {
            break;
        }
        rd->page_starts[rd->page_count++] = p;
        p = rd_paginate_one(rd, p, len);
        if (p >= len) {
            break;
        }
        if (p == page_start || rd->page_starts[rd->page_count - 1] == p) {
            p++;
        }
        if ((rd->page_count & 1023u) == 0 && rd->page_count > 0) {
            ESP_LOGI(TAG, "page index: … %u pages so far", (unsigned)rd->page_count);
        }
    }
    ESP_LOGI(TAG, "page index: %u pages, %u bytes, %s, %lld ms", (unsigned)rd->page_count,
             (unsigned)rd->text_len, rd->text_streaming ? "stream" : "ram",
             (long long)((esp_timer_get_time() - t0) / 1000));
}

/* Last page whose start is <= off (binary search; page_starts is ascending). */
size_t reader_page_for_offset(const reader_t *rd, uint32_t off)
{
    if (rd->page_count == 0) {
        return 0;
    }
    size_t lo = 0, hi = rd->page_count; /* answer in [lo, hi) */
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (rd->page_starts[mid] <= off) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* Last chapter whose start is <= off. A plain scan (at most READER_CHAPTERS_MAX entries, run
 * once when the TOC opens) so an out-of-order TOC still lands on the nearest heading above. */
size_t reader_chapter_for_offset(const reader_t *rd, uint32_t off)
{
    size_t best = 0;
    uint32_t best_pos = 0;
    bool found = false;
    for (size_t i = 0; i < rd->chapter_count; i++) {
        uint32_t pos = rd->chapters[i].text_pos;
        if (pos <= off && (!found || pos >= best_pos)) {
            best = i;
            best_pos = pos;
            found = true;
        }
    }
    return best;
}

/* ---- Lazy pagination of streaming (file-backed) books ----------------------
 * Wrapping a 15 MB body takes minutes on ESP32-S3 + SD, so streaming books are
 * never paginated up front. The body is cut into sections: every TOC chapter
 * starts one, and a chapter longer than LZ_SEC_BYTES is split at the first line
 * start after each LZ_SEC_BYTES step. Pages are wrapped from the section start,
 * so any section can be laid out on its own: opening a book wraps only the
 * section holding the saved offset. An idle-time indexer counts the pages of
 * every section (saved in {id}.pages as it goes) so the footer can show
 * "N / M" once all are known, and chapter + % until then. */
#define LZ_SEC_BYTES      (64u * 1024u)
#define LZ_CACHE_MAGIC    0x324C4750u /* "PGL2": + text_crc */
#define LZ_SLICE_US       30000       /* indexer budget per reader_index_tick() */
#define LZ_SAVE_EVERY_US  (20 * 1000000LL)

typedef struct {
    uint32_t magic;
    uint32_t text_len;
    uint32_t fw_key;
    uint32_t layout_key;
    uint32_t sec_bytes;
    uint32_t chapter_count;
    uint32_t sec_count;
    uint32_t idx_sec;
    uint32_t text_crc;
} lz_cache_hdr_t;

typedef struct {
    uint32_t *anchors; /* section-run starts: 0 + sorted chapter starts */
    size_t n_anchor;
    uint32_t *sec_base; /* first section of each anchor; [n_anchor] = sec_count */
    uint32_t sec_count;
    uint16_t *sec_pages; /* pages per section, 0 = not counted yet */
    uint32_t idx_sec;    /* sections [0, idx_sec) are counted */
    uint32_t total;      /* all pages, once idx_sec == sec_count */
    bool idx_busy;       /* indexer is inside idx_sec */
    bool idx_failed;     /* the body could not be read (file gone): stop counting */
    uint32_t idx_p, idx_hi, idx_n;
    bool dirty;
    int64_t saved_us;
    int64_t busy_us;      /* indexer CPU time */
    uint64_t busy_bytes;  /* bytes wrapped by the indexer */
    int64_t log_us;
    /* Section on screen and its page starts. */
    uint32_t cur_sec;
    uint32_t sec_lo, sec_hi;
    uint32_t *pages;
    size_t n_pages, cap;
    size_t pg;
    /* Second text window for the indexer, so it never evicts the page on screen. */
    uint8_t *win2;
    uint32_t win2_base;
    size_t win2_len;
} lazy_t;

static lazy_t s_lz;

bool reader_is_lazy(const reader_t *rd)
{
    return rd->text_streaming && s_lz.sec_count > 0;
}

static void lz_reset(void)
{
    free(s_lz.anchors);
    free(s_lz.sec_base);
    free(s_lz.sec_pages);
    free(s_lz.pages);
    free(s_lz.win2);
    memset(&s_lz, 0, sizeof(s_lz));
}

static void *lz_alloc(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, n);
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Sections from the TOC. No text is read. */
static bool lz_setup(reader_t *rd)
{
    lz_reset();
    uint32_t len = (uint32_t)rd->text_len;
    size_t n = rd->chapter_count + 1;
    s_lz.anchors = lz_alloc(n * sizeof(uint32_t));
    s_lz.sec_base = lz_alloc((n + 1) * sizeof(uint32_t));
    if (!s_lz.anchors || !s_lz.sec_base) {
        lz_reset();
        return false;
    }
    s_lz.anchors[0] = 0;
    size_t m = 1;
    for (size_t i = 0; i < rd->chapter_count; i++) {
        if (rd->chapters[i].text_pos < len) {
            s_lz.anchors[m++] = rd->chapters[i].text_pos;
        }
    }
    qsort(s_lz.anchors, m, sizeof(uint32_t), cmp_u32);
    size_t u = 1;
    for (size_t i = 1; i < m; i++) {
        if (s_lz.anchors[i] != s_lz.anchors[u - 1]) {
            s_lz.anchors[u++] = s_lz.anchors[i];
        }
    }
    s_lz.n_anchor = u;
    uint32_t secs = 0;
    for (size_t a = 0; a < u; a++) {
        uint32_t end = (a + 1 < u) ? s_lz.anchors[a + 1] : len;
        uint32_t span = end - s_lz.anchors[a];
        s_lz.sec_base[a] = secs;
        secs += span ? (span + LZ_SEC_BYTES - 1) / LZ_SEC_BYTES : 1;
    }
    s_lz.sec_base[u] = secs;
    s_lz.sec_count = secs;
    s_lz.sec_pages = lz_alloc(secs * sizeof(uint16_t));
    if (!s_lz.sec_pages) {
        lz_reset();
        return false;
    }
    s_lz.cur_sec = UINT32_MAX;
    return true;
}

/* Last index i with v[i] <= x (v ascending, v[0] <= x). */
static size_t ub_u32(const uint32_t *v, size_t n, uint32_t x)
{
    size_t lo = 0, hi = n;
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (v[mid] <= x) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static uint32_t lz_anchor_end(const reader_t *rd, size_t a)
{
    return (a + 1 < s_lz.n_anchor) ? s_lz.anchors[a + 1] : (uint32_t)rd->text_len;
}

/* Start of section s: its chapter start, or the first line start at or after
 * each LZ_SEC_BYTES step (a UTF-8 boundary there if no newline is near). */
static uint32_t lz_sec_start(reader_t *rd, uint32_t s)
{
    size_t a = ub_u32(s_lz.sec_base, s_lz.n_anchor, s);
    uint32_t k = s - s_lz.sec_base[a];
    uint32_t x = s_lz.anchors[a];
    if (k == 0) {
        return x;
    }
    x += k * LZ_SEC_BYTES;
    uint32_t end = lz_anchor_end(rd, a);
    uint32_t stop = x + REFLOW_LINE_MAX < end ? x + REFLOW_LINE_MAX : end;
    (void)reader_text_ensure(rd, x > 4 ? x - 4 : 0, stop);
    for (uint32_t q = x; q < stop; q++) {
        const char *c = rd_text_at(rd, q);
        if (c && *c == '\n') {
            if (q + 1 < end) {
                return q + 1;
            }
            break;
        }
    }
    for (int i = 0; i < 3 && x > s_lz.anchors[a]; i++) {
        const uint8_t *c = (const uint8_t *)rd_text_at(rd, x);
        if (!c || (*c & 0xC0) != 0x80) {
            break;
        }
        x--;
    }
    return x;
}

static uint32_t lz_sec_end(reader_t *rd, uint32_t s)
{
    return s + 1 < s_lz.sec_count ? lz_sec_start(rd, s + 1) : (uint32_t)rd->text_len;
}

static uint32_t lz_sec_of_off(reader_t *rd, uint32_t off)
{
    size_t a = ub_u32(s_lz.anchors, s_lz.n_anchor, off);
    uint32_t subs = s_lz.sec_base[a + 1] - s_lz.sec_base[a];
    uint32_t k = (off - s_lz.anchors[a]) / LZ_SEC_BYTES;
    if (k >= subs) {
        k = subs - 1;
    }
    while (k > 0 && off < lz_sec_start(rd, s_lz.sec_base[a] + k)) {
        k--;
    }
    return s_lz.sec_base[a] + k;
}

static void lz_note_count(uint32_t s, size_t n)
{
    if (s < s_lz.sec_count && s_lz.sec_pages[s] == 0) {
        s_lz.sec_pages[s] = (uint16_t)(n > 0xFFFF ? 0xFFFF : (n ? n : 1));
        s_lz.dirty = true;
    }
}

/* Wrap section s into s_lz.pages (the section on screen). */
static bool lz_load_sec(reader_t *rd, uint32_t s)
{
    if (s == s_lz.cur_sec && s_lz.n_pages) {
        return true;
    }
    int64_t t0 = esp_timer_get_time();
    uint32_t lo = lz_sec_start(rd, s);
    uint32_t hi = lz_sec_end(rd, s);
    s_lz.n_pages = 0;
    uint32_t p = lo;
    do {
        if (s_lz.n_pages == s_lz.cap) {
            size_t cap = s_lz.cap ? s_lz.cap * 2 : 256;
            uint32_t *np = heap_caps_realloc(s_lz.pages, cap * sizeof(uint32_t),
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!np) {
                np = realloc(s_lz.pages, cap * sizeof(uint32_t));
            }
            if (!np) {
                break;
            }
            s_lz.pages = np;
            s_lz.cap = cap;
        }
        s_lz.pages[s_lz.n_pages++] = p;
        uint32_t q = rd_paginate_one(rd, p, hi);
        p = q > p ? q : p + 1;
    } while (p < hi);
    if (s_lz.n_pages == 0) {
        return false;
    }
    s_lz.cur_sec = s;
    s_lz.sec_lo = lo;
    s_lz.sec_hi = hi;
    s_lz.pg = 0;
    lz_note_count(s, s_lz.n_pages);
    ESP_LOGI(TAG, "lazy: section %u/%u [%u, %u) %u pages, %lld ms", (unsigned)s,
             (unsigned)s_lz.sec_count, (unsigned)lo, (unsigned)hi, (unsigned)s_lz.n_pages,
             (long long)((esp_timer_get_time() - t0) / 1000));
    return true;
}

/* Show the page holding off. */
static void lz_seek(reader_t *rd, uint32_t off)
{
    if (off >= rd->text_len) {
        off = rd->text_len ? (uint32_t)rd->text_len - 1 : 0;
    }
    if (!lz_load_sec(rd, lz_sec_of_off(rd, off))) {
        rd->text_offset = off;
        return;
    }
    s_lz.pg = ub_u32(s_lz.pages, s_lz.n_pages, off);
    rd->text_offset = s_lz.pages[s_lz.pg];
}

static bool lz_turn(reader_t *rd, int delta)
{
    if (s_lz.n_pages == 0) {
        return false;
    }
    if (delta > 0) {
        if (s_lz.pg + 1 < s_lz.n_pages) {
            s_lz.pg++;
        } else if (s_lz.cur_sec + 1 < s_lz.sec_count && lz_load_sec(rd, s_lz.cur_sec + 1)) {
            s_lz.pg = 0;
        } else {
            return false;
        }
    } else {
        if (s_lz.pg > 0) {
            s_lz.pg--;
        } else if (s_lz.cur_sec > 0 && lz_load_sec(rd, s_lz.cur_sec - 1)) {
            s_lz.pg = s_lz.n_pages - 1;
        } else {
            return false;
        }
    }
    rd->text_offset = s_lz.pages[s_lz.pg];
    return true;
}

static void lz_page_range(uint32_t *start, uint32_t *end)
{
    *start = s_lz.pages[s_lz.pg];
    *end = (s_lz.pg + 1 < s_lz.n_pages) ? s_lz.pages[s_lz.pg + 1] : s_lz.sec_hi;
}

static bool lz_index_done(void)
{
    return s_lz.sec_count > 0 && s_lz.idx_sec >= s_lz.sec_count;
}

/* 1-based page number of the page on screen; 0 until every section is counted. */
static uint32_t lz_page_number(void)
{
    if (!lz_index_done() || s_lz.cur_sec >= s_lz.sec_count) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t s = 0; s < s_lz.cur_sec; s++) {
        n += s_lz.sec_pages[s];
    }
    return n + (uint32_t)s_lz.pg + 1;
}

void reader_save_index(reader_t *rd)
{
    char path[176];
    if (!reader_is_lazy(rd) || !s_lz.dirty || s_lz.idx_failed || !rd->id[0] ||
        !cache_path(rd->id, path, sizeof(path))) {
        return;
    }
    int64_t t0 = esp_timer_get_time();
    lz_cache_hdr_t h = {
        .magic = LZ_CACHE_MAGIC,
        .text_len = (uint32_t)rd->text_len,
        .fw_key = cache_fw_key(),
        .layout_key = cache_layout_key(rd),
        .sec_bytes = LZ_SEC_BYTES,
        .chapter_count = (uint32_t)rd->chapter_count,
        .sec_count = s_lz.sec_count,
        .idx_sec = s_lz.idx_sec,
        .text_crc = rd->text_crc,
    };
    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1;
    if (ok && h.chapter_count) {
        ok = fwrite(rd->chapters, sizeof(reader_chapter_t), h.chapter_count, f) == h.chapter_count;
    }
    if (ok) {
        ok = fwrite(s_lz.sec_pages, sizeof(uint16_t), h.sec_count, f) == h.sec_count;
    }
    fclose(f);
    if (!ok) {
        unlink(path);
        ESP_LOGW(TAG, "lazy cache write failed");
        return;
    }
    s_lz.dirty = false;
    s_lz.saved_us = esp_timer_get_time();
    ESP_LOGI(TAG, "lazy cache saved: %u/%u sections, %lld ms", (unsigned)s_lz.idx_sec,
             (unsigned)s_lz.sec_count, (long long)((s_lz.saved_us - t0) / 1000));
}

/* TOC (and page counts, when the layout matches) from {id}.pages. Sets up
 * the sections either way when the TOC came from the cache. */
static void lz_cache_load(reader_t *rd, const char *id, bool *toc_ok)
{
    *toc_ok = false;
    char path[176];
    if (!cache_path(id, path, sizeof(path))) {
        return;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return;
    }
    lz_cache_hdr_t h;
    if (fread(&h, sizeof(h), 1, f) != 1 || h.magic != LZ_CACHE_MAGIC ||
        h.text_len != rd->text_len || h.text_crc != rd->text_crc || h.fw_key != cache_fw_key() ||
        h.chapter_count > READER_CHAPTERS_MAX) {
        fclose(f);
        return;
    }
    if (rd_alloc_chapters(rd, h.chapter_count) != ESP_OK ||
        (h.chapter_count &&
         fread(rd->chapters, sizeof(reader_chapter_t), h.chapter_count, f) != h.chapter_count)) {
        rd_free_chapters(rd);
        fclose(f);
        return;
    }
    rd->chapter_count = h.chapter_count;
    *toc_ok = true;
    if (lz_setup(rd) && h.layout_key == cache_layout_key(rd) && h.sec_bytes == LZ_SEC_BYTES &&
        h.sec_count == s_lz.sec_count && h.idx_sec <= h.sec_count &&
        fread(s_lz.sec_pages, sizeof(uint16_t), h.sec_count, f) == h.sec_count) {
        s_lz.idx_sec = h.idx_sec;
        if (lz_index_done()) {
            for (uint32_t s = 0; s < s_lz.sec_count; s++) {
                s_lz.total += s_lz.sec_pages[s];
            }
        }
        ESP_LOGI(TAG, "lazy cache: %u/%u sections counted%s", (unsigned)h.idx_sec,
                 (unsigned)h.sec_count, lz_index_done() ? " (complete)" : "");
    } else if (s_lz.sec_pages) {
        memset(s_lz.sec_pages, 0, s_lz.sec_count * sizeof(uint16_t));
        s_lz.idx_sec = 0;
    }
    fclose(f);
}

static void lz_swap_win(reader_t *rd)
{
    uint8_t *b = rd->text_win;
    uint32_t base = rd->text_win_base;
    size_t len = rd->text_win_len;
    rd->text_win = s_lz.win2;
    rd->text_win_base = s_lz.win2_base;
    rd->text_win_len = s_lz.win2_len;
    s_lz.win2 = b;
    s_lz.win2_base = base;
    s_lz.win2_len = len;
}

/* Count pages for up to LZ_SLICE_US. Returns true when the index completed now. */
static bool lz_index_slice(reader_t *rd)
{
    if (!s_lz.win2) {
        s_lz.win2 = heap_caps_malloc(READER_TEXT_WIN_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_lz.win2) {
            return false;
        }
        s_lz.win2_len = 0;
    }
    lz_swap_win(rd);
    int64_t t0 = esp_timer_get_time();
    bool finished = false;
    while (esp_timer_get_time() - t0 < LZ_SLICE_US) {
        if (!s_lz.idx_busy) {
            while (s_lz.idx_sec < s_lz.sec_count && s_lz.sec_pages[s_lz.idx_sec] != 0) {
                s_lz.idx_sec++;
            }
            if (s_lz.idx_sec >= s_lz.sec_count) {
                finished = true;
                break;
            }
            s_lz.idx_p = lz_sec_start(rd, s_lz.idx_sec);
            s_lz.idx_hi = lz_sec_end(rd, s_lz.idx_sec);
            s_lz.idx_n = 0;
            s_lz.idx_busy = true;
        }
        uint32_t p = s_lz.idx_p;
        if (!reader_text_ensure(rd, p, p + 1)) {
            /* The book was deleted or the card went away under us. Counting on would
             * turn every byte into a "page" (and a warning) and write a cache for a
             * book that is gone; stop until the book is opened again. */
            ESP_LOGW(TAG, "lazy index: body unreadable at %u, stopped", (unsigned)p);
            s_lz.idx_failed = true;
            break;
        }
        uint32_t q = rd_paginate_one(rd, p, s_lz.idx_hi);
        q = q > p ? q : p + 1;
        s_lz.busy_bytes += q - p;
        s_lz.idx_p = q;
        s_lz.idx_n++;
        if (q >= s_lz.idx_hi) {
            lz_note_count(s_lz.idx_sec, s_lz.idx_n);
            s_lz.idx_sec++;
            s_lz.idx_busy = false;
            s_lz.dirty = true;
        }
    }
    int64_t now = esp_timer_get_time();
    s_lz.busy_us += now - t0;
    lz_swap_win(rd);
    if (finished) {
        s_lz.total = 0;
        for (uint32_t s = 0; s < s_lz.sec_count; s++) {
            s_lz.total += s_lz.sec_pages[s];
        }
    }
    if (finished || now - s_lz.log_us >= 5000000) {
        s_lz.log_us = now;
        uint32_t kbps = s_lz.busy_us > 0
                            ? (uint32_t)(s_lz.busy_bytes * 1000000ULL / (uint64_t)s_lz.busy_us / 1024)
                            : 0;
        ESP_LOGI(TAG, "lazy index: %u/%u sections, %llu KiB in %lld ms busy (%u KiB/s)%s",
                 (unsigned)s_lz.idx_sec, (unsigned)s_lz.sec_count,
                 (unsigned long long)(s_lz.busy_bytes / 1024), (long long)(s_lz.busy_us / 1000),
                 (unsigned)kbps, finished ? " — done" : "");
        if (finished) {
            ESP_LOGI(TAG, "lazy index: %u pages total", (unsigned)s_lz.total);
        }
    }
    return finished;
}

/* Position on the page holding off. */
void reader_goto(reader_t *rd, uint32_t off)
{
    if (off > rd->text_len) {
        off = (uint32_t)rd->text_len;
    }
    if (reader_is_lazy(rd)) {
        lz_seek(rd, off);
        return;
    }
    rd->page_index = reader_page_for_offset(rd, off);
    if (rd->page_count) {
        rd->text_offset = rd->page_starts[rd->page_index];
    } else {
        rd->text_offset = off;
    }
}

void reader_relayout(reader_t *rd)
{
    uint32_t off = (uint32_t)rd->text_offset;
    if (reader_is_lazy(rd)) {
        memset(s_lz.sec_pages, 0, s_lz.sec_count * sizeof(uint16_t));
        s_lz.idx_sec = 0;
        s_lz.idx_busy = false;
        s_lz.idx_failed = false;
        s_lz.total = 0;
        s_lz.cur_sec = UINT32_MAX;
        s_lz.n_pages = 0;
        s_lz.dirty = true;
        lz_seek(rd, off);
        return;
    }
    build_page_index(rd);
    cache_save(rd);
    rd->page_index = reader_page_for_offset(rd, off);
    if (rd->page_count) {
        rd->text_offset = rd->page_starts[rd->page_index];
    }
}

esp_err_t reader_open(reader_t *rd, const char *id, char *title, size_t title_len)
{
    if (!rd || !id) {
        return ESP_ERR_INVALID_ARG;
    }
    if (title && title_len) {
        title[0] = '\0';
    }
    reader_close(rd);
    snprintf(rd->id, sizeof(rd->id), "%s", id);

    char path[160];
    esp_err_t path_err = storage_book_path(id, path, sizeof(path));
    if (path_err != ESP_OK) {
        log_load_book_fail(id, "", path_err, NULL, "storage_book_path");
        return path_err;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        log_load_book_fail(id, path, ESP_FAIL, NULL, "fopen");
        return ESP_FAIL;
    }
    ebk_info_t info;
    memset(&info, 0, sizeof(info));
    esp_err_t err = ebk_read_info(f, &info, title, title_len);
    if (err != ESP_OK) {
        fclose(f);
        log_load_book_fail(id, path, err, &info, "ebk header");
        return err;
    }
    ESP_LOGI(TAG, "load_book %s: EBK1 text_len=%u offset=%u chapters=%u file=%s", id,
             (unsigned)info.text_len, (unsigned)info.text_offset, (unsigned)info.chapter_cnt,
             path);
    if (info.text_len == 0) {
        fclose(f);
        log_load_book_fail(id, path, READER_ERR_EMPTY, &info, "empty body");
        return READER_ERR_EMPTY;
    }
    if (info.text_len > READER_TEXT_STREAM_MAX) {
        fclose(f);
        log_load_book_fail(id, path, ESP_ERR_INVALID_SIZE, &info, "exceeds READER_TEXT_STREAM_MAX");
        return ESP_ERR_INVALID_SIZE;
    }
    rd->text_len = info.text_len;
    rd->text_crc = info.text_crc;
    rd->text_streaming = info.text_len > READER_TEXT_RAM_MAX;
    snprintf(rd->text_path, sizeof(rd->text_path), "%s", path);
    rd->text_file_off = info.text_offset;

    if (rd->text_streaming) {
        rd->text = NULL;
        rd->text_win = heap_caps_malloc(READER_TEXT_WIN_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!rd->text_win) {
            rd->text_win = malloc(READER_TEXT_WIN_SIZE);
        }
        if (!rd->text_win) {
            fclose(f);
            text_body_close(rd);
            rd->text_len = 0;
            log_load_book_fail(id, path, ESP_ERR_NO_MEM, &info, "text window");
            return ESP_ERR_NO_MEM;
        }
        rd->text_win_base = 0;
        rd->text_win_len = 0;
        ESP_LOGI(TAG, "load_book %s: streaming body %u bytes (window %u KiB)", id,
                 (unsigned)info.text_len, (unsigned)(READER_TEXT_WIN_SIZE / 1024u));
    } else {
        rd->text_path[0] = '\0';
        rd->text_file_off = 0;
        rd->text = heap_caps_malloc(info.text_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!rd->text) {
            rd->text = malloc(info.text_len + 1);
        }
        if (!rd->text) {
            fclose(f);
            rd->text_len = 0;
            log_load_book_fail(id, path, ESP_ERR_NO_MEM, &info, "text buffer");
            return ESP_ERR_NO_MEM;
        }
        if (fseek(f, (long)info.text_offset, SEEK_SET) != 0 ||
            fread(rd->text, 1, info.text_len, f) != info.text_len) {
            text_body_close(rd);
            rd->text_len = 0;
            fclose(f);
            log_load_book_fail(id, path, ESP_FAIL, &info, "read body");
            return ESP_FAIL;
        }
        rd->text[info.text_len] = '\0';
    }
    rd_line_cache_reset();
    rd_book_scan(rd);

    bool toc_cached = false, pages_cached = false;
    if (rd->text_streaming) {
        lz_cache_load(rd, id, &toc_cached);
        if (!toc_cached) {
            /* EBK TOC is a quick read; only a book without one gets the
             * whole-body heading scan (cached afterwards). */
            if (info.chapter_cnt < 2 && rd->hooks.toc_scan_begin) {
                rd->hooks.toc_scan_begin(rd->hooks.ctx);
            }
            rd_pin_begin(rd);
            rd_load_chapters(rd, f, &info);
            rd_pin_end();
            if (lz_setup(rd)) {
                s_lz.dirty = true;
            }
        }
        if (!reader_is_lazy(rd)) {
            fclose(f);
            text_body_close(rd);
            rd->text_len = 0;
            log_load_book_fail(id, path, ESP_ERR_NO_MEM, &info, "lazy sections");
            return ESP_ERR_NO_MEM;
        }
        s_lz.saved_us = esp_timer_get_time();
        fclose(f);
        ESP_LOGI(TAG, "lazy open: toc cached=%d chapters=%u sections=%u counted=%u",
                 toc_cached, (unsigned)rd->chapter_count, (unsigned)s_lz.sec_count,
                 (unsigned)s_lz.idx_sec);
    } else {
        cache_load(rd, id, &toc_cached, &pages_cached);
        if (!toc_cached) {
            rd_load_chapters(rd, f, &info);
        }
        fclose(f);
        ESP_LOGI(TAG, "page cache toc=%d pages=%d", toc_cached, pages_cached);
        if (!pages_cached) {
            build_page_index(rd);
        }
        if (!toc_cached || !pages_cached) {
            cache_save(rd);
        }
    }

    return ESP_OK;
}

void reader_close(reader_t *rd)
{
    if (!rd) {
        return;
    }
    text_body_close(rd);
    rd->text_len = 0;
    free_page_index(rd);
    rd->text_offset = 0;
    rd_free_chapters(rd);
    rd->id[0] = '\0';
}

bool reader_turn(reader_t *rd, int delta)
{
    if (reader_is_lazy(rd)) {
        if (!lz_turn(rd, delta)) {
            return false;
        }
    } else if (rd->page_count == 0) {
        return false;
    } else if (delta < 0) {
        if (rd->page_index == 0) {
            return false;
        }
        rd->page_index--;
    } else {
        if (rd->page_index + 1 >= rd->page_count) {
            return false;
        }
        rd->page_index++;
    }
    if (!reader_is_lazy(rd)) {
        rd->text_offset = rd->page_starts[rd->page_index];
    }
    return true;
}

bool reader_page_range(reader_t *rd, uint32_t *start, uint32_t *end)
{
    bool lazy = reader_is_lazy(rd);
    if (!reader_has_body(rd) || (lazy ? s_lz.n_pages == 0 : rd->page_count == 0)) {
        return false;
    }
    if (lazy) {
        lz_page_range(start, end);
        return true;
    }
    if (rd->page_index >= rd->page_count) {
        rd->page_index = rd->page_count - 1;
    }
    *start = rd->page_starts[rd->page_index];
    *end = (rd->page_index + 1 < rd->page_count) ? rd->page_starts[rd->page_index + 1]
                                                 : (uint32_t)rd->text_len;
    return true;
}

void reader_lazy_pos(const reader_t *rd, reader_lazy_pos_t *out)
{
    (void)rd;
    out->number = lz_page_number();
    out->total = s_lz.total;
    out->section = s_lz.cur_sec;
    out->page_in_section = s_lz.pg;
    out->section_pages = s_lz.n_pages;
}

bool reader_index_pending(const reader_t *rd)
{
    return reader_is_lazy(rd) && !lz_index_done() && !s_lz.idx_failed;
}

void reader_index_tick(reader_t *rd)
{
    bool done = lz_index_slice(rd);
    if (done || (s_lz.dirty && esp_timer_get_time() - s_lz.saved_us >= LZ_SAVE_EVERY_US)) {
        reader_save_index(rd);
    }
}
