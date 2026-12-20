#pragma once

/*
 * Book reader: opens an .ebk body (in RAM, or streamed from the file for large
 * books), builds the table of contents, wraps the text into pages and keeps the
 * page index cache ({id}.pages) next to the book. No drawing: the UI asks for
 * the current page range and draws it line by line with reader_layout_line().
 *
 * One book is open at a time (the lazy page index of streaming books is module
 * state, see reader.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "storage.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Long web novels often have 1000–3000+ chapters. 10000 × sizeof(reader_chapter_t) ≈ 520 KB,
 * allocated from PSRAM. Keep in sync with web CHAPTERS_MAX and TRANSFER_META_CHAPTERS_MAX in
 * transfer.c. */
#define READER_CHAPTERS_MAX 10000
/* In-RAM whole body (Hezhou N16R8 ≈ 8 MB PSRAM). Larger books stream from the file. */
#define READER_TEXT_RAM_MAX    (4u * 1024u * 1024u)
#define READER_TEXT_STREAM_MAX (16u * 1024u * 1024u) /* storage MAX_UPLOAD */
#define READER_TEXT_WIN_SIZE   (256u * 1024u)
/* reader_soft_break(): the newline is a real line break. */
#define READER_NO_BREAK UINT32_MAX
/** reader_open(): the book has no text at all (an empty TXT turned into a book). */
#define READER_ERR_EMPTY ESP_ERR_INVALID_RESPONSE

typedef struct {
    uint32_t text_pos;
    char title[48];
} reader_chapter_t;

/* Page geometry, set by the UI before opening a book or re-laying it out. */
typedef struct {
    int font_scale; /* style scale for font_glyph_advance() */
    int line_extra; /* extra line spacing in px (page cache key only) */
    int lines;      /* text lines per page */
    int width;      /* screen width in px */
    int margin_x;   /* left and right margin in px: line width = width - 2 × margin_x */
} reader_layout_t;

/* Called while a streaming book without a TOC is scanned for chapter headings. */
typedef struct {
    void (*toc_scan_begin)(void *ctx);
    void (*toc_scan_progress)(void *ctx, uint32_t done, uint32_t total);
    void *ctx;
} reader_hooks_t;

typedef struct {
    char id[STORAGE_BOOK_ID_MAX]; /* book id while open, "" otherwise */

    uint8_t *text; /* full UTF-8 body in PSRAM when text_len <= READER_TEXT_RAM_MAX */
    size_t text_len;
    uint32_t text_crc; /* body CRC from the .ebk header: page caches must match it */
    /* File-backed body for larger books: sliding window in text_win for layout/reader. */
    bool text_streaming;
    char text_path[160];
    uint32_t text_file_off; /* .ebk file offset of first text byte */
    uint8_t *text_win;
    uint32_t text_win_base;
    size_t text_win_len;

    size_t text_offset; /* byte offset of current page start */
    /* Byte offset of each page start (in-RAM books). Grown on demand (PSRAM
     * preferred) so long books are fully paginated; freed with the book. */
    uint32_t *page_starts;
    size_t page_cap;
    size_t page_count;
    size_t page_index;

    /* TOC (EBK or heuristic) */
    reader_chapter_t *chapters;
    size_t chapter_count;

    reader_layout_t layout;
    reader_hooks_t hooks;
} reader_t;

/* Position of a streaming book's page (see reader_lazy_pos). */
typedef struct {
    uint32_t number;        /* 1-based page in the book; 0 until every section is counted */
    uint32_t total;         /* pages in the book, once counted */
    uint32_t section;       /* section on screen */
    size_t page_in_section; /* 0-based */
    size_t section_pages;
} reader_lazy_pos_t;

/**
 * Load the body, TOC and page index of book `id` (the TOC and pages from the
 * page cache when still valid). Closes the book that was open. `title` gets the
 * title stored in the .ebk ("" when it has none). The position is not set:
 * call reader_goto() next.
 */
esp_err_t reader_open(reader_t *rd, const char *id, char *title, size_t title_len);

/** Free the body, TOC and page index. */
void reader_close(reader_t *rd);

bool reader_has_body(const reader_t *rd);

/** Streaming book, paginated section by section. */
bool reader_is_lazy(const reader_t *rd);

/** Position on the page holding `off`. */
void reader_goto(reader_t *rd, uint32_t off);

/** Next (+1) or previous (-1) page; false at either end. */
bool reader_turn(reader_t *rd, int delta);

/** Re-wrap after a layout change, staying on the page holding the current offset. */
void reader_relayout(reader_t *rd);

/** Byte range [start, end) of the current page; false when there is no page. */
bool reader_page_range(reader_t *rd, uint32_t *start, uint32_t *end);

/** Page holding `off` (in-RAM books: last page whose start is <= off). */
size_t reader_page_for_offset(const reader_t *rd, uint32_t off);

/** Chapter holding `off`: the last one starting at or before it (0 before the first chapter
 *  or when the book has no TOC). */
size_t reader_chapter_for_offset(const reader_t *rd, uint32_t off);

void reader_lazy_pos(const reader_t *rd, reader_lazy_pos_t *out);

/** Streaming book whose page count is still being worked out. */
bool reader_index_pending(const reader_t *rd);

/** Count pages for a few tens of ms (call when idle); saves the cache now and then. */
void reader_index_tick(reader_t *rd);

/** Save the lazy page counts if they changed (before sleep / leaving the book). */
void reader_save_index(reader_t *rd);

/* ---- Text access, for drawing the page ---- */

/** Make [lo, hi) readable (streaming: load the window). */
bool reader_text_ensure(reader_t *rd, uint32_t lo, uint32_t hi);

/** Decode the code point at `off` into *cp; returns the offset after it. */
uint32_t reader_next_cp(reader_t *rd, uint32_t off, uint32_t *cp);

/**
 * The newline at `nl_off` only wraps a hard-wrapped line: offset where the
 * text continues on the same displayed line, or READER_NO_BREAK.
 */
uint32_t reader_soft_break(reader_t *rd, uint32_t nl_off);

/**
 * Indent in px for a displayed line starting at `off`: two full-width cells at the start of a
 * paragraph in a book whose paragraphs carry no indent of their own (EPUB imports), else 0.
 * reader_layout_line() starts every line with it, so pagination and drawing agree.
 */
int reader_para_indent(reader_t *rd, uint32_t off, int scale);

/** Closing punctuation that may hang past the right margin. */
bool reader_is_hanging_punct(uint32_t cp);

/** One glyph of a laid-out line: code point and x in px from the line start. */
typedef void (*reader_glyph_fn)(void *ctx, uint32_t cp, int x);

/**
 * Lay out the display line starting at `p` (never past `limit`), `max_w` px wide at font
 * scale `scale`: Latin words stay whole, CJK punctuation keeps to the line-start / line-end
 * rules, wrapped lines join. Pagination and drawing both use it, so pages break the same way.
 * Calls `glyph` (when not NULL) for each glyph to draw, spaces left out. Returns the offset
 * where the next line starts.
 */
uint32_t reader_layout_line(reader_t *rd, uint32_t p, uint32_t limit, int max_w, int scale,
                            reader_glyph_fn glyph, void *ctx);

#ifdef __cplusplus
}
#endif
