#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "font.h"
#include "font_data.h"
#include "power.h"
#include "transfer.h"

static const char *TAG = "ui";

/* Design metrics (墨水屏阅读器 UI 设计稿 · 书架) */
#define UI_MARGIN_X      24
#define UI_HEADER_H      72
#define UI_ROW_H         64
#define UI_FOOTER_H      44
#define UI_ROWS          UI_SHELF_ROWS /* 10 */
#define UI_FLUSH_IDLE_MS 400
#define UI_TRANSFER_IDLE_MS (5 * 60 * 1000) /* 5 min no key / SoftAP / HTTP */

/*
 * Reading page turns: full-screen fast (P12/N24 DU).
 * Windowed partial_fast left fine gray horizontal residue on BWRY A1;
 * same short LUT as full-frame DTM is cleaner for whole-page body.
 *
 * Periodic OTP ghost clear: set UI_GHOST_CLEAR_EVERY to N>0 to run OTP
 * full every N fast turns (~8–15 s). 0 = off (fast turns only) — paused
 * after eye PASS on TRES 768×552; re-enable if DU ghosting returns.
 */
#define UI_GHOST_CLEAR_EVERY 0

/* Progress write coalescing (docs §5 睡眠与状态保存 / §9 频繁写进度 → 合并写入).
 * Page turns only update RAM; the .progress file is written after N unsaved turns,
 * after a short idle with no key, and always before leaving the book / blank / sleep. */
#define UI_PROGRESS_SAVE_EVERY   10
#define UI_PROGRESS_IDLE_MS      (5 * 1000)

/* Transfer screen layout (portrait 552×768, mock). */
#define XFER_BADGE_PAD_X 10
#define XFER_BADGE_PAD_Y 6
#define XFER_QR_TOP      92
#define XFER_QR_BOX      220
#define XFER_QR_GAP      20
#define XFER_QR_MODULE   6
#define XFER_DETAIL_TOP  380
#define XFER_FOOTER_TOP  (GFX_H - UI_FOOTER_H)

#define READ_MARGIN_X 24
#define READ_TOP      28
/* Long web novels often have 1000–3000+ chapters. 10000 × sizeof(ui_chapter_t) ≈ 520 KB,
 * allocated from PSRAM (see alloc_chapters). Keep in sync with web CHAPTERS_MAX and
 * TRANSFER_META_CHAPTERS_MAX in transfer.c. */
#define UI_CHAPTERS_MAX 10000
/* In-RAM whole body (Hezhou N16R8 ≈ 8 MB PSRAM). Larger books stream from the file. */
#define UI_TEXT_RAM_MAX    (4u * 1024u * 1024u)
#define UI_TEXT_STREAM_MAX (16u * 1024u * 1024u) /* storage MAX_UPLOAD */
#define UI_TEXT_WIN_SIZE   (256u * 1024u)
#define TB_NO_BREAK        UINT32_MAX
#define UI_SHELF_ERR_MS  8000

static char s_shelf_open_err[72];
static int64_t s_shelf_open_err_until_ms;
static char s_shelf_loading_hint[72];
static int64_t s_last_scan_yield_us;
static int64_t s_last_shelf_progress_us;
static int64_t s_last_shelf_progress_log_us;
#define UI_SHELF_PROGRESS_US (5 * 1000000LL)
static FILE *s_text_win_file; /* pinned during streaming full-book scans */

typedef enum {
    FLUSH_FAST = 0,
    FLUSH_PARTIAL_FAST,
    FLUSH_OTP_FULL,
    FLUSH_CLEAN_FAST, /* fast black → white → content: clears ghosting in ~1.5 s */
} flush_mode_t;

static void render_bookshelf(ui_state_t *ui);
static esp_err_t flush_screen_mode(ui_state_t *ui, flush_mode_t mode);

static void text_win_stream_pin_end(void)
{
    if (s_text_win_file) {
        fclose(s_text_win_file);
        s_text_win_file = NULL;
    }
}

static void text_win_stream_pin_begin(ui_state_t *ui)
{
    text_win_stream_pin_end();
    if (ui && ui->text_streaming && ui->text_path[0]) {
        s_text_win_file = fopen(ui->text_path, "rb");
        if (!s_text_win_file) {
            ESP_LOGE(TAG, "stream pin fopen failed: %s", ui->text_path);
        }
    }
}

/** Yield during multi-second full-book scans so IDLE / TWDT can run (large EBK1). */
static void long_scan_yield(uint32_t step)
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

static void shelf_stream_index_progress(ui_state_t *ui, uint32_t p, uint32_t len)
{
    if (!s_shelf_loading_hint[0] || !ui->text_streaming || ui->screen != UI_SCREEN_BOOKSHELF) {
        return;
    }
    int64_t now = esp_timer_get_time();
    unsigned pct = 0;
    if (len > 0) {
        pct = (unsigned)((uint64_t)p * 100ULL / len);
        if (pct > 100) {
            pct = 100;
        } else if (p > 0 && pct == 0) {
            pct = 1; /* byte math truncates to 0 on the first ~1% of body */
        }
    }
    char buf[sizeof(s_shelf_loading_hint)];
    snprintf(buf, sizeof(buf), "正在建立目录… %u%%", pct);
    if (now - s_last_shelf_progress_log_us >= 3000000) {
        s_last_shelf_progress_log_us = now;
        ESP_LOGI(TAG, "shelf index: %u%% (%u / %u bytes)", pct, (unsigned)p, (unsigned)len);
    }
    /* A panel refresh takes ~1 s: redraw only when the number changed, and
     * count the interval from the end of the last refresh. */
    if (strcmp(buf, s_shelf_loading_hint) == 0 ||
        (now - s_last_shelf_progress_us) < UI_SHELF_PROGRESS_US) {
        return;
    }
    snprintf(s_shelf_loading_hint, sizeof(s_shelf_loading_hint), "%s", buf);
    render_bookshelf(ui);
    (void)flush_screen_mode(ui, FLUSH_PARTIAL_FAST);
    s_last_shelf_progress_us = esp_timer_get_time();
}

#define UI_MENU_ROWS  6
#define UI_LIST_ROWS  10

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void shelf_open_err_clear(void)
{
    s_shelf_open_err[0] = '\0';
    s_shelf_open_err_until_ms = 0;
}

static void shelf_open_err_set(esp_err_t err, uint32_t text_len)
{
    if (err == ESP_ERR_INVALID_SIZE) {
        snprintf(s_shelf_open_err, sizeof(s_shelf_open_err),
                 "正文过大(限%uMB)", (unsigned)(UI_TEXT_STREAM_MAX / (1024u * 1024u)));
    } else if (err == ESP_ERR_NO_MEM) {
        snprintf(s_shelf_open_err, sizeof(s_shelf_open_err), "内存不足");
    } else if (err == ESP_ERR_INVALID_ARG) {
        snprintf(s_shelf_open_err, sizeof(s_shelf_open_err), "不是有效EBK");
    } else {
        snprintf(s_shelf_open_err, sizeof(s_shelf_open_err), "无法打开");
    }
    (void)text_len;
    s_shelf_open_err_until_ms = now_ms() + UI_SHELF_ERR_MS;
}

/* Wi-Fi glyph before 「传书」. Thin 1px arcs vanish on BWRY e-ink; use ~3px
 * solid black stroke + fat hub (~34×30 box) so the icon reads as a clear mark. */
static void draw_wifi_icon(gfx_t *g, int x, int y, uint8_t color)
{
    const int cx = x + 17;
    const int cy = y + 26;
    const int stroke = 3;
    static const int radii[] = {7, 13, 19};

    for (size_t i = 0; i < sizeof(radii) / sizeof(radii[0]); i++) {
        int r = radii[i];
        int r_in = r - stroke;
        if (r_in < 1) {
            r_in = 1;
        }
        int r_in2 = r_in * r_in;
        int r_out2 = r * r;
        for (int dy = 0; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 >= r_in2 && d2 <= r_out2) {
                    gfx_set_pixel(g, cx + dx, cy - dy, color);
                }
            }
        }
    }
    gfx_fill_rect(g, cx - 3, cy - 3, 6, 6, color);
}

/* Charging bolt filling the box (x, y, w, h), point-in-polygon per pixel.
 * Drawn beside the battery at near text height: inside the outline it would
 * be too small to survive e-ink at footer size. */
static void draw_bolt(gfx_t *g, int x, int y, int w, int h, uint8_t color)
{
    /* Outline in 1/16ths of the box: flat top, down-left stroke, notch, tip. */
    static const int8_t px[] = {8, 2, 7, 5, 14, 9, 13};
    static const int8_t py[] = {0, 9, 9, 16, 7, 7, 0};
    const int n = (int)sizeof(px);
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            /* Pixel centre in the same 1/16 units (×2 to stay integer). */
            int qx = (2 * i + 1) * 16, qy = (2 * j + 1) * 16;
            bool in = false;
            for (int a = 0, b = n - 1; a < n; b = a++) {
                int ax = px[a] * 2 * w, ay = py[a] * 2 * h;
                int bx = px[b] * 2 * w, by = py[b] * 2 * h;
                if ((ay > qy) == (by > qy)) {
                    continue; /* edge does not cross this row */
                }
                /* Crossing x = ax + (bx - ax)(qy - ay) / (by - ay); count it if right of qx. */
                int64_t lhs = (int64_t)(qx - ax) * (by - ay);
                int64_t rhs = (int64_t)(bx - ax) * (qy - ay);
                if (by > ay ? lhs < rhs : lhs > rhs) {
                    in = !in;
                }
            }
            if (in) {
                gfx_set_pixel(g, x + i, y + j, color);
            }
        }
    }
}

/* Battery outline (2 px) with its terminal nub, filled to `pct`. Outline box
 * is w × h at (x, y), the nub sticks out 3 px on the right. */
static void draw_battery_icon(gfx_t *g, int x, int y, int w, int h, int pct, uint8_t fg,
                              uint8_t bg)
{
    const int t = 2;
    gfx_fill_rect(g, x, y, w, h, fg);
    gfx_fill_rect(g, x + t, y + t, w - 2 * t, h - 2 * t, bg);
    int nub_h = h / 2;
    gfx_fill_rect(g, x + w, y + (h - nub_h) / 2, 3, nub_h, fg);
    /* 1 px gap between outline and charge so a full cell still reads as a cell. */
    int ix = x + t + 1, iy = y + t + 1, iw = w - 2 * t - 2, ih = h - 2 * t - 2;
    if (pct > 0) {
        int fw = (iw * pct + 50) / 100;
        gfx_fill_rect(g, ix, iy, fw < 2 ? 2 : fw, ih, fg);
    }
}

/*
 * Battery status ending at `right_x`, text top at `y` in style `st`:
 * [icon] 73%  on battery,  ⚡[icon] 充电 / 已充满  on USB.
 * Returns the left edge, or right_x when there is nothing to show (no
 * battery reading and no USB). Only drawn with the screen it belongs to:
 * the mark is current as of the last refresh, never refreshed on its own.
 */
static int draw_battery_status(gfx_t *g, int right_x, int y, const font_style_t *st)
{
    power_battery_t b;
    power_battery_get(&b);
    if (!b.valid && !b.usb) {
        return right_x;
    }
    char txt[16];
    if (b.usb) {
        snprintf(txt, sizeof(txt), "%s", b.charging ? "充电" : (b.valid ? "已充满" : ""));
    } else {
        snprintf(txt, sizeof(txt), "%d%%", b.percent);
    }
    int cell = font_cell_px(st->scale);
    int ih = cell * 9 / 16;
    if (ih < 11) {
        ih = 11;
    }
    int iw = ih * 2;
    int x = right_x;
    if (txt[0]) {
        x = right_x - font_text_width(txt, st->scale);
        font_draw_text(g, x, y, txt, st, 0);
        x -= cell / 4;
    }
    x -= iw + 3; /* + nub */
    /* Charging (or full) on USB: show the cell full rather than a voltage guess. */
    int pct = b.usb && (!b.charging || !b.valid) ? 100 : b.percent;
    draw_battery_icon(g, x, y + (cell - ih) / 2, iw, ih, pct, st->fg,
                      st->opaque ? st->bg : EPD_COLOR_WHITE);
    if (b.usb) {
        int bh = cell * 13 / 16;
        int bw = bh * 11 / 16;
        x -= bw + 2;
        draw_bolt(g, x, y + (cell - bh) / 2, bw, bh, st->fg);
    }
    return x;
}

static int total_rows(const ui_state_t *ui)
{
    return 1 + (int)ui->book_count;
}

static int rows_on_page(const ui_state_t *ui, int page)
{
    int total = total_rows(ui);
    int start = page * UI_ROWS;
    if (start >= total) {
        return 0;
    }
    int n = total - start;
    return n > UI_ROWS ? UI_ROWS : n;
}

static int bookshelf_page_count(const ui_state_t *ui)
{
    int total = total_rows(ui);
    return total <= 0 ? 1 : (total + UI_ROWS - 1) / UI_ROWS;
}

static void ensure_cursor_visible(ui_state_t *ui)
{
    if (ui->cursor < 0) {
        ui->cursor = 0;
    }
    int total = total_rows(ui);
    if (ui->cursor >= total) {
        ui->cursor = total > 0 ? total - 1 : 0;
    }
    ui->page = ui->cursor / UI_ROWS;
}

/* Load title / progress for the book rows of shelf `page` (page 0 starts with 传书). */
static void shelf_load_page(ui_state_t *ui, int page)
{
    if (ui->page_books_page == page) {
        return;
    }
    int start = page * UI_ROWS;
    for (int i = 0; i < UI_ROWS; i++) {
        storage_book_info_t *b = &ui->page_books[i];
        int bi = start + i - 1; /* shelf index; row 0 is 传书 */
        if (bi < 0 || (size_t)bi >= ui->book_count) {
            memset(b, 0, sizeof(*b));
            continue;
        }
        /* A book deleted since the scan keeps its id as the title; opening it fails. */
        (void)storage_book_info(ui->shelf[bi].id, b);
    }
    ui->page_books_page = page;
}

/* Details of the book at shelf index `bi` (0 = most recent), or NULL. */
static const storage_book_info_t *shelf_book(ui_state_t *ui, size_t bi)
{
    if (!ui->shelf || bi >= ui->book_count) {
        return NULL;
    }
    int row = (int)bi + 1;
    shelf_load_page(ui, row / UI_ROWS);
    return &ui->page_books[row % UI_ROWS];
}

