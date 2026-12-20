#pragma once

/* Shared between reader.c, reader_layout.c and reader_toc.c; not for the UI. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_err.h"
#include "reader.h"

#define REFLOW_LINE_MAX 1024 /* bytes; longer lines are never joined */

typedef struct {
    uint32_t text_offset;
    uint32_t text_len;
    uint32_t chapter_cnt;
    uint32_t toc_offset;
    uint32_t text_crc; /* CRC-32 of the body as the 传书 page wrote it */
} ebk_info_t;

/* reader_layout.c */
const char *rd_text_at(reader_t *rd, uint32_t off);
void rd_line_cache_reset(void);
/** Forget / work out how the open book is laid out (hard-wrapped lines, paragraph indents). */
void rd_book_reset(void);
void rd_book_scan(reader_t *rd);
bool rd_is_cjk_digit(uint32_t cp);
bool rd_is_chapter_unit(uint32_t cp);
/** Wrap one page starting at p; returns the offset after it (never past limit). */
uint32_t rd_paginate_one(reader_t *rd, uint32_t p, uint32_t limit);
/** Keep the body file open during a whole-book scan of a streaming book. */
void rd_pin_begin(reader_t *rd);
void rd_pin_end(void);

/* reader_toc.c */
void rd_free_chapters(reader_t *rd);
esp_err_t rd_alloc_chapters(reader_t *rd, size_t n);
/** TOC from the .ebk, or a scan for 第…章/回 headings when it has none. */
void rd_load_chapters(reader_t *rd, FILE *f, const ebk_info_t *info);

/* reader.c */
/** Yield during multi-second full-book scans so IDLE / TWDT can run. */
void rd_scan_yield(uint32_t step);
