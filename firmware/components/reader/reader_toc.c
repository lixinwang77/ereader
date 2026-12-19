/* Table of contents: the chapter list stored in the .ebk, or a scan of the
 * body for 第…章/回 headings when the book has none. */
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "reader.h"
#include "reader_priv.h"

static const char *TAG = "reader";

static void toc_scan_progress(reader_t *rd, uint32_t done, uint32_t total)
{
    if (rd->hooks.toc_scan_progress) {
        rd->hooks.toc_scan_progress(rd->hooks.ctx, done, total);
    }
}

void rd_free_chapters(reader_t *rd)
{
    free(rd->chapters);
    rd->chapters = NULL;
    rd->chapter_count = 0;
}

esp_err_t rd_alloc_chapters(reader_t *rd, size_t n)
{
    rd_free_chapters(rd);
    if (n == 0) {
        return ESP_OK;
    }
    if (n > READER_CHAPTERS_MAX) {
        n = READER_CHAPTERS_MAX;
    }
    rd->chapters = heap_caps_calloc(n, sizeof(reader_chapter_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rd->chapters) {
        rd->chapters = calloc(n, sizeof(reader_chapter_t));
    }
    if (!rd->chapters) {
        return ESP_ERR_NO_MEM;
    }
    rd->chapter_count = n;
    return ESP_OK;
}

static esp_err_t load_toc_from_ebk(reader_t *rd, FILE *f, const ebk_info_t *info)
{
    /* More than READER_CHAPTERS_MAX: keep the first READER_CHAPTERS_MAX (rd_alloc_chapters clamps)
     * instead of rejecting the whole TOC and falling back to the heuristic scan. */
    if (info->chapter_cnt == 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    ESP_RETURN_ON_ERROR(rd_alloc_chapters(rd, info->chapter_cnt), TAG, "chapters");
    if (fseek(f, (long)info->toc_offset, SEEK_SET) != 0) {
        rd_free_chapters(rd);
        return ESP_FAIL;
    }
    for (size_t i = 0; i < rd->chapter_count; i++) {
        uint32_t pos = 0;
        uint16_t tlen = 0;
        if (fread(&pos, 4, 1, f) != 1 || fread(&tlen, 2, 1, f) != 1) {
            rd_free_chapters(rd);
            return ESP_FAIL;
        }
        rd->chapters[i].text_pos = pos;
        size_t n = tlen;
        if (n >= sizeof(rd->chapters[i].title)) {
            n = sizeof(rd->chapters[i].title) - 1;
        }
        if (n && fread(rd->chapters[i].title, 1, n, f) != n) {
            rd_free_chapters(rd);
            return ESP_FAIL;
        }
        rd->chapters[i].title[n] = '\0';
        if (tlen > n) {
            fseek(f, (long)(tlen - n), SEEK_CUR);
        }
    }
    return ESP_OK;
}

static void build_toc_heuristic(reader_t *rd)
{
    rd_free_chapters(rd);
    if (!reader_has_body(rd)) {
        return;
    }
    uint32_t len = (uint32_t)rd->text_len;
    uint32_t p = 0;
    size_t count = 0;
    bool at_line = true;
    uint32_t scan_step = 0;
    while (p < len && count < READER_CHAPTERS_MAX) {
        rd_scan_yield(++scan_step);
        if (rd->text_streaming && (scan_step & 4095u) == 0) {
            toc_scan_progress(rd, p / 2, len);
        }
        (void)reader_text_ensure(rd, p, p + 256u);
        if (at_line) {
            uint32_t q = p;
            uint32_t cp = 0;
            q = reader_next_cp(rd, q, &cp);
            if (cp == 0x7B2C) {
                bool got_num = false;
                while (q < len) {
                    uint32_t n = reader_next_cp(rd, q, &cp);
                    if (cp == '\n' || cp == '\r') {
                        break;
                    }
                    if (rd_is_cjk_digit(cp)) {
                        got_num = true;
                        q = n;
                        continue;
                    }
                    if (got_num && rd_is_chapter_unit(cp)) {
                        count++;
                    }
                    break;
                }
            }
        }
        uint32_t cp = 0;
        uint32_t n = reader_next_cp(rd, p, &cp);
        at_line = (cp == '\n');
        p = n;
    }
    if (count == 0) {
        return;
    }
    if (rd_alloc_chapters(rd, count) != ESP_OK) {
        return;
    }
    p = 0;
    at_line = true;
    size_t idx = 0;
    scan_step = 0;
    while (p < len && idx < rd->chapter_count) {
        rd_scan_yield(++scan_step);
        if (rd->text_streaming && (scan_step & 4095u) == 0) {
            toc_scan_progress(rd, len / 2 + p / 2, len);
        }
        (void)reader_text_ensure(rd, p, p + 512u);
        if (at_line) {
            uint32_t q = p;
            uint32_t cp = 0;
            q = reader_next_cp(rd, q, &cp);
            if (cp == 0x7B2C) {
                bool got_num = false;
                uint32_t unit = 0;
                while (q < len) {
                    uint32_t n = reader_next_cp(rd, q, &cp);
                    if (cp == '\n' || cp == '\r') {
                        break;
                    }
                    if (rd_is_cjk_digit(cp)) {
                        got_num = true;
                        q = n;
                        continue;
                    }
                    if (got_num && rd_is_chapter_unit(cp)) {
                        unit = n;
                    }
                    break;
                }
                if (unit) {
                    rd->chapters[idx].text_pos = p;
                    uint32_t line_end = unit;
                    while (line_end < len) {
                        uint32_t c2 = 0;
                        uint32_t nn = reader_next_cp(rd, line_end, &c2);
                        if (c2 == '\n' || c2 == '\r') {
                            break;
                        }
                        line_end = nn;
                    }
                    size_t tlen = (size_t)(line_end - p);
                    if (tlen >= sizeof(rd->chapters[idx].title)) {
                        tlen = sizeof(rd->chapters[idx].title) - 1;
                    }
                    const char *src = rd_text_at(rd, p);
                    if (src) {
                        while (tlen > 0 &&
                               (src[tlen - 1] == ' ' || src[tlen - 1] == '\t' ||
                                (uint8_t)src[tlen - 1] == 0xA0)) {
                            tlen--;
                        }
                        memcpy(rd->chapters[idx].title, src, tlen);
                    }
                    rd->chapters[idx].title[tlen] = '\0';
                    idx++;
                }
            }
        }
        uint32_t cp = 0;
        uint32_t n = reader_next_cp(rd, p, &cp);
        at_line = (cp == '\n');
        p = n;
    }
    rd->chapter_count = idx;
    ESP_LOGI(TAG, "heuristic TOC chapters=%u", (unsigned)rd->chapter_count);
}

void rd_load_chapters(reader_t *rd, FILE *f, const ebk_info_t *info)
{
    rd_free_chapters(rd);
    bool use_ebk = false;
    if (info->chapter_cnt >= 2) {
        if (load_toc_from_ebk(rd, f, info) == ESP_OK) {
            use_ebk = true;
        }
    } else if (info->chapter_cnt == 1) {
        /* Single stub chapter (title @ 0) is common from minimal packer — prefer heuristic. */
        if (load_toc_from_ebk(rd, f, info) == ESP_OK && rd->chapter_count == 1 &&
            rd->chapters[0].text_pos == 0) {
            rd_free_chapters(rd);
        } else if (rd->chapter_count >= 1) {
            use_ebk = true;
        }
    }
    if (!use_ebk) {
        build_toc_heuristic(rd);
    }
    ESP_LOGI(TAG, "TOC source=%s count=%u", use_ebk ? "ebk" : "heuristic",
             (unsigned)rd->chapter_count);
}