static int shelf_find(const ui_state_t *ui, const char *id)
{
    for (size_t i = 0; ui->shelf && i < ui->book_count; i++) {
        if (strcmp(ui->shelf[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

esp_err_t ui_reload_books(ui_state_t *ui)
{
    if (!ui) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Keep the selection on the same book when the order changes (the book just
     * read moves to the top). */
    char sel[STORAGE_BOOK_ID_MAX] = "";
    if (ui->shelf && ui->cursor > 0 && (size_t)(ui->cursor - 1) < ui->book_count) {
        memcpy(sel, ui->shelf[ui->cursor - 1].id, sizeof(sel));
    }
    free(ui->shelf);
    ui->shelf = NULL;
    ui->book_count = 0;
    ui->page_books_page = -1;

    storage_shelf_entry_t *shelf = NULL;
    size_t n = 0;
    esp_err_t err = storage_scan_shelf(&shelf, &n);
    ui->shelf = shelf;
    ui->book_count = n;
    if (sel[0]) {
        int i = shelf_find(ui, sel);
        if (i >= 0) {
            ui->cursor = i + 1;
        }
    }
    ensure_cursor_visible(ui);
    ESP_LOGI(TAG, "bookshelf books=%u (%s)", (unsigned)n, esp_err_to_name(err));
    for (size_t i = 0; i < n && i < 3; i++) {
        ESP_LOGI(TAG, "  shelf #%u %s seq=%u", (unsigned)(i + 1), shelf[i].id,
                 (unsigned)shelf[i].seq);
    }
    return err;
}

void ui_request_flush(ui_state_t *ui)
{
    ui->dirty = true;
    ui->flush_pending = true;
    ui->last_input_ms = now_ms();
}

/* Line pitch before the page is spread to fill the body (see read_line_h). */
static int read_line_base_h(const ui_state_t *ui)
{
    int scale = ui->font_scale;
    if (scale >= FONT_EXT_MIN_PX) {
        /* Native font: line pitch 1.5 × glyph (36 px → 54 px) + line_extra */
        int cell = font_cell_px(scale);
        return cell + cell / 2 + ui->line_extra;
    }
    if (scale < 1) {
        scale = 1;
    }
    if (scale > 3) {
        scale = 3;
    }
    /* 16px glyph × scale + base pad (~22 at scale 2 → 54px line) + line_extra */
    return (int)FONT_GLYPH_PX * scale + 22 + ui->line_extra;
}

/* Native reading sizes, smallest first; only those with a font file are offered. */
static const int k_native_px[] = {32, 36, 40};
#define NATIVE_PX_DEFAULT 36
#define READ_FOOTER_PX 24 /* book title and page number under the text */

/* Native font sizes for the bookshelf and transfer screens. */
#define UI_PX_TITLE 40 /* screen titles: 书架, 传书 */
#define UI_PX_ITEM  36 /* book titles in the list */
#define UI_PX_META  32 /* progress, counts, Wi-Fi details */
#define UI_PX_SMALL 24 /* footers, captions, tips */
/* 传书屏连接信息：比书架 meta 再大一号，便于 552×768 一臂距离阅读 */
#define UI_PX_TRANSFER_DETAIL 40 /* SSID / 密码 / URL 值 */
#define UI_PX_TRANSFER_LABEL 36 /* Wi-Fi / 密码 / 网址 标签 */
#define UI_PX_TRANSFER_HINT   32 /* 二维码说明、无网提示、连接状态角标 */

/* Style scale for a native size, or the built-in 16 px font × fallback when
 * the font file is missing. */
static int ui_font(int px, int fallback_scale)
{
    return font_ext_available(px) ? px : fallback_scale;
}

/* Closing punctuation may hang past the right margin instead of starting a
 * line (its ink sits in the left half of the cell). */
static bool is_hanging_punct(uint32_t cp)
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

static int read_body_h(void)
{
    /* 12 px clear above the footer rule so the last line never touches it */
    return GFX_H - READ_TOP - UI_FOOTER_H - 12;
}

/* The last line needs only its glyph cell, not the spacing below it. */
static int read_lines(const ui_state_t *ui)
{
    int lh = read_line_base_h(ui);
    int cell = font_cell_px(ui->font_scale);
    if (lh <= 0 || read_body_h() < cell) {
        return 1;
    }
    return (read_body_h() - cell) / lh + 1;
}

/* Pitch used on the page: the base pitch plus the space left under the last
 * line shared out between the lines, so the text fills the body evenly
 * instead of leaving a gap above the footer. */
static int read_line_h(const ui_state_t *ui)
{
    int lh = read_line_base_h(ui);
    int n = read_lines(ui);
    if (n <= 1) {
        return lh;
    }
    int spare = read_body_h() - font_cell_px(ui->font_scale) - (n - 1) * lh;
    return lh + (spare > 0 ? spare / (n - 1) : 0);
}

static const char *scale_label(int scale)
{
    if (scale >= FONT_EXT_MIN_PX) {
        static char buf[16];
        const char *name = scale <= 32 ? "小" : (scale <= 36 ? "中" : "大");
        snprintf(buf, sizeof(buf), "%s %d", name, scale);
        return buf;
    }
    if (scale <= 1) {
        return "小";
    }
    if (scale == 2) {
        return "中";
    }
    return "大";
}

static const char *spacing_label(int extra)
{
    if (extra <= 0) {
        return "紧";
    }
    if (extra <= 8) {
        return "标准";
    }
    if (extra <= 16) {
        return "宽";
    }
    return "更宽";
}

/* ---- Minimal .ebk body + TOC loader ---- */

typedef struct {
    uint32_t text_offset;
    uint32_t text_len;
    uint32_t chapter_cnt;
    uint32_t toc_offset;
} ebk_info_t;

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
    (void)text_crc;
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
    return ESP_OK;
}

static void log_load_book_fail(const storage_book_info_t *book, const char *path, esp_err_t err,
                               const ebk_info_t *info, const char *detail)
{
    const char *id = book ? book->id : "?";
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

static const char *utf8_next_cp(const char *s, const char *end, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    if (s >= end) {
        *cp = 0;
        return s;
    }
    if (p[0] < 0x80) {
        *cp = p[0];
        return s + 1;
    }
    if ((p[0] & 0xE0) == 0xC0 && s + 1 < end) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return s + 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && s + 2 < end) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return s + 3;
    }
    *cp = 0xFFFD;
    return s + 1;
}

static bool is_cjk_digit(uint32_t cp)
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

static bool is_chapter_unit(uint32_t cp)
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
#define REFLOW_LINE_MAX 1024 /* bytes; longer lines are never joined */
#define UI_TEXT_WIN_LOOKBACK (REFLOW_WINDOW * REFLOW_LINE_MAX + 1024u)

typedef struct {
    uint32_t start_off;
    uint32_t before_off; /* start of line above; 0 until looked up */
    uint32_t stop_off;   /* offset of line end ('\n' or scan cap) */
    int16_t width;
    bool indent;
    bool cjk;
} line_info_t;

static line_info_t s_line_cache[16];
static unsigned s_line_next;

static void line_cache_reset(void);
static void lz_reset(void);

static bool book_has_body(const ui_state_t *ui)
{
    return ui && ui->text_len > 0 && (ui->text != NULL || ui->text_streaming);
}

static void text_body_close(ui_state_t *ui)
{
    if (!ui) {
        return;
    }
    text_win_stream_pin_end();
    lz_reset();
    free(ui->text);
    ui->text = NULL;
    free(ui->text_win);
    ui->text_win = NULL;
    ui->text_streaming = false;
    ui->text_path[0] = '\0';
    ui->text_file_off = 0;
    ui->text_win_base = 0;
    ui->text_win_len = 0;
}

static bool text_win_ensure(ui_state_t *ui, uint32_t need_lo, uint32_t need_hi)
{
    if (!ui->text_streaming) {
        return need_lo <= ui->text_len;
    }
    if (need_hi > ui->text_len) {
        need_hi = (uint32_t)ui->text_len;
    }
    if (need_lo >= need_hi) {
        return need_lo <= ui->text_len;
    }
    if (ui->text_win && need_lo >= ui->text_win_base &&
        need_hi <= ui->text_win_base + (uint32_t)ui->text_win_len) {
        return true;
    }
    uint32_t lo = need_lo > UI_TEXT_WIN_LOOKBACK ? need_lo - UI_TEXT_WIN_LOOKBACK : 0;
    uint32_t hi = lo + UI_TEXT_WIN_SIZE;
    if (hi > ui->text_len) {
        hi = (uint32_t)ui->text_len;
    }
    if (hi - lo < UI_TEXT_WIN_SIZE && lo > 0) {
        uint32_t extra = UI_TEXT_WIN_SIZE - (hi - lo);
        lo = lo > extra ? lo - extra : 0;
    }
    size_t want = hi - lo;
    FILE *f = s_text_win_file;
    bool close_f = false;
    if (!f) {
        f = fopen(ui->text_path, "rb");
        close_f = true;
    }
    if (!f) {
        return false;
    }
    if (fseek(f, (long)(ui->text_file_off + lo), SEEK_SET) != 0) {
        if (close_f) {
            fclose(f);
        }
        return false;
    }
    size_t got = fread(ui->text_win, 1, want, f);
    if (close_f) {
        fclose(f);
    }
    ui->text_win_base = lo;
    ui->text_win_len = got;
    line_cache_reset();
    if (got == 0 || need_lo < lo || need_lo >= lo + got) {
        return false;
    }
    /* Callers may pass a large need_hi for prefetch; only need_lo must be readable. */
    if (need_hi > ui->text_len) {
        need_hi = (uint32_t)ui->text_len;
    }
    if (need_hi <= need_lo) {
        return true;
    }
    return need_hi <= lo + got;
}

static const char *text_at(ui_state_t *ui, uint32_t off)
{
    if (!ui || off > ui->text_len) {
        return NULL;
    }
    if (!ui->text_streaming) {
        return (const char *)ui->text + off;
    }
    if (!text_win_ensure(ui, off, off + 1)) {
        return NULL;
    }
    return (const char *)ui->text_win + (off - ui->text_win_base);
}

static uint32_t utf8_next_off(ui_state_t *ui, uint32_t off, uint32_t *cp)
{
    if (off >= ui->text_len) {
        *cp = 0;
        return off;
    }
    if (!text_win_ensure(ui, off, off + 4)) {
        *cp = 0;
        return off;
    }
    const char *s = text_at(ui, off);
    uint32_t win_end = ui->text_streaming ? ui->text_win_base + (uint32_t)ui->text_win_len
                                        : (uint32_t)ui->text_len;
    const char *end = ui->text_streaming
                          ? (const char *)ui->text_win + (win_end - ui->text_win_base)
                          : (const char *)ui->text + ui->text_len;
    const char *next = utf8_next_cp(s, end, cp);
    if (!next || next <= s) {
        return off + 1;
    }
    return off + (uint32_t)(next - s);
}

static void line_cache_reset(void)
{
    memset(s_line_cache, 0, sizeof(s_line_cache));
    s_line_next = 0;
}

static bool cp_is_indent(uint32_t cp)
{
    return cp == 0x3000 || cp == ' ' || cp == '\t';
}

/* Width and kind of the line starting at off. Cached for pagination/reflow. */
static line_info_t line_info_at(ui_state_t *ui, uint32_t off)
{
    for (int i = 0; i < 16; i++) {
        if (s_line_cache[i].start_off == off) {
            return s_line_cache[i];
        }
    }
    line_info_t li = {.start_off = off};
    uint32_t line_end = off + REFLOW_LINE_MAX;
    if (line_end > ui->text_len) {
        line_end = (uint32_t)ui->text_len;
    }
    (void)text_win_ensure(ui, off, line_end);
    const uint8_t *p = (const uint8_t *)text_at(ui, off);
    if (!p) {
        return li;
    }
    uint32_t avail = line_end - off;
    if (ui->text_streaming) {
        uint32_t win_end = ui->text_win_base + (uint32_t)ui->text_win_len;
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
        const uint8_t *bp = (const uint8_t *)text_at(ui, scan);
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
                const uint8_t *b2 = (const uint8_t *)text_at(ui, scan + 1);
                const uint8_t *b3 = (const uint8_t *)text_at(ui, scan + 2);
                if (!(c == 0xE3 && b2 && b3 && b2[0] == 0x80 && b3[0] == 0x80)) {
                    cjk = true;
                }
            } else if (c == 0xEF) {
                const uint8_t *b2 = (const uint8_t *)text_at(ui, scan + 1);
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
    li.cjk = cjk && (scan < line_end || line_end == ui->text_len);
    s_line_cache[s_line_next++ & 15] = li;
    return li;
}

static uint32_t line_start_before_off(ui_state_t *ui, uint32_t nl_off)
{
    if (nl_off == 0) {
        return 0;
    }
    uint32_t p = nl_off;
    uint32_t back = 0;
    while (p > 0 && back < REFLOW_LINE_MAX) {
        p--;
        back++;
        const char *c = text_at(ui, p);
        if (c && *c == '\n') {
            return p + 1;
        }
    }
    return 0;
}

static uint32_t line_above_off(ui_state_t *ui, uint32_t ls_off)
{
    if (ls_off == 0) {
        return 0;
    }
    return line_start_before_off(ui, ls_off - 1);
}

static bool line_is_heading_at(ui_state_t *ui, uint32_t off)
{
    uint32_t cp = 0;
    uint32_t q = utf8_next_off(ui, off, &cp);
    if (cp != 0x7B2C) {
        return false;
    }
    bool got_num = false;
    while (q < ui->text_len) {
        uint32_t n = utf8_next_off(ui, q, &cp);
        if (is_cjk_digit(cp)) {
            got_num = true;
            q = n;
            continue;
        }
        return got_num && is_chapter_unit(cp);
    }
    return false;
}

/* Soft wrap past nl_off, or TB_NO_BREAK for a hard break. */
static uint32_t soft_break_off(ui_state_t *ui, uint32_t nl_off)
{
    uint32_t next = nl_off + 1;
    if (next >= ui->text_len) {
        return TB_NO_BREAK;
    }
    const char *nc = text_at(ui, next);
    if (!nc || *nc == '\n' || *nc == '\r' || line_is_heading_at(ui, next)) {
        return TB_NO_BREAK;
    }
    uint32_t ps_off = 0;
    for (int i = 0; i < 16; i++) {
        if (s_line_cache[i].start_off && s_line_cache[i].stop_off == nl_off) {
            ps_off = s_line_cache[i].start_off;
            break;
        }
    }
    if (!ps_off) {
        ps_off = line_start_before_off(ui, nl_off);
    }
    line_info_t prev = line_info_at(ui, ps_off);
    if (!prev.cjk) {
        return TB_NO_BREAK;
    }
    line_info_t nx = line_info_at(ui, next);
    for (int i = 0; i < 16; i++) {
        if (s_line_cache[i].start_off == next) {
            s_line_cache[i].before_off = ps_off;
        }
    }
    if (nx.indent && !prev.indent) {
        return TB_NO_BREAK;
    }
    int wl = nx.width;
    uint32_t ls = ps_off;
    for (int k = 0; k < REFLOW_WINDOW; k++) {
        line_info_t li = (k == 0) ? prev : line_info_at(ui, ls);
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
        ls = line_above_off(ui, ls);
    }
    if (wl < REFLOW_MIN_COLS || prev.width < wl - REFLOW_SLACK_COLS) {
        return TB_NO_BREAK;
    }
    if (nx.indent) {
        while (next < ui->text_len) {
            uint32_t cp = 0;
            uint32_t n = utf8_next_off(ui, next, &cp);
            if (!cp_is_indent(cp)) {
                break;
            }
            next = n;
        }
    }
    return next;
}

static void free_chapters(ui_state_t *ui)
{
    free(ui->chapters);
    ui->chapters = NULL;
    ui->chapter_count = 0;
}

static esp_err_t alloc_chapters(ui_state_t *ui, size_t n)
{
    free_chapters(ui);
    if (n == 0) {
        return ESP_OK;
    }
    if (n > UI_CHAPTERS_MAX) {
        n = UI_CHAPTERS_MAX;
    }
    ui->chapters = heap_caps_calloc(n, sizeof(ui_chapter_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ui->chapters) {
        ui->chapters = calloc(n, sizeof(ui_chapter_t));
    }
    if (!ui->chapters) {
        return ESP_ERR_NO_MEM;
    }
    ui->chapter_count = n;
    return ESP_OK;
}

static esp_err_t load_toc_from_ebk(ui_state_t *ui, FILE *f, const ebk_info_t *info)
{
    /* More than UI_CHAPTERS_MAX: keep the first UI_CHAPTERS_MAX (alloc_chapters clamps)
     * instead of rejecting the whole TOC and falling back to the heuristic scan. */
    if (info->chapter_cnt == 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    ESP_RETURN_ON_ERROR(alloc_chapters(ui, info->chapter_cnt), TAG, "chapters");
    if (fseek(f, (long)info->toc_offset, SEEK_SET) != 0) {
        free_chapters(ui);
        return ESP_FAIL;
    }
    for (size_t i = 0; i < ui->chapter_count; i++) {
        uint32_t pos = 0;
        uint16_t tlen = 0;
        if (fread(&pos, 4, 1, f) != 1 || fread(&tlen, 2, 1, f) != 1) {
            free_chapters(ui);
            return ESP_FAIL;
        }
        ui->chapters[i].text_pos = pos;
        size_t n = tlen;
        if (n >= sizeof(ui->chapters[i].title)) {
            n = sizeof(ui->chapters[i].title) - 1;
        }
        if (n && fread(ui->chapters[i].title, 1, n, f) != n) {
            free_chapters(ui);
            return ESP_FAIL;
        }
        ui->chapters[i].title[n] = '\0';
        if (tlen > n) {
            fseek(f, (long)(tlen - n), SEEK_CUR);
        }
    }
    return ESP_OK;
}

static void build_toc_heuristic(ui_state_t *ui)
{
    free_chapters(ui);
    if (!book_has_body(ui)) {
        return;
    }
    uint32_t len = (uint32_t)ui->text_len;
    uint32_t p = 0;
    size_t count = 0;
    bool at_line = true;
    uint32_t scan_step = 0;
    while (p < len && count < UI_CHAPTERS_MAX) {
        long_scan_yield(++scan_step);
        if (ui->text_streaming && (scan_step & 4095u) == 0) {
            shelf_stream_index_progress(ui, p / 2, len);
        }
        (void)text_win_ensure(ui, p, p + 256u);
        if (at_line) {
            uint32_t q = p;
            uint32_t cp = 0;
            q = utf8_next_off(ui, q, &cp);
            if (cp == 0x7B2C) {
                bool got_num = false;
                while (q < len) {
                    uint32_t n = utf8_next_off(ui, q, &cp);
                    if (cp == '\n' || cp == '\r') {
                        break;
                    }
                    if (is_cjk_digit(cp)) {
                        got_num = true;
                        q = n;
                        continue;
                    }
                    if (got_num && is_chapter_unit(cp)) {
                        count++;
                    }
                    break;
                }
            }
        }
        uint32_t cp = 0;
        uint32_t n = utf8_next_off(ui, p, &cp);
        at_line = (cp == '\n');
        p = n;
    }
    if (count == 0) {
        return;
    }
    if (alloc_chapters(ui, count) != ESP_OK) {
        return;
    }
    p = 0;
    at_line = true;
    size_t idx = 0;
    scan_step = 0;
    while (p < len && idx < ui->chapter_count) {
        long_scan_yield(++scan_step);
        if (ui->text_streaming && (scan_step & 4095u) == 0) {
            shelf_stream_index_progress(ui, len / 2 + p / 2, len);
        }
        (void)text_win_ensure(ui, p, p + 512u);
        if (at_line) {
            uint32_t q = p;
            uint32_t cp = 0;
            q = utf8_next_off(ui, q, &cp);
            if (cp == 0x7B2C) {
                bool got_num = false;
                uint32_t unit = 0;
                while (q < len) {
                    uint32_t n = utf8_next_off(ui, q, &cp);
                    if (cp == '\n' || cp == '\r') {
                        break;
                    }
                    if (is_cjk_digit(cp)) {
                        got_num = true;
                        q = n;
                        continue;
                    }
                    if (got_num && is_chapter_unit(cp)) {
                        unit = n;
                    }
                    break;
                }
                if (unit) {
                    ui->chapters[idx].text_pos = p;
                    uint32_t line_end = unit;
                    while (line_end < len) {
                        uint32_t c2 = 0;
                        uint32_t nn = utf8_next_off(ui, line_end, &c2);
                        if (c2 == '\n' || c2 == '\r') {
                            break;
                        }
                        line_end = nn;
                    }
                    size_t tlen = (size_t)(line_end - p);
                    if (tlen >= sizeof(ui->chapters[idx].title)) {
                        tlen = sizeof(ui->chapters[idx].title) - 1;
                    }
                    const char *src = text_at(ui, p);
                    if (src) {
                        while (tlen > 0 &&
                               (src[tlen - 1] == ' ' || src[tlen - 1] == '\t' ||
                                (uint8_t)src[tlen - 1] == 0xA0)) {
                            tlen--;
                        }
                        memcpy(ui->chapters[idx].title, src, tlen);
                    }
                    ui->chapters[idx].title[tlen] = '\0';
                    idx++;
                }
            }
        }
        uint32_t cp = 0;
        uint32_t n = utf8_next_off(ui, p, &cp);
        at_line = (cp == '\n');
        p = n;
    }
    ui->chapter_count = idx;
    ESP_LOGI(TAG, "heuristic TOC chapters=%u", (unsigned)ui->chapter_count);
}

static void load_chapters(ui_state_t *ui, FILE *f, const ebk_info_t *info)
{
    free_chapters(ui);
    bool use_ebk = false;
    if (info->chapter_cnt >= 2) {
        if (load_toc_from_ebk(ui, f, info) == ESP_OK) {
            use_ebk = true;
        }
    } else if (info->chapter_cnt == 1) {
        /* Single stub chapter (title @ 0) is common from minimal packer — prefer heuristic. */
        if (load_toc_from_ebk(ui, f, info) == ESP_OK && ui->chapter_count == 1 &&
            ui->chapters[0].text_pos == 0) {
            free_chapters(ui);
        } else if (ui->chapter_count >= 1) {
            use_ebk = true;
        }
    }
    if (!use_ebk) {
        build_toc_heuristic(ui);
    }
    ESP_LOGI(TAG, "TOC source=%s count=%u", use_ebk ? "ebk" : "heuristic",
             (unsigned)ui->chapter_count);
}

/* ---- Per-book TOC + page index cache ({id}.pages) --------------------------
 * Opening a long book re-scans the text for chapters and re-wraps every page
 * (~2.6 s for 红楼梦). Both depend only on the text, the layout settings and
 * the firmware (font / wrap rules), so keep them next to the book and reuse. */
#define PAGE_CACHE_MAGIC 0x31434750u /* "PGC1" */

typedef struct {
    uint32_t magic;
    uint32_t text_len;
    uint32_t fw_key;      /* firmware build: font / wrapping rules */
    uint32_t layout_key;  /* font scale, spacing, lines, width */
    uint32_t chapter_count;
    uint32_t page_count;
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

static int read_lines(const ui_state_t *ui);

static uint32_t cache_layout_key(const ui_state_t *ui)
{
    /* Last entry: layout rules version (2 = reflow of hard-wrapped lines, 3 = last line without bottom spacing). */
    int32_t v[6] = {ui->font_scale, ui->line_extra, read_lines(ui), GFX_W, READ_MARGIN_X, 3};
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

static void cache_save(const ui_state_t *ui)
{
    char path[176];
    if (!ui->reading_id[0] || !book_has_body(ui) || !cache_path(ui->reading_id, path, sizeof(path))) {
        return;
    }
    page_cache_hdr_t h = {
        .magic = PAGE_CACHE_MAGIC,
        .text_len = (uint32_t)ui->text_len,
        .fw_key = cache_fw_key(),
        .layout_key = cache_layout_key(ui),
        .chapter_count = (uint32_t)ui->chapter_count,
        .page_count = (uint32_t)ui->page_count,
    };
    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1;
    if (ok && h.chapter_count) {
        ok = fwrite(ui->chapters, sizeof(ui_chapter_t), h.chapter_count, f) == h.chapter_count;
    }
    if (ok && h.page_count) {
        ok = fwrite(ui->page_starts, sizeof(uint32_t), h.page_count, f) == h.page_count;
    }
    fclose(f);
    if (!ok) {
        unlink(path);
        ESP_LOGW(TAG, "page cache write failed");
    }
}

static bool page_index_reserve(ui_state_t *ui, size_t need);
static void free_page_index(ui_state_t *ui);

/* Load what is still valid: TOC needs the same text + firmware; pages also the layout. */
static void cache_load(ui_state_t *ui, const char *id, bool *toc_ok, bool *pages_ok)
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
        h.text_len != ui->text_len || h.fw_key != cache_fw_key() ||
        h.chapter_count > UI_CHAPTERS_MAX || h.page_count > ui->text_len + 1) {
        fclose(f);
        return;
    }
    if (alloc_chapters(ui, h.chapter_count) == ESP_OK &&
        (h.chapter_count == 0 ||
         fread(ui->chapters, sizeof(ui_chapter_t), h.chapter_count, f) == h.chapter_count)) {
        ui->chapter_count = h.chapter_count;
        *toc_ok = true;
    } else {
        free_chapters(ui);
        fclose(f);
        return;
    }
    if (h.layout_key == cache_layout_key(ui) && h.page_count > 0) {
        free_page_index(ui);
        if (page_index_reserve(ui, h.page_count) &&
            fread(ui->page_starts, sizeof(uint32_t), h.page_count, f) == h.page_count) {
            ui->page_count = h.page_count;
            *pages_ok = true;
        } else {
            free_page_index(ui);
        }
    }
    fclose(f);
}

static void free_page_index(ui_state_t *ui)
{
    free(ui->page_starts);
    ui->page_starts = NULL;
    ui->page_cap = 0;
    ui->page_count = 0;
    ui->page_index = 0;
}

/* Ensure room for at least `need` entries; PSRAM first, internal RAM fallback. */
static bool page_index_reserve(ui_state_t *ui, size_t need)
{
    if (need <= ui->page_cap) {
        return true;
    }
    size_t cap = ui->page_cap ? ui->page_cap : 256;
    while (cap < need) {
        cap *= 2;
    }
    uint32_t *n = heap_caps_realloc(ui->page_starts, cap * sizeof(uint32_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!n) {
        n = realloc(ui->page_starts, cap * sizeof(uint32_t));
    }
    if (!n) {
        ESP_LOGE(TAG, "page index alloc failed (%u pages)", (unsigned)cap);
        return false;
    }
    ui->page_starts = n;
    ui->page_cap = cap;
    return true;
}

/* Wrap one page starting at p; returns the offset after it (never past limit). */
static uint32_t paginate_one(ui_state_t *ui, uint32_t p, uint32_t limit)
{
    int max_w = GFX_W - 2 * READ_MARGIN_X;
    int lines = read_lines(ui);
    int scale = ui->font_scale;
    (void)text_win_ensure(ui, p, p + 512u);
    for (int line = 0; line < lines && p < limit; line++) {
        int x = 0;
        bool first = true;
        while (p < limit) {
            uint32_t cp = 0;
            uint32_t prev = p;
            uint32_t next = utf8_next_off(ui, p, &cp);
            if (next == prev) {
                ESP_LOGW(TAG, "page index: byte stall at %u", (unsigned)p);
                p++;
                break;
            }
            if (cp == '\n') {
                uint32_t cont = soft_break_off(ui, p);
                if (cont != TB_NO_BREAK && cont <= limit) {
                    p = cont;
                    continue;
                }
                p = next;
                break;
            }
            if (cp == '\r') {
                p = next;
                continue;
            }
            int adv = font_glyph_advance(cp, scale);
            if (!first && x + adv > max_w && !(x <= max_w && is_hanging_punct(cp))) {
                break;
            }
            x += adv;
            first = false;
            p = next;
        }
    }
    return p > limit ? limit : p;
}

/* Whole-book index; only for in-RAM bodies (streaming books paginate lazily). */
static void build_page_index(ui_state_t *ui)
{
    ui->page_count = 0;
    if (!book_has_body(ui)) {
        return;
    }
    uint32_t len = (uint32_t)ui->text_len;
    uint32_t p = 0;
    int64_t t0 = esp_timer_get_time();
    line_cache_reset();

    (void)page_index_reserve(ui, ui->text_len / 512 + 16);

    while (p < len) {
        uint32_t page_start = p;
        long_scan_yield((uint32_t)ui->page_count);
        if (!page_index_reserve(ui, ui->page_count + 1)) {
            break;
        }
        ui->page_starts[ui->page_count++] = p;
        p = paginate_one(ui, p, len);
        if (p >= len) {
            break;
        }
        if (p == page_start || ui->page_starts[ui->page_count - 1] == p) {
            p++;
        }
        if ((ui->page_count & 1023u) == 0 && ui->page_count > 0) {
            ESP_LOGI(TAG, "page index: … %u pages so far", (unsigned)ui->page_count);
        }
    }
    ESP_LOGI(TAG, "page index: %u pages, %u bytes, %s, %lld ms", (unsigned)ui->page_count,
             (unsigned)ui->text_len, ui->text_streaming ? "stream" : "ram",
             (long long)((esp_timer_get_time() - t0) / 1000));
}

/* Last page whose start is <= off (binary search; page_starts is ascending). */
static size_t page_index_for_offset(const ui_state_t *ui, uint32_t off)
{
    if (ui->page_count == 0) {
        return 0;
    }
    size_t lo = 0, hi = ui->page_count; /* answer in [lo, hi) */
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (ui->page_starts[mid] <= off) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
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
#define LZ_CACHE_MAGIC    0x314C4750u /* "PGL1" */
#define LZ_IDLE_MS        1500        /* no indexing this soon after a key */
#define LZ_SLICE_US       30000       /* indexer budget per ui_tick */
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
static int64_t s_last_key_ms;

static bool lz_active(const ui_state_t *ui)
{
    return ui->text_streaming && s_lz.sec_count > 0;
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
static bool lz_setup(ui_state_t *ui)
{
    lz_reset();
    uint32_t len = (uint32_t)ui->text_len;
    size_t n = ui->chapter_count + 1;
    s_lz.anchors = lz_alloc(n * sizeof(uint32_t));
    s_lz.sec_base = lz_alloc((n + 1) * sizeof(uint32_t));
    if (!s_lz.anchors || !s_lz.sec_base) {
        lz_reset();
        return false;
    }
    s_lz.anchors[0] = 0;
    size_t m = 1;
    for (size_t i = 0; i < ui->chapter_count; i++) {
        if (ui->chapters[i].text_pos < len) {
            s_lz.anchors[m++] = ui->chapters[i].text_pos;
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

static uint32_t lz_anchor_end(const ui_state_t *ui, size_t a)
{
    return (a + 1 < s_lz.n_anchor) ? s_lz.anchors[a + 1] : (uint32_t)ui->text_len;
}

/* Start of section s: its chapter start, or the first line start at or after
 * each LZ_SEC_BYTES step (a UTF-8 boundary there if no newline is near). */
static uint32_t lz_sec_start(ui_state_t *ui, uint32_t s)
{
    size_t a = ub_u32(s_lz.sec_base, s_lz.n_anchor, s);
    uint32_t k = s - s_lz.sec_base[a];
    uint32_t x = s_lz.anchors[a];
    if (k == 0) {
        return x;
    }
    x += k * LZ_SEC_BYTES;
    uint32_t end = lz_anchor_end(ui, a);
    uint32_t stop = x + REFLOW_LINE_MAX < end ? x + REFLOW_LINE_MAX : end;
    (void)text_win_ensure(ui, x > 4 ? x - 4 : 0, stop);
    for (uint32_t q = x; q < stop; q++) {
        const char *c = text_at(ui, q);
        if (c && *c == '\n') {
            if (q + 1 < end) {
                return q + 1;
            }
            break;
        }
    }
    for (int i = 0; i < 3 && x > s_lz.anchors[a]; i++) {
        const uint8_t *c = (const uint8_t *)text_at(ui, x);
        if (!c || (*c & 0xC0) != 0x80) {
            break;
        }
        x--;
    }
    return x;
}

static uint32_t lz_sec_end(ui_state_t *ui, uint32_t s)
{
    return s + 1 < s_lz.sec_count ? lz_sec_start(ui, s + 1) : (uint32_t)ui->text_len;
}

static uint32_t lz_sec_of_off(ui_state_t *ui, uint32_t off)
{
    size_t a = ub_u32(s_lz.anchors, s_lz.n_anchor, off);
    uint32_t subs = s_lz.sec_base[a + 1] - s_lz.sec_base[a];
    uint32_t k = (off - s_lz.anchors[a]) / LZ_SEC_BYTES;
    if (k >= subs) {
        k = subs - 1;
    }
    while (k > 0 && off < lz_sec_start(ui, s_lz.sec_base[a] + k)) {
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
static bool lz_load_sec(ui_state_t *ui, uint32_t s)
{
    if (s == s_lz.cur_sec && s_lz.n_pages) {
        return true;
    }
    int64_t t0 = esp_timer_get_time();
    uint32_t lo = lz_sec_start(ui, s);
    uint32_t hi = lz_sec_end(ui, s);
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
        uint32_t q = paginate_one(ui, p, hi);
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
static void lz_seek(ui_state_t *ui, uint32_t off)
{
    if (off >= ui->text_len) {
        off = ui->text_len ? (uint32_t)ui->text_len - 1 : 0;
    }
    if (!lz_load_sec(ui, lz_sec_of_off(ui, off))) {
        ui->text_offset = off;
        return;
    }
    s_lz.pg = ub_u32(s_lz.pages, s_lz.n_pages, off);
    ui->text_offset = s_lz.pages[s_lz.pg];
}

static bool lz_turn(ui_state_t *ui, int delta)
{
    if (s_lz.n_pages == 0) {
        return false;
    }
    if (delta > 0) {
        if (s_lz.pg + 1 < s_lz.n_pages) {
            s_lz.pg++;
        } else if (s_lz.cur_sec + 1 < s_lz.sec_count && lz_load_sec(ui, s_lz.cur_sec + 1)) {
            s_lz.pg = 0;
        } else {
            return false;
        }
    } else {
        if (s_lz.pg > 0) {
            s_lz.pg--;
        } else if (s_lz.cur_sec > 0 && lz_load_sec(ui, s_lz.cur_sec - 1)) {
            s_lz.pg = s_lz.n_pages - 1;
        } else {
            return false;
        }
    }
    ui->text_offset = s_lz.pages[s_lz.pg];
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

static void lz_cache_save(ui_state_t *ui)
{
    char path[176];
    if (!lz_active(ui) || !s_lz.dirty || !ui->reading_id[0] ||
        !cache_path(ui->reading_id, path, sizeof(path))) {
        return;
    }
    int64_t t0 = esp_timer_get_time();
    lz_cache_hdr_t h = {
        .magic = LZ_CACHE_MAGIC,
        .text_len = (uint32_t)ui->text_len,
        .fw_key = cache_fw_key(),
        .layout_key = cache_layout_key(ui),
        .sec_bytes = LZ_SEC_BYTES,
        .chapter_count = (uint32_t)ui->chapter_count,
        .sec_count = s_lz.sec_count,
        .idx_sec = s_lz.idx_sec,
    };
    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1;
    if (ok && h.chapter_count) {
        ok = fwrite(ui->chapters, sizeof(ui_chapter_t), h.chapter_count, f) == h.chapter_count;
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
static void lz_cache_load(ui_state_t *ui, const char *id, bool *toc_ok)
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
        h.text_len != ui->text_len || h.fw_key != cache_fw_key() ||
        h.chapter_count > UI_CHAPTERS_MAX) {
        fclose(f);
        return;
    }
    if (alloc_chapters(ui, h.chapter_count) != ESP_OK ||
        (h.chapter_count &&
         fread(ui->chapters, sizeof(ui_chapter_t), h.chapter_count, f) != h.chapter_count)) {
        free_chapters(ui);
        fclose(f);
        return;
    }
    ui->chapter_count = h.chapter_count;
    *toc_ok = true;
    if (lz_setup(ui) && h.layout_key == cache_layout_key(ui) && h.sec_bytes == LZ_SEC_BYTES &&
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

static void lz_swap_win(ui_state_t *ui)
{
    uint8_t *b = ui->text_win;
    uint32_t base = ui->text_win_base;
    size_t len = ui->text_win_len;
    ui->text_win = s_lz.win2;
    ui->text_win_base = s_lz.win2_base;
    ui->text_win_len = s_lz.win2_len;
    s_lz.win2 = b;
    s_lz.win2_base = base;
    s_lz.win2_len = len;
}

/* Count pages for up to LZ_SLICE_US. Returns true when the index completed now. */
static bool lz_index_slice(ui_state_t *ui)
{
    if (!s_lz.win2) {
        s_lz.win2 = heap_caps_malloc(UI_TEXT_WIN_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_lz.win2) {
            return false;
        }
        s_lz.win2_len = 0;
    }
    lz_swap_win(ui);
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
            s_lz.idx_p = lz_sec_start(ui, s_lz.idx_sec);
            s_lz.idx_hi = lz_sec_end(ui, s_lz.idx_sec);
            s_lz.idx_n = 0;
            s_lz.idx_busy = true;
        }
        uint32_t p = s_lz.idx_p;
        uint32_t q = paginate_one(ui, p, s_lz.idx_hi);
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
    lz_swap_win(ui);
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

/** Write progress now if it differs from what is on storage (leave book / blank / sleep). */
static void persist_progress(ui_state_t *ui)
{
    if (!ui->reading_id[0] || !book_has_body(ui)) {
        return;
    }
    lz_cache_save(ui);
    if (ui->progress_saved_valid && ui->progress_saved_offset == ui->text_offset) {
        ui->progress_unsaved_turns = 0;
        return;
    }
    esp_err_t err = storage_save_progress(ui->reading_id, (uint32_t)ui->text_offset);
    if (err != ESP_OK) {
        /* Keep dirty; retry after another idle period (or on exit), not every tick. */
        ESP_LOGW(TAG, "save progress: %s", esp_err_to_name(err));
        ui->progress_dirty_ms = now_ms();
        return;
    }
    ui->progress_saved_offset = ui->text_offset;
    ui->progress_saved_valid = true;
    ui->progress_unsaved_turns = 0;
}

static bool progress_dirty(const ui_state_t *ui)
{
    return ui->reading_id[0] && book_has_body(ui) &&
           (!ui->progress_saved_valid || ui->progress_saved_offset != ui->text_offset);
}

/** Page turn: record in RAM, write only every UI_PROGRESS_SAVE_EVERY turns. */
static void note_progress_turn(ui_state_t *ui)
{
    if (!progress_dirty(ui)) {
        ui->progress_unsaved_turns = 0;
        return;
    }
    ui->progress_dirty_ms = now_ms();
    if (++ui->progress_unsaved_turns >= UI_PROGRESS_SAVE_EVERY) {
        persist_progress(ui);
    }
}

void ui_flush_progress(ui_state_t *ui)
{
    if (ui) {
        persist_progress(ui);
    }
}

static void persist_bookmarks(ui_state_t *ui)
{
    if (ui->reading_id[0]) {
        (void)storage_save_bookmarks(ui->reading_id, ui->bookmarks, ui->bookmark_count);
    }
}

static void persist_settings(ui_state_t *ui)
{
    storage_read_settings_t s = {
        .font_scale = (uint8_t)ui->font_scale,
        .line_extra = (uint8_t)ui->line_extra,
    };
    (void)storage_save_read_settings(&s);
}

/* Position on the page holding off. */
static void goto_offset(ui_state_t *ui, uint32_t off)
{
    if (off > ui->text_len) {
        off = (uint32_t)ui->text_len;
    }
    if (lz_active(ui)) {
        lz_seek(ui, off);
        return;
    }
    ui->page_index = page_index_for_offset(ui, off);
    if (ui->page_count) {
        ui->text_offset = ui->page_starts[ui->page_index];
    } else {
        ui->text_offset = off;
    }
}

static void rebuild_pages_keep_offset(ui_state_t *ui)
{
    uint32_t off = (uint32_t)ui->text_offset;
    if (lz_active(ui)) {
        memset(s_lz.sec_pages, 0, s_lz.sec_count * sizeof(uint16_t));
        s_lz.idx_sec = 0;
        s_lz.idx_busy = false;
        s_lz.total = 0;
        s_lz.cur_sec = UINT32_MAX;
        s_lz.n_pages = 0;
        s_lz.dirty = true;
        lz_seek(ui, off);
        return;
    }
    build_page_index(ui);
    cache_save(ui);
    ui->page_index = page_index_for_offset(ui, off);
    if (ui->page_count) {
        ui->text_offset = ui->page_starts[ui->page_index];
    }
}

/* ---- Renderers ---- */

static void render_bookshelf(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);

    font_style_t title_st, meta_st, item_st, prog_st;
    font_style_default(&title_st);
    title_st.scale = ui_font(UI_PX_TITLE, 2);
    font_style_default(&meta_st);
    meta_st.scale = ui_font(UI_PX_META, 2);
    font_style_default(&item_st);
    item_st.scale = ui_font(UI_PX_ITEM, 2);
    font_style_default(&prog_st);
    prog_st.scale = ui_font(UI_PX_META, 2);

    int title_y = (UI_HEADER_H - font_cell_px(title_st.scale)) / 2;
    font_draw_text(g, UI_MARGIN_X, title_y, "书架", &title_st, 0);
    char count_buf[32];
    snprintf(count_buf, sizeof(count_buf), "共 %u 本", (unsigned)ui->book_count);
    int meta_y = title_y + font_cell_px(title_st.scale) - font_cell_px(meta_st.scale);
    int count_right = draw_battery_status(g, GFX_W - UI_MARGIN_X, meta_y, &meta_st);
    if (count_right < GFX_W - UI_MARGIN_X) {
        count_right -= font_cell_px(meta_st.scale) / 2;
    }
    font_draw_text_right(g, count_right, meta_y, count_buf, &meta_st);
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 2, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);

    int start = ui->page * UI_ROWS;
    int n = rows_on_page(ui, ui->page);
    for (int i = 0; i < n; i++) {
        int row_index = start + i;
        int y = UI_HEADER_H + i * UI_ROW_H;
        bool selected = (row_index == ui->cursor);

        if (selected) {
            gfx_fill_rect(g, 0, y, GFX_W, UI_ROW_H, EPD_COLOR_BLACK);
            item_st.fg = EPD_COLOR_WHITE;
            item_st.bg = EPD_COLOR_BLACK;
            item_st.opaque = false;
            prog_st.fg = EPD_COLOR_WHITE;
        } else {
            item_st.fg = EPD_COLOR_BLACK;
            prog_st.fg = EPD_COLOR_BLACK;
            gfx_draw_hline(g, UI_MARGIN_X, y + UI_ROW_H - 1, GFX_W - 2 * UI_MARGIN_X,
                           EPD_COLOR_BLACK);
        }

        int text_y = y + (UI_ROW_H - font_cell_px(item_st.scale)) / 2;
        int prog_y = y + (UI_ROW_H - font_cell_px(prog_st.scale)) / 2;
        if (row_index == 0) {
            /* Solid black (white when row inverted); never yellow — too faint. */
            uint8_t ic = selected ? EPD_COLOR_WHITE : EPD_COLOR_BLACK;
            draw_wifi_icon(g, UI_MARGIN_X, y + 16, ic);
            font_draw_text(g, UI_MARGIN_X + 48, text_y, "传书", &item_st, GFX_W - UI_MARGIN_X);
        } else {
            const storage_book_info_t *b = shelf_book(ui, (size_t)(row_index - 1));
            if (!b) {
                continue;
            }
            font_draw_text(g, UI_MARGIN_X, text_y, b->title[0] ? b->title : b->id, &item_st,
                           GFX_W - UI_MARGIN_X - 110);
            char prog[16];
            if (b->progress_pct == 0) {
                snprintf(prog, sizeof(prog), "未读");
            } else {
                snprintf(prog, sizeof(prog), "%u%%", (unsigned)b->progress_pct);
            }
            font_draw_text_right(g, GFX_W - UI_MARGIN_X, prog_y, prog, &prog_st);
        }
    }

    char foot[24];
    int pages = bookshelf_page_count(ui);
    snprintf(foot, sizeof(foot), "%d / %d", ui->page + 1, pages);
    font_style_t foot_st;
    font_style_default(&foot_st);
    foot_st.scale = ui_font(UI_PX_SMALL, 1);
    int fw = font_text_width(foot, foot_st.scale);
    font_draw_text(g, (GFX_W - fw) / 2,
                   GFX_H - UI_FOOTER_H + (UI_FOOTER_H - font_cell_px(foot_st.scale)) / 2, foot,
                   &foot_st, 0);

    font_style_t hint_st;
    font_style_default(&hint_st);
    hint_st.scale = ui_font(UI_PX_SMALL, 1);
    hint_st.fg = EPD_COLOR_BLACK;
    int hy = GFX_H - UI_FOOTER_H - font_cell_px(hint_st.scale) - 4;
    if (s_shelf_loading_hint[0]) {
        font_draw_text(g, UI_MARGIN_X, hy, s_shelf_loading_hint, &hint_st, GFX_W - 2 * UI_MARGIN_X);
        hy -= font_cell_px(hint_st.scale) + 4;
    }
    if (s_shelf_open_err[0] && now_ms() < s_shelf_open_err_until_ms) {
        font_draw_text(g, UI_MARGIN_X, hy, s_shelf_open_err, &hint_st, GFX_W - 2 * UI_MARGIN_X);
    } else if (s_shelf_open_err[0]) {
        shelf_open_err_clear();
    }
}

/*
 * Reading pages must be white paper + black ink.
 * Keep 2bpp codes as-is: white=EPD_COLOR_WHITE(0x01), black=EPD_COLOR_BLACK(0x00).
 * Do not swap codes in packing to "fix" polarity.
 */
static void reading_style_bw(font_style_t *st, int scale)
{
    font_style_default(st);
    st->fg = EPD_COLOR_BLACK;
    st->bg = EPD_COLOR_WHITE;
    st->opaque = true; /* paint white cell then black ink */
    st->scale = scale < 1 ? 1 : scale;
}

static void render_reading_body(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    font_style_t body;
    reading_style_bw(&body, ui->font_scale);

    bool lazy = lz_active(ui);
    if (!book_has_body(ui) || (lazy ? s_lz.n_pages == 0 : ui->page_count == 0)) {
        font_draw_text(g, READ_MARGIN_X, READ_TOP, "(空)", &body, 0);
        return;
    }
    uint32_t p, page_end;
    if (lazy) {
        lz_page_range(&p, &page_end);
    } else {
        if (ui->page_index >= ui->page_count) {
            ui->page_index = ui->page_count - 1;
        }
        p = ui->page_starts[ui->page_index];
        page_end = (ui->page_index + 1 < ui->page_count) ? ui->page_starts[ui->page_index + 1]
                                                         : (uint32_t)ui->text_len;
    }
    uint32_t page_start = p;
    (void)text_win_ensure(ui, p, page_end);
    int max_w = GFX_W - 2 * READ_MARGIN_X;
    int y = READ_TOP;
    int lh = read_line_h(ui);
    int lines = read_lines(ui);
    for (int line = 0; line < lines && p < page_end; line++) {
        int x = READ_MARGIN_X;
        while (p < page_end) {
            uint32_t cp = 0;
            uint32_t next = utf8_next_off(ui, p, &cp);
            if (cp == '\n') {
                uint32_t cont = soft_break_off(ui, p);
                if (cont != TB_NO_BREAK && cont <= page_end) {
                    p = cont;
                    continue;
                }
                p = next;
                break;
            }
            if (cp == '\r') {
                p = next;
                continue;
            }
            int adv = font_glyph_advance(cp, body.scale);
            if (x > READ_MARGIN_X && x + adv > READ_MARGIN_X + max_w &&
                !(x <= READ_MARGIN_X + max_w && is_hanging_punct(cp))) {
                break;
            }
            char tmp[5] = {0};
            if (cp < 0x80) {
                tmp[0] = (char)cp;
            } else if (cp < 0x800) {
                tmp[0] = (char)(0xC0 | (cp >> 6));
                tmp[1] = (char)(0x80 | (cp & 0x3F));
            } else {
                tmp[0] = (char)(0xE0 | (cp >> 12));
                tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                tmp[2] = (char)(0x80 | (cp & 0x3F));
            }
            font_draw_text(g, x, y, tmp, &body, 0);
            x += adv;
            p = next;
        }
        y += lh;
    }
    ui->text_offset = page_start;
}

/* "X%", or "0.X%" below 1% once reading has started: a 15 MB book stays under 1% for
 * hundreds of pages and must not read as 0%. */
static void format_read_pct(char *buf, size_t len, size_t off, size_t text_len)
{
    if (!text_len) {
        snprintf(buf, len, "0%%");
        return;
    }
    uint64_t pct = (uint64_t)off * 100ULL / text_len;
    if (pct == 0 && off > 0) {
        uint64_t tenths = (uint64_t)off * 1000ULL / text_len;
        snprintf(buf, len, "0.%u%%", (unsigned)(tenths ? tenths : 1));
        return;
    }
    snprintf(buf, len, "%u%%", (unsigned)(pct > 100 ? 100 : pct));
}

/* Footer page label for a streaming book: "N / M" once counted, else chapter + %. */
static void lz_footer_label(ui_state_t *ui, char *buf, size_t len)
{
    uint32_t n = lz_page_number();
    if (n) {
        snprintf(buf, len, "%u / %u", (unsigned)n, (unsigned)s_lz.total);
        return;
    }
    char pct[12];
    format_read_pct(pct, sizeof(pct), ui->text_offset, ui->text_len);
    if (ui->chapter_count == 0) {
        snprintf(buf, len, "%s", pct);
        return;
    }
    size_t lo = 0, hi = ui->chapter_count;
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (ui->chapters[mid].text_pos <= ui->text_offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    snprintf(buf, len, "%u/%u章 %s", (unsigned)(lo + 1), (unsigned)ui->chapter_count, pct);
}

static void render_reading_footer(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_draw_hline(g, UI_MARGIN_X, GFX_H - UI_FOOTER_H, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, GFX_H - UI_FOOTER_H + 1, GFX_W - 2 * UI_MARGIN_X,
                   EPD_COLOR_BLACK);
    font_style_t foot;
    /* Native 24 px when its font file is there, else the built-in 16 px. */
    int fpx = font_ext_available(READ_FOOTER_PX) ? READ_FOOTER_PX : 1;
    reading_style_bw(&foot, fpx);
    int fy = GFX_H - UI_FOOTER_H + (UI_FOOTER_H - font_cell_px(fpx)) / 2 + 1;
    char pg[32];
    if (lz_active(ui)) {
        lz_footer_label(ui, pg, sizeof(pg));
        ESP_LOGI(TAG, "lazy page: off %u section %u page %u/%u footer \"%s\"",
                 (unsigned)ui->text_offset, (unsigned)s_lz.cur_sec, (unsigned)s_lz.pg + 1,
                 (unsigned)s_lz.n_pages, pg);
    } else {
        snprintf(pg, sizeof(pg), "%u / %u", (unsigned)(ui->page_index + 1),
                 (unsigned)(ui->page_count ? ui->page_count : 1));
    }
    font_draw_text_right(g, GFX_W - UI_MARGIN_X, fy, pg, &foot);
    /* Battery left of the page number; drawn with every page, so it updates
     * as you turn pages and costs no refresh of its own. */
    int gap = font_cell_px(fpx);
    int bat_left = draw_battery_status(g, GFX_W - UI_MARGIN_X - font_text_width(pg, fpx) - gap,
                                       fy, &foot);
    int title_max = GFX_W * 3 / 5;
    if (bat_left - gap / 2 < title_max) {
        title_max = bat_left - gap / 2;
    }
    font_draw_text(g, UI_MARGIN_X, fy,
                   ui->reading_title[0] ? ui->reading_title : ui->reading_id, &foot,
                   title_max);
}

static void render_reading(ui_state_t *ui)
{
    /* Full white paper field before black glyphs (not dark / inverted). */
    gfx_clear(&ui->gfx, EPD_COLOR_WHITE);
    render_reading_body(ui);
    render_reading_footer(ui);
}

static void draw_menu_row(gfx_t *g, int y, const char *left, const char *right, bool selected)
{
    font_style_t st, rst;
    reading_style_bw(&st, 2);
    reading_style_bw(&rst, 1);
    if (selected) {
        /* Selection only: inverted row (white glyphs on black). */
        gfx_fill_rect(g, 0, y, GFX_W, UI_ROW_H, EPD_COLOR_BLACK);
        st.fg = EPD_COLOR_WHITE;
        st.bg = EPD_COLOR_BLACK;
        rst.fg = EPD_COLOR_WHITE;
        rst.bg = EPD_COLOR_BLACK;
    } else {
        gfx_draw_hline(g, UI_MARGIN_X, y + UI_ROW_H - 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    }
    int text_y = y + (UI_ROW_H - 32) / 2;
    font_draw_text(g, UI_MARGIN_X, text_y, left, &st, GFX_W - UI_MARGIN_X - 100);
    if (right && right[0]) {
        font_draw_text_right(g, GFX_W - UI_MARGIN_X, text_y + 8, right, &rst);
    }
}

static void render_read_menu(ui_state_t *ui)
{
    /* Bottom panel over reading (redraw full for now; flush region covers panel). */
    render_reading(ui);
    gfx_t *g = &ui->gfx;
    int panel_top = GFX_H - UI_FOOTER_H - UI_MENU_ROWS * UI_ROW_H;
    if (panel_top < READ_TOP) {
        panel_top = READ_TOP;
    }
    gfx_fill_rect(g, 0, panel_top, GFX_W, GFX_H - panel_top, EPD_COLOR_WHITE);
    gfx_draw_hline(g, UI_MARGIN_X, panel_top + 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, panel_top + 2, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);

    font_style_t hdr;
    reading_style_bw(&hdr, 1);
    font_draw_text(g, UI_MARGIN_X, panel_top + 8, "阅读菜单", &hdr, 0);

    const char *labels[UI_MENU_ROWS] = {"目录", "书签", "跳转进度", "字号", "行距", "返回阅读"};
    char right[16];
    for (int i = 0; i < UI_MENU_ROWS; i++) {
        int y = panel_top + 28 + i * UI_ROW_H;
        right[0] = '\0';
        if (i == 3) {
            snprintf(right, sizeof(right), "%s", scale_label(ui->font_scale));
        } else if (i == 4) {
            snprintf(right, sizeof(right), "%s", spacing_label(ui->line_extra));
        }
        draw_menu_row(g, y, labels[i], right, ui->menu_cursor == i);
    }
}

static void render_list_screen(ui_state_t *ui, const char *title, int total, int cursor, int page,
                               void (*row_text)(ui_state_t *, int index, char *buf, size_t buflen))
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);
    font_style_t title_st, meta;
    reading_style_bw(&title_st, 2);
    reading_style_bw(&meta, 1);
    font_draw_text(g, UI_MARGIN_X, 20, title, &title_st, 0);
    char cnt[24];
    snprintf(cnt, sizeof(cnt), "%d", total);
    font_draw_text_right(g, GFX_W - UI_MARGIN_X, 28, cnt, &meta);
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 2, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);

    int pages = total <= 0 ? 1 : (total + UI_LIST_ROWS - 1) / UI_LIST_ROWS;
    if (page < 0) {
        page = 0;
    }
    if (page >= pages) {
        page = pages - 1;
    }
    int start = page * UI_LIST_ROWS;
    int n = total - start;
    if (n > UI_LIST_ROWS) {
        n = UI_LIST_ROWS;
    }
    if (n < 0) {
        n = 0;
    }
    for (int i = 0; i < n; i++) {
        int idx = start + i;
        int y = UI_HEADER_H + i * UI_ROW_H;
        char buf[64];
        row_text(ui, idx, buf, sizeof(buf));
        draw_menu_row(g, y, buf, NULL, idx == cursor);
    }

    char foot[24];
    snprintf(foot, sizeof(foot), "%d / %d", page + 1, pages);
    font_style_t foot_st;
    reading_style_bw(&foot_st, 1);
    int fw = font_text_width(foot, foot_st.scale);
    font_draw_text(g, (GFX_W - fw) / 2, GFX_H - UI_FOOTER_H + 12, foot, &foot_st, 0);
}

static void toc_row_text(ui_state_t *ui, int index, char *buf, size_t buflen)
{
    if (index < 0 || (size_t)index >= ui->chapter_count) {
        snprintf(buf, buflen, "-");
        return;
    }
    snprintf(buf, buflen, "%s", ui->chapters[index].title);
}

static void bm_row_text(ui_state_t *ui, int index, char *buf, size_t buflen)
{
    if (index == 0) {
        snprintf(buf, buflen, "添加此处书签");
        return;
    }
    int bi = index - 1;
    if (bi < 0 || (size_t)bi >= ui->bookmark_count) {
        snprintf(buf, buflen, "-");
        return;
    }
    uint32_t off = ui->bookmarks[bi];
    char pct[12];
    format_read_pct(pct, sizeof(pct), off, ui->text_len);
    if (lz_active(ui)) {
        snprintf(buf, buflen, "%s", pct);        return;
    }
    size_t pg = page_index_for_offset(ui, off);
    snprintf(buf, buflen, "页%u · %s", (unsigned)(pg + 1), pct);
}

static void render_toc(ui_state_t *ui)
{
    render_list_screen(ui, "目录", (int)ui->chapter_count, ui->chapter_cursor, ui->chapter_page,
                       toc_row_text);
}

static void render_bookmarks(ui_state_t *ui)
{
    int total = 1 + (int)ui->bookmark_count;
    int page = ui->bookmark_cursor / UI_LIST_ROWS;
    render_list_screen(ui, "书签", total, ui->bookmark_cursor, page, bm_row_text);
}

static void render_jump(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);
    font_style_t t, s;
    reading_style_bw(&t, 2);
    reading_style_bw(&s, 1);
    font_draw_text(g, UI_MARGIN_X, 40, "跳转进度", &t, 0);
    char buf[32];
    snprintf(buf, sizeof(buf), "%d%%", ui->jump_pct);
    font_draw_text(g, UI_MARGIN_X, 160, buf, &t, 0);
    font_draw_text(g, UI_MARGIN_X, 280, "左右调 确认跳", &s, 0);
    font_draw_text(g, UI_MARGIN_X, 320, "长按左返回", &s, 0);
}

static void wifi_qr_escape(const char *in, char *out, size_t out_sz)
{
    size_t o = 0;
    for (size_t i = 0; in && in[i] && o + 2 < out_sz; i++) {
        char c = in[i];
        if (c == '\\' || c == ';' || c == ',' || c == '"' || c == ':') {
            out[o++] = '\\';
        }
        out[o++] = c;
    }
    out[o] = '\0';
}

static const char *transfer_status_label(const ui_state_t *ui)
{
    return (ui && ui->transfer_sta_count > 0) ? "已连接" : "等待连接";
}

/** Yellow status badge; returns painted [x,y,w,h] for partial_fast. */
static void draw_transfer_badge(ui_state_t *ui, int *out_x, int *out_y, int *out_w, int *out_h)
{
    gfx_t *g = &ui->gfx;
    font_style_t badge_st;
    font_style_default(&badge_st);
    badge_st.scale = ui_font(UI_PX_TRANSFER_HINT, 2);
    badge_st.fg = EPD_COLOR_BLACK;
    badge_st.bg = EPD_COLOR_YELLOW;
    badge_st.opaque = true;

    const char *label = transfer_status_label(ui);
    int tw = font_text_width(label, badge_st.scale);
    int th = font_cell_px(badge_st.scale);
    int bw = tw + 2 * XFER_BADGE_PAD_X;
    int bh = th + 2 * XFER_BADGE_PAD_Y;
    int bx = GFX_W - UI_MARGIN_X - bw;
    int by = (UI_HEADER_H - bh) / 2;

    gfx_fill_rect(g, bx, by, bw, bh, EPD_COLOR_YELLOW);
    font_draw_text(g, bx + XFER_BADGE_PAD_X, by + XFER_BADGE_PAD_Y, label, &badge_st, 0);

    if (out_x) {
        *out_x = bx;
    }
    if (out_y) {
        *out_y = by;
    }
    if (out_w) {
        *out_w = bw;
    }
    if (out_h) {
        *out_h = bh;
    }
}

static void draw_transfer_qr_pair(gfx_t *g, const transfer_ap_info_t *ap)
{
    font_style_t cap;
    font_style_default(&cap);
    cap.scale = ui_font(UI_PX_TRANSFER_HINT, 2);

    const int box = XFER_QR_BOX;
    const int gap = XFER_QR_GAP;
    const int pair_w = box * 2 + gap;
    const int left = (GFX_W - pair_w) / 2;
    const int right = left + box + gap;
    const int top = XFER_QR_TOP;

    gfx_draw_dashed_rect(g, left, top, box, box, EPD_COLOR_BLACK, 6, 4);
    gfx_draw_dashed_rect(g, right, top, box, box, EPD_COLOR_BLACK, 6, 4);

    char ssid_e[48];
    char pass_e[40];
    wifi_qr_escape(ap->ssid, ssid_e, sizeof(ssid_e));
    wifi_qr_escape(ap->password, pass_e, sizeof(pass_e));

    char wifi_payload[128];
    snprintf(wifi_payload, sizeof(wifi_payload), "WIFI:S:%s;T:WPA;P:%s;;", ssid_e, pass_e);

    char url[48];
    snprintf(url, sizeof(url), "http://%s/", ap->ip);

    /* Center QR inside dashed box with quiet margin. */
    const int module = XFER_QR_MODULE;
    int wifi_side = gfx_draw_qrcode(g, left + 16, top + 16, module, wifi_payload);
    if (wifi_side < 0) {
        font_draw_text(g, left + 24, top + box / 2 - 8, "[Wi-Fi 二维码]", &cap, left + box - 8);
    }
    int url_side = gfx_draw_qrcode(g, right + 16, top + 16, module, url);
    if (url_side < 0) {
        font_draw_text(g, right + 24, top + box / 2 - 8, "[网址二维码]", &cap, right + box - 8);
    }
    (void)wifi_side;
    (void)url_side;

    /* Captions centred under each box (native 32 px; 16 px × 2 when no /storage/fonts). */
    const int cap_y = top + box + 8;
    static const char *const caps[2] = {"① 扫码连 Wi-Fi", "② 扫码打开网页"};
    const int xs[2] = {left, right};
    for (int i = 0; i < 2; i++) {
        int cw = font_text_width(caps[i], cap.scale);
        font_draw_text(g, xs[i] + (box - cw) / 2, cap_y, caps[i], &cap, 0);
    }
}

static void draw_transfer_details(gfx_t *g, const transfer_ap_info_t *ap)
{
    font_style_t lab, val;
    font_style_default(&lab);
    lab.scale = ui_font(UI_PX_TRANSFER_LABEL, 2);
    font_style_default(&val);
    val.scale = ui_font(UI_PX_TRANSFER_DETAIL, 3);

    const int label_x = UI_MARGIN_X;
    const int value_x = UI_MARGIN_X + font_text_width("Wi-Fi", lab.scale) + 24;
    int y = XFER_DETAIL_TOP;
    const int row = font_cell_px(val.scale) + 10;

    font_draw_text(g, label_x, y, "Wi-Fi", &lab, 0);
    font_draw_text(g, value_x, y, ap->ssid, &val, 0);
    y += row;
    font_draw_text(g, label_x, y, "密码", &lab, 0);
    font_draw_text(g, value_x, y, ap->password, &val, 0);
    y += row;
    font_draw_text(g, label_x, y, "网址", &lab, 0);
    char url[48];
    snprintf(url, sizeof(url), "http://%s/", ap->ip);
    font_draw_text(g, value_x, y, url, &val, 0);

    font_style_t tip;
    font_style_default(&tip);
    tip.scale = ui_font(UI_PX_TRANSFER_HINT, 2);
    /* Two lines: one does not fit across the screen at built-in 16 px × 1. */
    int ty = y + row + 16;
    font_draw_text(g, UI_MARGIN_X, ty, "手机提示“此网络无法上网”时，", &tip, GFX_W - UI_MARGIN_X);
    font_draw_text(g, UI_MARGIN_X, ty + font_cell_px(tip.scale) + 8, "请选择保持连接。", &tip,
                   GFX_W - UI_MARGIN_X);
}

static void render_transfer(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);

    font_style_t title_st;
    font_style_default(&title_st);
    title_st.scale = ui_font(UI_PX_TITLE, 2);
    font_draw_text(g, UI_MARGIN_X, (UI_HEADER_H - font_cell_px(title_st.scale)) / 2, "传书",
                   &title_st, 0);
    draw_transfer_badge(ui, NULL, NULL, NULL, NULL);

    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 2, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);

    transfer_ap_info_t ap;
    memset(&ap, 0, sizeof(ap));
    if (transfer_get_ap_info(&ap) != ESP_OK || ap.ssid[0] == '\0') {
        strncpy(ap.ssid, TRANSFER_AP_SSID, sizeof(ap.ssid) - 1);
        strncpy(ap.password, TRANSFER_AP_PASSWORD, sizeof(ap.password) - 1);
        strncpy(ap.ip, TRANSFER_AP_IP, sizeof(ap.ip) - 1);
    }

    draw_transfer_qr_pair(g, &ap);
    draw_transfer_details(g, &ap);

    gfx_draw_hline(g, UI_MARGIN_X, XFER_FOOTER_TOP, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    font_style_t foot;
    font_style_default(&foot);
    foot.scale = ui_font(UI_PX_SMALL, 2);
    int fy = XFER_FOOTER_TOP + (UI_FOOTER_H - font_cell_px(foot.scale)) / 2 + 1;
    font_draw_text(g, UI_MARGIN_X, fy, "按任意键退出", &foot, 0);
    font_draw_text_right(g, GFX_W - UI_MARGIN_X, fy, "5 分钟无操作自动关闭", &foot);
}

/* Packed 2bpp BWRY portrait (552×768) from tools/quantize_bwry.py. */
extern const uint8_t lockscreen_dbg_bin_start[] asm("_binary_lockscreen_dbg_bin_start");
extern const uint8_t lockscreen_dbg_bin_end[] asm("_binary_lockscreen_dbg_bin_end");

_Static_assert(STORAGE_LOCKSCREEN_BYTES == GFX_FRAME_BYTES, "lockscreen.bin is one gfx frame");

static void render_blank(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    int64_t t0 = now_ms();
    esp_err_t err = storage_lockscreen_load(g->buf, GFX_FRAME_BYTES);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "lockscreen: custom %s (%lld ms)", STORAGE_LOCKSCREEN_PATH,
                 (long long)(now_ms() - t0));
        return;
    }
    if (err != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "lockscreen: custom image unusable (%s) — default poster",
                 esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "lockscreen: default poster");
    }
    size_t len = (size_t)(lockscreen_dbg_bin_end - lockscreen_dbg_bin_start);
    if (gfx_blit_frame(g, lockscreen_dbg_bin_start, len) != ESP_OK) {
        ESP_LOGW(TAG, "lockscreen blit failed (len=%u expect=%u)", (unsigned)len,
                 (unsigned)GFX_FRAME_BYTES);
        gfx_clear(g, EPD_COLOR_BLACK);
    }
}

/* Shown before a low-battery deep sleep; stays on the e-ink while asleep. */
static void render_low_battery(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);

    const int bw = 200, bh = 100, t = 8;
    int bx = (GFX_W - bw) / 2 - 6, by = GFX_H / 2 - 170;
    gfx_fill_rect(g, bx, by, bw, bh, EPD_COLOR_BLACK);
    gfx_fill_rect(g, bx + t, by + t, bw - 2 * t, bh - 2 * t, EPD_COLOR_WHITE);
    gfx_fill_rect(g, bx + bw, by + bh / 2 - 22, 12, 44, EPD_COLOR_BLACK);
    gfx_fill_rect(g, bx + t + 6, by + t + 6, 18, bh - 2 * t - 12, EPD_COLOR_BLACK);

    font_style_t title, body, small;
    font_style_default(&title);
    title.scale = ui_font(UI_PX_TITLE, 3);
    font_style_default(&body);
    body.scale = ui_font(UI_PX_META, 2);
    font_style_default(&small);
    small.scale = ui_font(UI_PX_SMALL, 1);

    int y = by + bh + 48;
    const char *l1 = "电量低";
    font_draw_text(g, (GFX_W - font_text_width(l1, title.scale)) / 2, y, l1, &title, 0);
    y += font_cell_px(title.scale) + 28;
    const char *l2 = "请充电后按电源键继续";
    font_draw_text(g, (GFX_W - font_text_width(l2, body.scale)) / 2, y, l2, &body, 0);
    y += font_cell_px(body.scale) + 20;
    const char *l3 = ui->reading_id[0] ? "阅读进度已保存" : "";
    if (l3[0]) {
        font_draw_text(g, (GFX_W - font_text_width(l3, small.scale)) / 2, y, l3, &small, 0);
    }
}

static bool s_low_battery_screen; /* render_current draws the low-battery screen */

static void render_current(ui_state_t *ui)
{
    if (s_low_battery_screen) {
        render_low_battery(ui);
        return;
    }
    switch (ui->screen) {
    case UI_SCREEN_BOOKSHELF:
        render_bookshelf(ui);
        break;
    case UI_SCREEN_READING:
        render_reading(ui);
        break;
    case UI_SCREEN_READ_MENU:
        render_read_menu(ui);
        break;
    case UI_SCREEN_TOC:
        render_toc(ui);
        break;
    case UI_SCREEN_BOOKMARKS:
        render_bookmarks(ui);
        break;
    case UI_SCREEN_JUMP:
        render_jump(ui);
        break;
    case UI_SCREEN_TRANSFER:
        render_transfer(ui);
        break;
    case UI_SCREEN_BLANK:
        render_blank(ui);
        break;
    }
}

/* Black/white wash passes for FLUSH_CLEAN_FAST. The colour lock-screen poster
 * leaves yellow/red particles that one pass does not clear. */
#define UI_CLEAN_PASSES_AFTER_POSTER 3
static int s_clean_cycles = 1;
static uint8_t s_wake_pll = 0x07; /* 0 = old fast-LUT wash on wake */
static bool s_force_otp;          /* next flushes use the OTP refresh */
static bool s_otp_once;           /* next flush: OTP at s_wake_pll (cold boot) */
static uint8_t s_poster_pll = 0x07; /* 120 Hz: same colours as dynamic in photos, 15 s → 6.4 s */
static bool s_clean_once;         /* next flush washes first (after the low-battery screen) */

void ui_flush_next_clean(void)
{
    s_clean_once = true;
}

void ui_flush_next_otp(void)
{
    s_otp_once = true;
}

void ui_set_poster_pll(int pll)
{
    s_poster_pll = (uint8_t)(pll < 0 ? 0 : pll);
    ESP_LOGW(TAG, "poster refresh pll=0x%02X", s_poster_pll);
}

void ui_set_wake_pll(int pll)
{
    s_wake_pll = (uint8_t)(pll < 0 ? 0 : pll);
    ESP_LOGW(TAG, "wake refresh: %s pll=0x%02X", s_wake_pll ? "OTP" : "wash", s_wake_pll);
}

static void render_current_timed(ui_state_t *ui)
{
    int64_t t0 = esp_timer_get_time();
    render_current(ui);
    epd_perf_note(EPD_PERF_RENDER, esp_timer_get_time() - t0);
}

static esp_err_t flush_screen_mode(ui_state_t *ui, flush_mode_t mode)
{
    bool otp_once = s_otp_once && s_wake_pll;
    s_otp_once = false;
    if (otp_once) {
        /* First screen after a cold boot: the panel may still show the poster. */
        epd_set_full_pll(s_wake_pll);
        mode = FLUSH_OTP_FULL;
    } else if (s_force_otp) {
        mode = FLUSH_OTP_FULL;
    } else if ((s_clean_cycles > 1 || s_clean_once) && mode != FLUSH_OTP_FULL) {
        mode = FLUSH_CLEAN_FAST; /* leaving the poster: wash whatever screen comes back */
    }
    s_clean_once = false;
    const bool perf = epd_perf_begin(); /* no-op inside a key event */
    const bool blank = ui->screen == UI_SCREEN_BLANK && !s_low_battery_screen;
    /* OTP and wash modes render after their wipe passes; only a plain fast
     * update (and the poster) needs the page now. Rendering it up front too
     * was wasted work on chapter jumps and wakes. */
    const bool render_now = blank || (mode != FLUSH_OTP_FULL && mode != FLUSH_CLEAN_FAST);
    if (render_now) {
        /* Panel charge pumps start while the page renders and rotates. Not
         * on the transfer page (Wi-Fi bring-up) or the low-battery screen,
         * where the render may take long or the refresh may not follow. */
        if (!blank && !s_low_battery_screen && ui->screen != UI_SCREEN_TRANSFER) {
            epd_fast_warmup();
        }
        render_current_timed(ui);
    }
    esp_err_t err = ESP_OK;
    if (blank) {
        err = gfx_flush_full(&ui->gfx); /* the four-colour poster */
        ui->ghost_turns = 0;
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "OTP full failed → fast: %s", esp_err_to_name(err));
            err = gfx_flush_fast(&ui->gfx);
        }
    } else if (mode == FLUSH_OTP_FULL) {
        /*
         * OTP clears everything (incl. a poster's yellow/red) but its black is
         * too deep for the fast LUT to erase on the next page turn (pink text
         * ghosts). So OTP only wipes to white; the content goes on with the
         * fast LUT, whose black the differential page turns erase cleanly.
         */
        gfx_clear(&ui->gfx, EPD_COLOR_WHITE);
        err = gfx_flush_full(&ui->gfx);
        render_current_timed(ui);
        esp_err_t e2 = gfx_flush_fast(&ui->gfx);
        if (err == ESP_OK) {
            err = e2;
        }
        ui->ghost_turns = 0;
    } else if (mode == FLUSH_CLEAN_FAST) {
        /* The factory OTP full refresh takes ~17 s on this BWRY panel; two fast
         * solid frames drive every pixel to both rails and remove most ghosting. */
        for (int i = 0; i < s_clean_cycles && err == ESP_OK; i++) {
            gfx_clear(&ui->gfx, EPD_COLOR_BLACK);
            err = gfx_flush_fast(&ui->gfx);
            if (err == ESP_OK) {
                gfx_clear(&ui->gfx, EPD_COLOR_WHITE);
                err = gfx_flush_fast(&ui->gfx);
            }
        }
        render_current_timed(ui);
        esp_err_t e2 = gfx_flush_fast(&ui->gfx);
        if (err == ESP_OK) {
            err = e2;
        }
        ui->ghost_turns = 0;
    } else if (mode == FLUSH_PARTIAL_FAST) {
        /* Menu updates used a windowed refresh with the legacy P12/N24 LUT;
         * that left the menu's text and a yellow/grey band behind after
         * closing it. The differential fast LUT only drives changed pixels
         * anyway, so a full-frame fast flush costs about the same. */
        err = gfx_flush_fast(&ui->gfx);
    } else {
        err = gfx_flush_fast(&ui->gfx);
    }
    if (otp_once) {
        epd_set_full_pll(0);
    }
    if (perf) {
        epd_perf_end();
    }
    ui->dirty = false;
    ui->flush_pending = false;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "flush: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t ui_init(ui_state_t *ui)
{
    if (!ui) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(ui, 0, sizeof(*ui));
    esp_err_t err = gfx_create(&ui->gfx);
    if (err != ESP_OK) {
        return err;
    }
    ui->screen = UI_SCREEN_BOOKSHELF;
    ui->cursor = 1;
    ui->page_books_page = -1;
    ui->font_scale = 2;
    ui->line_extra = 0;
    storage_read_settings_t s;
    if (storage_load_read_settings(&s) == ESP_OK) {
        ui->font_scale = s.font_scale;
        ui->line_extra = s.line_extra;
    }
    /* Native fonts replace the scaled 16 px font for the reading body:
     * map old ×1/×2/×3 settings onto 32/36/40 px when the files exist. */
    if (ui->font_scale < FONT_EXT_MIN_PX) {
        int px = ui->font_scale <= 1 ? 32 : (ui->font_scale == 2 ? NATIVE_PX_DEFAULT : 40);
        if (font_ext_available(px)) {
            ui->font_scale = px;
        }
    }
    return ESP_OK;
}

void ui_deinit(ui_state_t *ui)
{
    if (!ui) {
        return;
    }
    persist_progress(ui);
    text_body_close(ui);
    free_page_index(ui);
    free_chapters(ui);
    free(ui->shelf);
    ui->shelf = NULL;
    ui->book_count = 0;
    gfx_destroy(&ui->gfx);
}

esp_err_t ui_show_bookshelf(ui_state_t *ui)
{
    /* Coming from a book or the transfer page, the whole screen changes and
     * a plain fast refresh leaves the old page faintly visible behind the
     * list: wash it first. */
    bool from_other = ui->screen != UI_SCREEN_BOOKSHELF;
    ui->screen = UI_SCREEN_BOOKSHELF;
    (void)ui_reload_books(ui);
    if (ui->book_count > 0 && ui->cursor == 0) {
        ui->cursor = 1;
    }
    ensure_cursor_visible(ui);
    return flush_screen_mode(ui, from_other ? FLUSH_CLEAN_FAST : FLUSH_FAST);
}

/*
 * Load book text, TOC, bookmarks and page index into RAM and position at
 * `offset` (or the saved progress when `offset == NULL`). No panel refresh.
 */
static esp_err_t load_book(ui_state_t *ui, const storage_book_info_t *book, const uint32_t *offset)
{
    if (!ui || !book) {
        return ESP_ERR_INVALID_ARG;
    }
    persist_progress(ui); /* previous book, if any, before its id is overwritten */
    ui->progress_saved_valid = false;
    ui->progress_unsaved_turns = 0;
    ui->reading_id[0] = '\0';
    ui->reading_title[0] = '\0';
    text_body_close(ui);
    ui->text_len = 0;
    free_page_index(ui);
    free_chapters(ui);
    ui->bookmark_count = 0;
    ui->ghost_turns = 0;

    snprintf(ui->reading_id, sizeof(ui->reading_id), "%s", book->id);
    snprintf(ui->reading_title, sizeof(ui->reading_title), "%s", book->title);

    char path[160];
    esp_err_t path_err = storage_book_path(book->id, path, sizeof(path));
    if (path_err != ESP_OK) {
        log_load_book_fail(book, "", path_err, NULL, "storage_book_path");
        return path_err;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        log_load_book_fail(book, path, ESP_FAIL, NULL, "fopen");
        return ESP_FAIL;
    }
    ebk_info_t info;
    memset(&info, 0, sizeof(info));
    char title[STORAGE_TITLE_MAX];
    esp_err_t err = ebk_read_info(f, &info, title, sizeof(title));
    if (err != ESP_OK) {
        fclose(f);
        log_load_book_fail(book, path, err, &info, "ebk header");
        return err;
    }
    ESP_LOGI(TAG, "load_book %s: EBK1 text_len=%u offset=%u chapters=%u file=%s", book->id,
             (unsigned)info.text_len, (unsigned)info.text_offset, (unsigned)info.chapter_cnt,
             path);
    if (title[0]) {
        snprintf(ui->reading_title, sizeof(ui->reading_title), "%s", title);
    }
    if (info.text_len == 0 || info.text_len > UI_TEXT_STREAM_MAX) {
        fclose(f);
        log_load_book_fail(book, path, ESP_ERR_INVALID_SIZE, &info,
                           info.text_len == 0 ? "empty body" : "exceeds UI_TEXT_STREAM_MAX");
        return ESP_ERR_INVALID_SIZE;
    }
    ui->text_len = info.text_len;
    ui->text_streaming = info.text_len > UI_TEXT_RAM_MAX;
    snprintf(ui->text_path, sizeof(ui->text_path), "%s", path);
    ui->text_file_off = info.text_offset;

    if (ui->text_streaming) {
        ui->text = NULL;
        ui->text_win = heap_caps_malloc(UI_TEXT_WIN_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ui->text_win) {
            ui->text_win = malloc(UI_TEXT_WIN_SIZE);
        }
        if (!ui->text_win) {
            fclose(f);
            text_body_close(ui);
            ui->text_len = 0;
            log_load_book_fail(book, path, ESP_ERR_NO_MEM, &info, "text window");
            return ESP_ERR_NO_MEM;
        }
        ui->text_win_base = 0;
        ui->text_win_len = 0;
        ESP_LOGI(TAG, "load_book %s: streaming body %u bytes (window %u KiB)", book->id,
                 (unsigned)info.text_len, (unsigned)(UI_TEXT_WIN_SIZE / 1024u));
    } else {
        ui->text_path[0] = '\0';
        ui->text_file_off = 0;
        ui->text = heap_caps_malloc(info.text_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ui->text) {
            ui->text = malloc(info.text_len + 1);
        }
        if (!ui->text) {
            fclose(f);
            ui->text_len = 0;
            log_load_book_fail(book, path, ESP_ERR_NO_MEM, &info, "text buffer");
            return ESP_ERR_NO_MEM;
        }
        if (fseek(f, (long)info.text_offset, SEEK_SET) != 0 ||
            fread(ui->text, 1, info.text_len, f) != info.text_len) {
            text_body_close(ui);
            ui->text_len = 0;
            fclose(f);
            log_load_book_fail(book, path, ESP_FAIL, &info, "read body");
            return ESP_FAIL;
        }
        ui->text[info.text_len] = '\0';
    }
    line_cache_reset();

    bool toc_cached = false, pages_cached = false;
    if (ui->text_streaming) {
        lz_cache_load(ui, book->id, &toc_cached);
        if (!toc_cached) {
            /* EBK TOC is a quick read; only a book without one gets the
             * whole-body heading scan (cached afterwards). */
            if (info.chapter_cnt < 2 && ui->screen == UI_SCREEN_BOOKSHELF) {
                s_last_shelf_progress_us = 0;
                s_last_shelf_progress_log_us = 0;
                snprintf(s_shelf_loading_hint, sizeof(s_shelf_loading_hint), "正在建立目录… 0%%");
                render_bookshelf(ui);
                (void)flush_screen_mode(ui, FLUSH_FAST);
            }
            text_win_stream_pin_begin(ui);
            load_chapters(ui, f, &info);
            text_win_stream_pin_end();
            s_shelf_loading_hint[0] = '\0';
            if (lz_setup(ui)) {
                s_lz.dirty = true;
            }
        }
        if (!lz_active(ui)) {
            fclose(f);
            text_body_close(ui);
            ui->text_len = 0;
            log_load_book_fail(book, path, ESP_ERR_NO_MEM, &info, "lazy sections");
            return ESP_ERR_NO_MEM;
        }
        s_lz.saved_us = esp_timer_get_time();
        fclose(f);
        ESP_LOGI(TAG, "lazy open: toc cached=%d chapters=%u sections=%u counted=%u",
                 toc_cached, (unsigned)ui->chapter_count, (unsigned)s_lz.sec_count,
                 (unsigned)s_lz.idx_sec);
    } else {
        cache_load(ui, book->id, &toc_cached, &pages_cached);
        if (!toc_cached) {
            load_chapters(ui, f, &info);
        }
        fclose(f);
        ESP_LOGI(TAG, "page cache toc=%d pages=%d", toc_cached, pages_cached);
        if (!pages_cached) {
            build_page_index(ui);
        }
        if (!toc_cached || !pages_cached) {
            cache_save(ui);
        }
    }

    size_t bmc = 0;
    if (storage_load_bookmarks(book->id, ui->bookmarks, STORAGE_BOOKMARKS_MAX, &bmc) == ESP_OK) {
        ui->bookmark_count = bmc;
    }

    uint32_t off = 0;
    uint32_t stored = 0;
    esp_err_t perr = storage_load_progress(book->id, &stored);
    if (offset) {
        off = *offset; /* deep-sleep resume: RTC snapshot wins */
    } else if (perr == ESP_OK) {
        off = stored;
    }
    int64_t t_seek = esp_timer_get_time();
    goto_offset(ui, off);
    if (lz_active(ui)) {
        ESP_LOGI(TAG, "lazy open: offset %u → page start %u, %lld ms", (unsigned)off,
                 (unsigned)ui->text_offset, (long long)((esp_timer_get_time() - t_seek) / 1000));
    }
    /* Treat the stored value as saved so merely opening a book never writes. */
    ui->progress_saved_offset = (perr == ESP_OK) ? (size_t)stored : 0;
    ui->progress_saved_valid = true;
    ui->progress_unsaved_turns = 0;
    /* Shelf order: most recently read first. Before save_last_book (see storage.h). */
    (void)storage_touch_book(book->id);
    (void)storage_save_last_book(book->id);
    ESP_LOGI(TAG, "load_book %s: ok pages=%u chapters=%u", book->id, (unsigned)ui->page_count,
             (unsigned)ui->chapter_count);
    return ESP_OK;
}

static void clear_book(ui_state_t *ui)
{
    text_body_close(ui);
    ui->text_len = 0;
    ui->page_count = 0;
    ui->page_index = 0;
    ui->text_offset = 0;
    free_chapters(ui);
    ui->bookmark_count = 0;
    ui->reading_id[0] = '\0';
    ui->reading_title[0] = '\0';
    ui->progress_saved_valid = false;
    ui->progress_unsaved_turns = 0;
}

esp_err_t ui_enter_reading(ui_state_t *ui, const storage_book_info_t *book)
{
    esp_err_t err = load_book(ui, book, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "open %s: %s", book ? book->id : "?", esp_err_to_name(err));
        clear_book(ui);
        return err;
    }
    ui->screen = UI_SCREEN_READING;
    /* Clean fast refresh: ~1.5 s instead of ~17 s for the OTP full refresh. */
    return flush_screen_mode(ui, FLUSH_CLEAN_FAST);
}

static void on_transfer_committed(const char *book_id, const char *title, size_t bytes, void *user)
{
    (void)title;
    ui_state_t *ui = user;
    ESP_LOGI(TAG, "upload ok id=%s bytes=%u", book_id, (unsigned)bytes);
    /* Defer shelf reload to UI tick — avoid LittleFS+list work on the httpd task. */
    if (ui) {
        ui->transfer_books_dirty = true;
    }
}

static void on_transfer_sta_change(int sta_count, void *user)
{
    ui_state_t *ui = user;
    if (!ui) {
        return;
    }
    if (ui->transfer_sta_count == sta_count) {
        return;
    }
    ui->transfer_sta_count = sta_count;
    ui->transfer_status_dirty = true;
}

static esp_err_t flush_transfer_badge(ui_state_t *ui)
{
    /* Clear previous badge strip then redraw (waiting ↔ connected widths differ). */
    gfx_t *g = &ui->gfx;
    gfx_fill_rect(g, GFX_W / 2, 16, GFX_W / 2 - UI_MARGIN_X + 4, 48, EPD_COLOR_WHITE);
    int bx = 0, by = 0, bw = 0, bh = 0;
    draw_transfer_badge(ui, &bx, &by, &bw, &bh);
    /* Expand flush window a bit; align height to multiple of 4 for partial_fast. */
    int x = GFX_W / 2;
    int y = 16;
    int w = GFX_W - x;
    int h = 52;
    h = (h + 3) & ~3;
    esp_err_t err = gfx_flush_region_fast(g, x, y, w, h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "transfer badge partial_fast → fast: %s", esp_err_to_name(err));
        err = gfx_flush_fast(g);
    }
    return err;
}

esp_err_t ui_enter_transfer(ui_state_t *ui)
{
    transfer_config_t cfg = {
        .on_committed = on_transfer_committed,
        .on_sta_change = on_transfer_sta_change,
        .user = ui,
    };
    esp_err_t err = transfer_start(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "transfer_start: %s", esp_err_to_name(err));
        return err;
    }
    ui->transfer_active = true;
    ui->transfer_sta_count = transfer_get_sta_count();
    ui->transfer_status_dirty = false;
    ui->transfer_books_dirty = false;
    ui->last_input_ms = now_ms();
    ui->screen = UI_SCREEN_TRANSFER;
    return flush_screen_mode(ui, FLUSH_FAST);
}

esp_err_t ui_exit_transfer(ui_state_t *ui)
{
    if (ui->transfer_active) {
        (void)transfer_stop();
        ui->transfer_active = false;
    }
    ui->transfer_sta_count = 0;
    ui->transfer_status_dirty = false;
    ui->transfer_books_dirty = false;
    return ui_show_bookshelf(ui);
}

esp_err_t ui_enter_blank(ui_state_t *ui)
{
    if (ui->screen != UI_SCREEN_BLANK) {
        ui->blank_prev =
            (ui->screen == UI_SCREEN_TRANSFER) ? UI_SCREEN_BOOKSHELF : ui->screen;
    }
    if ((ui->screen == UI_SCREEN_READING || ui->screen == UI_SCREEN_READ_MENU ||
         ui->screen == UI_SCREEN_TOC || ui->screen == UI_SCREEN_BOOKMARKS ||
         ui->screen == UI_SCREEN_JUMP) &&
        ui->reading_id[0]) {
        persist_progress(ui);
    }
    if (ui->transfer_active) {
        (void)transfer_stop();
        ui->transfer_active = false;
    }
    ui->transfer_sta_count = 0;
    ui->transfer_status_dirty = false;
    ui->transfer_books_dirty = false;
    ui->screen = UI_SCREEN_BLANK;
    epd_set_full_pll(s_poster_pll);
    esp_err_t err = flush_screen_mode(ui, FLUSH_OTP_FULL);
    epd_set_full_pll(0);
    return err;
}

esp_err_t ui_show_low_battery(ui_state_t *ui)
{
    if (!ui) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ui->reading_id[0]) {
        persist_progress(ui);
    }
    if (ui->transfer_active) {
        (void)transfer_stop();
        ui->transfer_active = false;
    }
    /*
     * Fast LUT only: the OTP refresh runs for seconds at a high current, which
     * a flat cell may not hold. Over the colour poster (息屏, or a cold boot
     * that may still show it) use the extra wash passes instead.
     */
    bool over_poster = ui->screen == UI_SCREEN_BLANK || s_otp_once;
    s_otp_once = false;
    s_force_otp = false;
    s_clean_once = false;
    s_clean_cycles = over_poster ? UI_CLEAN_PASSES_AFTER_POSTER : 1;
    s_low_battery_screen = true;
    esp_err_t err = flush_screen_mode(ui, FLUSH_CLEAN_FAST);
    s_low_battery_screen = false;
    s_clean_cycles = 1;
    ESP_LOGW(TAG, "low-battery screen shown (%s)", esp_err_to_name(err));
    return err;
}

static void bookshelf_move(ui_state_t *ui, int delta)
{
    shelf_open_err_clear();
    int total = total_rows(ui);
    if (total <= 0) {
        return;
    }
    ui->cursor += delta;
    if (ui->cursor < 0) {
        ui->cursor = total - 1;
    } else if (ui->cursor >= total) {
        ui->cursor = 0;
    }
    ensure_cursor_visible(ui);
    ui_request_flush(ui);
}

static void bookshelf_page(ui_state_t *ui, int delta)
{
    int pages = bookshelf_page_count(ui);
    ui->page += delta;
    if (ui->page < 0) {
        ui->page = pages - 1;
    } else if (ui->page >= pages) {
        ui->page = 0;
    }
    ui->cursor = ui->page * UI_ROWS;
    ensure_cursor_visible(ui);
    ui_request_flush(ui);
}

/* Fast black/white wash every N page turns (0 = off; bench `washevery N`). */
static int s_wash_every = CONFIG_EREADER_WASH_EVERY;

void ui_set_wash_every(int n)
{
    s_wash_every = n < 0 ? 0 : n;
    ESP_LOGW(TAG, "ghost wash every %d page turns%s", s_wash_every, s_wash_every ? "" : " (off)");
}

static void reading_turn(ui_state_t *ui, int delta)
{
    if (lz_active(ui)) {
        if (!lz_turn(ui, delta)) {
            return;
        }
    } else if (ui->page_count == 0) {
        return;
    } else if (delta < 0) {
        if (ui->page_index == 0) {
            return;
        }
        ui->page_index--;
    } else {
        if (ui->page_index + 1 >= ui->page_count) {
            return;
        }
        ui->page_index++;
    }
    if (!lz_active(ui)) {
        ui->text_offset = ui->page_starts[ui->page_index];
    }
    note_progress_turn(ui);
    ui->ghost_turns++;
    /* Full-screen fast for page body; OTP when UI_GHOST_CLEAR_EVERY > 0. */
    flush_mode_t mode = FLUSH_FAST;
    if (UI_GHOST_CLEAR_EVERY > 0 && ui->ghost_turns >= UI_GHOST_CLEAR_EVERY) {
        mode = FLUSH_OTP_FULL;
        ESP_LOGI(TAG, "ghost clear OTP after %d turns", ui->ghost_turns);
    } else if (s_wash_every > 0 && ui->ghost_turns >= s_wash_every) {
        mode = FLUSH_CLEAN_FAST; /* black → white → page, ~1 s */
        ESP_LOGI(TAG, "ghost wash after %d turns", ui->ghost_turns);
    }
    (void)flush_screen_mode(ui, mode);
}

static void open_read_menu(ui_state_t *ui)
{
    ui->menu_cursor = 0;
    ui->screen = UI_SCREEN_READ_MENU;
    (void)flush_screen_mode(ui, FLUSH_PARTIAL_FAST);
}

static void return_to_reading(ui_state_t *ui)
{
    ui->screen = UI_SCREEN_READING;
    (void)flush_screen_mode(ui, FLUSH_FAST);
}

static void jump_to_offset(ui_state_t *ui, uint32_t off)
{
    goto_offset(ui, off);
    persist_progress(ui);
    ui->screen = UI_SCREEN_READING;
    ui->ghost_turns = 0;
    (void)flush_screen_mode(ui, FLUSH_CLEAN_FAST);
}

static void cycle_font_scale(ui_state_t *ui, int delta)
{
    int opts[4];
    int n = 0;
    for (size_t i = 0; i < sizeof(k_native_px) / sizeof(k_native_px[0]); i++) {
        if (font_ext_available(k_native_px[i])) {
            opts[n++] = k_native_px[i];
        }
    }
    if (n == 0) { /* no font files: built-in 16 px × 1..3 */
        opts[n++] = 1;
        opts[n++] = 2;
        opts[n++] = 3;
    }
    int cur = -1;
    for (int i = 0; i < n; i++) {
        if (opts[i] == ui->font_scale) {
            cur = i;
        }
    }
    int next = cur < 0 ? (delta > 0 ? 0 : n - 1) : (cur + delta + n) % n;
    int s = opts[next];
    if (s == ui->font_scale) {
        return;
    }
    ui->font_scale = s;
    persist_settings(ui);
    rebuild_pages_keep_offset(ui);
}

static void cycle_line_extra(ui_state_t *ui, int delta)
{
    static const int steps[] = {0, 8, 16, 24};
    int idx = 0;
    for (int i = 0; i < 4; i++) {
        if (ui->line_extra == steps[i]) {
            idx = i;
            break;
        }
        if (ui->line_extra > steps[i]) {
            idx = i;
        }
    }
    idx += delta;
    if (idx > 3) {
        idx = 0;
    }
    if (idx < 0) {
        idx = 3;
    }
    if (steps[idx] == ui->line_extra) {
        return;
    }
    ui->line_extra = steps[idx];
    persist_settings(ui);
    rebuild_pages_keep_offset(ui);
}

static void list_move(int *cursor, int *page, int total, int delta, int rows_per_page)
{
    if (total <= 0) {
        *cursor = 0;
        *page = 0;
        return;
    }
    *cursor += delta;
    if (*cursor < 0) {
        *cursor = total - 1;
    } else if (*cursor >= total) {
        *cursor = 0;
    }
    *page = *cursor / rows_per_page;
}

static void list_page(int *cursor, int *page, int total, int delta, int rows_per_page)
{
    int pages = total <= 0 ? 1 : (total + rows_per_page - 1) / rows_per_page;
    *page += delta;
    if (*page < 0) {
        *page = pages - 1;
    } else if (*page >= pages) {
        *page = 0;
    }
    *cursor = *page * rows_per_page;
    if (*cursor >= total && total > 0) {
        *cursor = total - 1;
        *page = *cursor / rows_per_page;
    }
}

static void add_bookmark_here(ui_state_t *ui)
{
    uint32_t off = (uint32_t)ui->text_offset;
    for (size_t i = 0; i < ui->bookmark_count; i++) {
        if (ui->bookmarks[i] == off) {
            return;
        }
    }
    if (ui->bookmark_count >= STORAGE_BOOKMARKS_MAX) {
        /* drop oldest */
        memmove(ui->bookmarks, ui->bookmarks + 1,
                (STORAGE_BOOKMARKS_MAX - 1) * sizeof(uint32_t));
        ui->bookmark_count = STORAGE_BOOKMARKS_MAX - 1;
    }
    ui->bookmarks[ui->bookmark_count++] = off;
    persist_bookmarks(ui);
}

static void delete_bookmark_at(ui_state_t *ui, size_t bi)
{
    if (bi >= ui->bookmark_count) {
        return;
    }
    memmove(&ui->bookmarks[bi], &ui->bookmarks[bi + 1],
            (ui->bookmark_count - bi - 1) * sizeof(uint32_t));
    ui->bookmark_count--;
    persist_bookmarks(ui);
    int total = 1 + (int)ui->bookmark_count;
    if (ui->bookmark_cursor >= total) {
        ui->bookmark_cursor = total > 0 ? total - 1 : 0;
    }
}

static bool screen_needs_book(ui_screen_t sc)
{
    return sc == UI_SCREEN_READING || sc == UI_SCREEN_READ_MENU || sc == UI_SCREEN_TOC ||
           sc == UI_SCREEN_BOOKMARKS || sc == UI_SCREEN_JUMP;
}

/* Redraw `ui->screen` from scratch (after 息屏 or a resume with redraw). */
static esp_err_t redraw_screen(ui_state_t *ui)
{
    switch (ui->screen) {
    case UI_SCREEN_READING:
    case UI_SCREEN_READ_MENU:
        ui->ghost_turns = 0;
        return flush_screen_mode(ui, FLUSH_CLEAN_FAST);
    case UI_SCREEN_TOC:
    case UI_SCREEN_BOOKMARKS:
    case UI_SCREEN_JUMP:
        return flush_screen_mode(ui, FLUSH_FAST);
    case UI_SCREEN_BLANK:
        return flush_screen_mode(ui, FLUSH_OTP_FULL);
    case UI_SCREEN_BOOKSHELF:
    case UI_SCREEN_TRANSFER:
    default:
        return ui_show_bookshelf(ui);
    }
}

/* Docs §4: POWER while 息屏 → back to the screen and page shown before. */
static esp_err_t restore_from_blank(ui_state_t *ui)
{
    ui_screen_t prev = ui->blank_prev;
    if (screen_needs_book(prev) && book_has_body(ui) && ui->reading_id[0]) {
        ui->screen = prev;
    } else {
        ui->screen = UI_SCREEN_BOOKSHELF;
    }
    esp_err_t err;
    if (s_wake_pll) {
        /* The poster's yellow/red particles only answer the factory four-colour
         * waveform; run it at a faster clock instead of fast-LUT washes. */
        epd_set_full_pll(s_wake_pll);
        s_force_otp = true;
        err = redraw_screen(ui);
        s_force_otp = false;
        epd_set_full_pll(0);
    } else {
        s_clean_cycles = UI_CLEAN_PASSES_AFTER_POSTER;
        err = redraw_screen(ui);
        s_clean_cycles = 1;
    }
    return err;
}

esp_err_t ui_open_book_by_id(ui_state_t *ui, const char *book_id)
{
    if (!ui || !book_id || !book_id[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ui->book_count == 0) {
        (void)ui_reload_books(ui);
    }
    int i = shelf_find(ui, book_id);
    const storage_book_info_t *b = i >= 0 ? shelf_book(ui, (size_t)i) : NULL;
    if (!b) {
        return ESP_ERR_NOT_FOUND;
    }
    ui->cursor = i + 1;
    ensure_cursor_visible(ui);
    return ui_enter_reading(ui, b);
}

bool ui_can_sleep(const ui_state_t *ui)
{
    if (!ui) {
        return true;
    }
    return !ui->transfer_active && ui->screen != UI_SCREEN_TRANSFER && !ui->flush_pending;
}

void ui_snapshot(const ui_state_t *ui, ui_resume_state_t *out)
{
    memset(out, 0, sizeof(*out));
    out->screen = (uint8_t)ui->screen;
    out->blank_prev = (uint8_t)ui->blank_prev;
    out->has_book = (book_has_body(ui) && ui->reading_id[0]) ? 1 : 0;
    out->cursor = (int16_t)ui->cursor;
    out->page = (int16_t)ui->page;
    out->menu_cursor = (int16_t)ui->menu_cursor;
    out->chapter_cursor = (int16_t)ui->chapter_cursor;
    out->chapter_page = (int16_t)ui->chapter_page;
    out->bookmark_cursor = (int16_t)ui->bookmark_cursor;
    out->jump_pct = (int16_t)ui->jump_pct;
    out->ghost_turns = (int16_t)ui->ghost_turns;
    out->text_offset = (uint32_t)ui->text_offset;
    if (out->has_book) {
        snprintf(out->book_id, sizeof(out->book_id), "%s", ui->reading_id);
    }
}

static int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

esp_err_t ui_resume(ui_state_t *ui, const ui_resume_state_t *st, bool redraw)
{
    if (!ui || !st || st->screen > UI_SCREEN_BLANK || st->blank_prev > UI_SCREEN_BLANK) {
        return ESP_ERR_INVALID_ARG;
    }
    (void)ui_reload_books(ui);
    ui_screen_t screen = (ui_screen_t)st->screen;
    ui_screen_t blank_prev = (ui_screen_t)st->blank_prev;

    bool have_book = false;
    if (st->has_book) {
        char id[STORAGE_BOOK_ID_MAX];
        memcpy(id, st->book_id, sizeof(id));
        id[sizeof(id) - 1] = '\0';
        int i = shelf_find(ui, id);
        const storage_book_info_t *b = i >= 0 ? shelf_book(ui, (size_t)i) : NULL;
        if (b) {
            uint32_t off = st->text_offset;
            have_book = load_book(ui, b, &off) == ESP_OK;
            if (!have_book) {
                clear_book(ui);
            }
        }
    }

    ui->cursor = st->cursor;
    ui->page = st->page;
    if (ui->cursor < 0 || ui->cursor > (int)ui->book_count) {
        ui->cursor = ui->book_count > 0 ? 1 : 0;
    }
    ensure_cursor_visible(ui);
    ui->menu_cursor = clamp_int(st->menu_cursor, 0, UI_MENU_ROWS - 1);
    ui->chapter_cursor = clamp_int(st->chapter_cursor, 0,
                                   ui->chapter_count ? (int)ui->chapter_count - 1 : 0);
    ui->chapter_page = st->chapter_page < 0 ? 0 : st->chapter_page;
    ui->bookmark_cursor = clamp_int(st->bookmark_cursor, 0, (int)ui->bookmark_count);
    ui->jump_pct = clamp_int(st->jump_pct, 0, 100);
    ui->ghost_turns = st->ghost_turns < 0 ? 0 : st->ghost_turns;

    /* A screen that needs the book but lost it falls back to the shelf. */
    if (screen_needs_book(screen) && !have_book) {
        ESP_LOGW(TAG, "resume: book %s unavailable → bookshelf", st->book_id);
        ui->screen = UI_SCREEN_BOOKSHELF;
        return ui_show_bookshelf(ui);
    }
    if (screen == UI_SCREEN_TRANSFER) {
        /* SoftAP never survives sleep (and we never sleep in 传书). */
        ui->screen = UI_SCREEN_BOOKSHELF;
        return ui_show_bookshelf(ui);
    }
    ui->blank_prev = (screen_needs_book(blank_prev) && !have_book) ? UI_SCREEN_BOOKSHELF
                                                                     : blank_prev;
    ui->screen = screen;
    ESP_LOGI(TAG, "resume screen=%d book=%s off=%u redraw=%d", (int)screen,
             have_book ? ui->reading_id : "-", (unsigned)ui->text_offset, (int)redraw);
    if (redraw) {
        return redraw_screen(ui);
    }
    return ESP_OK;
}

static void handle_event(ui_state_t *ui, const input_event_t *ev);

void ui_handle_event(ui_state_t *ui, const input_event_t *ev)
{
    if (!ui || !ev || ev->type == INPUT_EVT_NONE) {
        return;
    }
    /* pagetime "total" counts from here: page lookup and progress saving
     * before the refresh are part of what you wait for. */
    bool perf = epd_perf_begin();
    handle_event(ui, ev);
    if (perf) {
        epd_perf_end();
    }
}

static void handle_event(ui_state_t *ui, const input_event_t *ev)
{
    s_last_key_ms = now_ms();

    /* A held POWER (e.g. the wake press still down when polling starts) reports
     * LONG and no SHORT on release, so it must toggle too or the press is lost. */
    if (ev->key == INPUT_KEY_POWER &&
        (ev->type == INPUT_EVT_SHORT || ev->type == INPUT_EVT_LONG)) {
        if (ui->screen == UI_SCREEN_BLANK) {
            (void)restore_from_blank(ui);
        } else {
            (void)ui_enter_blank(ui);
        }
        return;
    }

    switch (ui->screen) {
    case UI_SCREEN_BOOKSHELF:
        if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_PREV) {
            bookshelf_move(ui, -1);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_NEXT) {
            bookshelf_move(ui, +1);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_PREV) {
            bookshelf_page(ui, -1);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            bookshelf_page(ui, +1);
        } else if (ev->key == INPUT_KEY_OK &&
                   (ev->type == INPUT_EVT_SHORT || ev->type == INPUT_EVT_LONG)) {
            /* Long OK has no other meaning on the shelf; treat a slow press as OK. */
            if (ui->cursor == 0) {
                shelf_open_err_clear();
                (void)ui_enter_transfer(ui);
            } else if (ui->cursor > 0 && (size_t)(ui->cursor - 1) < ui->book_count) {
                const storage_book_info_t *b = shelf_book(ui, (size_t)(ui->cursor - 1));
                ESP_LOGI(TAG, "shelf: OK open id=%s title=%s file_bytes=%u", b->id,
                         b->title[0] ? b->title : b->id, (unsigned)b->size);
                esp_err_t oerr = ui_enter_reading(ui, b);
                if (oerr != ESP_OK) {
                    shelf_open_err_set(oerr, 0);
                    ui_request_flush(ui);
                } else {
                    shelf_open_err_clear();
                }
            }
        }
        break;

    case UI_SCREEN_READING:
        if (ev->type == INPUT_EVT_LONG &&
            (ev->key == INPUT_KEY_OK || ev->key == INPUT_KEY_PREV)) {
            persist_progress(ui);
            (void)ui_show_bookshelf(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_OK) {
            open_read_menu(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_PREV) {
            reading_turn(ui, -1);
        } else if ((ev->type == INPUT_EVT_SHORT || ev->type == INPUT_EVT_REPEAT) &&
                   ev->key == INPUT_KEY_NEXT) {
            reading_turn(ui, +1);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            reading_turn(ui, +1);
        }
        break;

    case UI_SCREEN_READ_MENU:
        if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_OK) {
            persist_progress(ui);
            (void)ui_show_bookshelf(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_PREV) {
            return_to_reading(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_PREV) {
            ui->menu_cursor = (ui->menu_cursor + UI_MENU_ROWS - 1) % UI_MENU_ROWS;
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_NEXT) {
            ui->menu_cursor = (ui->menu_cursor + 1) % UI_MENU_ROWS;
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            ui->menu_cursor = (ui->menu_cursor + 1) % UI_MENU_ROWS;
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_OK) {
            switch (ui->menu_cursor) {
            case 0: /* TOC */
                ui->chapter_cursor = 0;
                ui->chapter_page = 0;
                ui->screen = UI_SCREEN_TOC;
                (void)flush_screen_mode(ui, FLUSH_FAST);
                break;
            case 1: /* bookmarks */
                ui->bookmark_cursor = 0;
                ui->screen = UI_SCREEN_BOOKMARKS;
                (void)flush_screen_mode(ui, FLUSH_FAST);
                break;
            case 2: /* jump */
                if (ui->text_len > 0) {
                    ui->jump_pct =
                        (int)((uint64_t)ui->text_offset * 100ull / (uint64_t)ui->text_len);
                } else {
                    ui->jump_pct = 0;
                }
                ui->screen = UI_SCREEN_JUMP;
                (void)flush_screen_mode(ui, FLUSH_FAST);
                break;
            case 3: /* 字号: Home cycles 小→中→大 */
                cycle_font_scale(ui, +1);
                (void)flush_screen_mode(ui, FLUSH_PARTIAL_FAST);
                break;
            case 4: /* 行距: Home cycles 紧→标准→宽→更宽 */
                cycle_line_extra(ui, +1);
                (void)flush_screen_mode(ui, FLUSH_PARTIAL_FAST);
                break;
            case 5:
            default:
                return_to_reading(ui);
                break;
            }
        }
        break;

    case UI_SCREEN_TOC:
        if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_OK) {
            persist_progress(ui);
            (void)ui_show_bookshelf(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_PREV) {
            open_read_menu(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_PREV) {
            list_move(&ui->chapter_cursor, &ui->chapter_page, (int)ui->chapter_count, -1,
                      UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_NEXT) {
            list_move(&ui->chapter_cursor, &ui->chapter_page, (int)ui->chapter_count, +1,
                      UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            list_page(&ui->chapter_cursor, &ui->chapter_page, (int)ui->chapter_count, +1,
                      UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_OK) {
            if (ui->chapter_count > 0 && (size_t)ui->chapter_cursor < ui->chapter_count) {
                jump_to_offset(ui, ui->chapters[ui->chapter_cursor].text_pos);
            }
        }
        break;

    case UI_SCREEN_BOOKMARKS: {
        int total = 1 + (int)ui->bookmark_count;
        int page = ui->bookmark_cursor / UI_LIST_ROWS;
        if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_OK) {
            persist_progress(ui);
            (void)ui_show_bookshelf(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_PREV) {
            open_read_menu(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_PREV) {
            list_move(&ui->bookmark_cursor, &page, total, -1, UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_NEXT) {
            list_move(&ui->bookmark_cursor, &page, total, +1, UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            if (ui->bookmark_cursor > 0) {
                delete_bookmark_at(ui, (size_t)(ui->bookmark_cursor - 1));
                ui_request_flush(ui);
            } else {
                list_page(&ui->bookmark_cursor, &page, total, +1, UI_LIST_ROWS);
                ui_request_flush(ui);
            }
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_OK) {
            if (ui->bookmark_cursor == 0) {
                add_bookmark_here(ui);
                ui_request_flush(ui);
            } else {
                size_t bi = (size_t)(ui->bookmark_cursor - 1);
                if (bi < ui->bookmark_count) {
                    jump_to_offset(ui, ui->bookmarks[bi]);
                }
            }
        }
        break;
    }

    case UI_SCREEN_JUMP:
        /* Docs §4 jump: short ±1%, long ±10%, OK confirm, long OK → shelf.
         * Back to reading menu: long PREV is −10% here; cancel via long OK→shelf
         * then re-open, or confirm current % with OK. */
        if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_OK) {
            persist_progress(ui);
            (void)ui_show_bookshelf(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_PREV) {
            ui->jump_pct -= 1;
            if (ui->jump_pct < 0) {
                ui->jump_pct = 0;
            }
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_PREV) {
            ui->jump_pct -= 10;
            if (ui->jump_pct < 0) {
                ui->jump_pct = 0;
            }
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_NEXT) {
            ui->jump_pct += 1;
            if (ui->jump_pct > 100) {
                ui->jump_pct = 100;
            }
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            ui->jump_pct += 10;
            if (ui->jump_pct > 100) {
                ui->jump_pct = 100;
            }
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_OK) {
            uint32_t off =
                (uint32_t)((uint64_t)ui->jump_pct * (uint64_t)ui->text_len / 100ull);
            jump_to_offset(ui, off);
        }
        break;

    case UI_SCREEN_TRANSFER:
        if (ev->key != INPUT_KEY_POWER) {
            (void)ui_exit_transfer(ui);
        }
        break;

    case UI_SCREEN_BLANK:
        break;
    }
}

void ui_tick(ui_state_t *ui)
{
    if (!ui) {
        return;
    }

    if (ui->progress_unsaved_turns > 0 &&
        (now_ms() - ui->progress_dirty_ms) >= UI_PROGRESS_IDLE_MS) {
        persist_progress(ui);
    }

    if (ui->screen == UI_SCREEN_TRANSFER && ui->transfer_active) {
        if (ui->transfer_books_dirty) {
            ui->transfer_books_dirty = false;
            (void)ui_reload_books(ui);
        }
        if (ui->transfer_status_dirty) {
            ui->transfer_status_dirty = false;
            (void)flush_transfer_badge(ui);
        }
        int64_t last = ui->last_input_ms;
        int64_t act = transfer_last_activity_ms();
        if (act > last) {
            last = act;
        }
        if ((now_ms() - last) >= UI_TRANSFER_IDLE_MS) {
            ESP_LOGI(TAG, "transfer idle %d min — auto close SoftAP",
                     (int)(UI_TRANSFER_IDLE_MS / 60000));
            (void)ui_exit_transfer(ui);
        }
        return;
    }

    if (lz_active(ui) && !lz_index_done() && !ui->flush_pending &&
        ui->screen != UI_SCREEN_BLANK && ui->reading_id[0] &&
        now_ms() - s_last_key_ms >= LZ_IDLE_MS) {
        bool done = lz_index_slice(ui);
        if (done || (s_lz.dirty && esp_timer_get_time() - s_lz.saved_us >= LZ_SAVE_EVERY_US)) {
            lz_cache_save(ui);
        }
    }

    if (!ui->flush_pending) {
        return;
    }
    if (ui->screen != UI_SCREEN_BOOKSHELF && ui->screen != UI_SCREEN_READ_MENU &&
        ui->screen != UI_SCREEN_TOC && ui->screen != UI_SCREEN_BOOKMARKS &&
        ui->screen != UI_SCREEN_JUMP) {
        return;
    }
    if ((now_ms() - ui->last_input_ms) >= UI_FLUSH_IDLE_MS) {
        flush_mode_t mode =
            (ui->screen == UI_SCREEN_READ_MENU) ? FLUSH_PARTIAL_FAST : FLUSH_FAST;
        (void)flush_screen_mode(ui, mode);
    }
}
