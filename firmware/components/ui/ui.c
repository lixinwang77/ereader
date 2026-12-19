#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "font.h"
#include "font_data.h"
#include "power.h"
#include "sdkconfig.h"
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
 * Reading page turns: full-screen fast (differential LUT, docs/刷新波形.md §2).
 * Windowed partial_fast left fine gray horizontal residue on BWRY A1;
 * same short LUT as full-frame DTM is cleaner for whole-page body.
 *
 * Differential turns slowly leave faint gray character boxes. Every
 * `ui->clean_every` turns (reading menu 清屏, bench `cleanevery N`, default
 * STORAGE_CLEAN_EVERY_DEFAULT) the turn becomes a FLUSH_CLEAN_FAST: fast black,
 * fast white, then the page. The OTP refresh is not used here: it takes
 * 7–15 s on this panel.
 */
static const int k_clean_steps[] = {0, 5, 10, 20, 30, 50, 100}; /* menu cycle; 0 = 关 */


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
#define UI_SHELF_ERR_MS  8000

static char s_shelf_open_err[72];
static int64_t s_shelf_open_err_until_ms;
static char s_shelf_loading_hint[72];
/* Book on screen when the microSD card was pulled: reopened if the card comes back
 * (with the page it was on, if that was not saved yet). */
static char s_sd_lost_book[STORAGE_BOOK_ID_MAX];
static uint32_t s_sd_lost_offset;
static bool s_sd_lost_unsaved;
static int64_t s_last_shelf_progress_us;
static int64_t s_last_shelf_progress_log_us;
#define UI_SHELF_PROGRESS_US (5 * 1000000LL)
/* Streaming books: no background page counting this soon after a key. */
#define LZ_IDLE_MS 1500
static int64_t s_last_key_ms;

typedef enum {
    FLUSH_FAST = 0,
    FLUSH_PARTIAL_FAST,
    FLUSH_OTP_FULL,
    FLUSH_CLEAN_FAST, /* fast black → white → content: clears ghosting in ~1.5 s */
} flush_mode_t;

static void render_bookshelf(ui_state_t *ui);
static esp_err_t flush_screen_mode(ui_state_t *ui, flush_mode_t mode);

static void shelf_stream_index_progress(ui_state_t *ui, uint32_t p, uint32_t len)
{
    if (!s_shelf_loading_hint[0] || !ui->rd.text_streaming || ui->screen != UI_SCREEN_BOOKSHELF) {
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

/* Reader hooks: a streaming book without a TOC is scanned for headings when
 * opened; show its progress on the shelf. */
static void on_toc_scan_begin(void *ctx)
{
    ui_state_t *ui = ctx;
    if (ui->screen != UI_SCREEN_BOOKSHELF) {
        return;
    }
    s_last_shelf_progress_us = 0;
    s_last_shelf_progress_log_us = 0;
    snprintf(s_shelf_loading_hint, sizeof(s_shelf_loading_hint), "正在建立目录… 0%%");
    render_bookshelf(ui);
    (void)flush_screen_mode(ui, FLUSH_FAST);
}

static void on_toc_scan_progress(void *ctx, uint32_t done, uint32_t total)
{
    shelf_stream_index_progress(ctx, done, total);
}

#define UI_MENU_ROWS  7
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
                 "正文过大(限%uMB)", (unsigned)(READER_TEXT_STREAM_MAX / (1024u * 1024u)));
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

static void clean_label(int every, char *buf, size_t len)
{
    if (every <= 0) {
        snprintf(buf, len, "关");
    } else {
        snprintf(buf, len, "每%d页", every);
    }
}

/** Write progress now if it differs from what is on storage (leave book / blank / sleep). */
static void persist_progress(ui_state_t *ui)
{
    if (!ui->reading_id[0] || !reader_has_body(&ui->rd)) {
        return;
    }
    reader_save_index(&ui->rd);
    if (ui->progress_saved_valid && ui->progress_saved_offset == ui->rd.text_offset) {
        ui->progress_unsaved_turns = 0;
        return;
    }
    esp_err_t err = storage_save_progress(ui->reading_id, (uint32_t)ui->rd.text_offset);
    if (err != ESP_OK) {
        /* Keep dirty; retry after another idle period (or on exit), not every tick. */
        ESP_LOGW(TAG, "save progress: %s", esp_err_to_name(err));
        ui->progress_dirty_ms = now_ms();
        return;
    }
    ui->progress_saved_offset = ui->rd.text_offset;
    ui->progress_saved_valid = true;
    ui->progress_unsaved_turns = 0;
}

static bool progress_dirty(const ui_state_t *ui)
{
    return ui->reading_id[0] && reader_has_body(&ui->rd) &&
           (!ui->progress_saved_valid || ui->progress_saved_offset != ui->rd.text_offset);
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
        .clean_every = (uint8_t)ui->clean_every,
    };
    (void)storage_save_read_settings(&s);
}

/* Page geometry for the reader, from the current font and spacing. */
static void sync_layout(ui_state_t *ui)
{
    ui->rd.layout = (reader_layout_t){
        .font_scale = ui->font_scale,
        .line_extra = ui->line_extra,
        .lines = read_lines(ui),
        .width = GFX_W,
        .margin_x = READ_MARGIN_X,
    };
}

static void rebuild_pages_keep_offset(ui_state_t *ui)
{
    sync_layout(ui);
    reader_relayout(&ui->rd);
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
#if CONFIG_EREADER_SD_ENABLE
    if (!storage_sd_mounted()) {
        font_draw_text(g, UI_MARGIN_X, hy, "未检测到存储卡，插入后自动刷新", &hint_st,
                       GFX_W - 2 * UI_MARGIN_X);
        hy -= font_cell_px(hint_st.scale) + 4;
    }
#endif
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

    uint32_t p, page_end;
    if (!reader_page_range(&ui->rd, &p, &page_end)) {
        font_draw_text(g, READ_MARGIN_X, READ_TOP, "(空)", &body, 0);
        return;
    }
    uint32_t page_start = p;
    (void)reader_text_ensure(&ui->rd, p, page_end);
    int max_w = GFX_W - 2 * READ_MARGIN_X;
    int y = READ_TOP;
    int lh = read_line_h(ui);
    int lines = read_lines(ui);
    for (int line = 0; line < lines && p < page_end; line++) {
        int x = READ_MARGIN_X;
        while (p < page_end) {
            uint32_t cp = 0;
            uint32_t next = reader_next_cp(&ui->rd, p, &cp);
            if (cp == '\n') {
                uint32_t cont = reader_soft_break(&ui->rd, p);
                if (cont != READER_NO_BREAK && cont <= page_end) {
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
                !(x <= READ_MARGIN_X + max_w && reader_is_hanging_punct(cp))) {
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
    ui->rd.text_offset = page_start;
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
static void lz_footer_label(ui_state_t *ui, const reader_lazy_pos_t *pos, char *buf, size_t len)
{
    if (pos->number) {
        snprintf(buf, len, "%u / %u", (unsigned)pos->number, (unsigned)pos->total);
        return;
    }
    char pct[12];
    format_read_pct(pct, sizeof(pct), ui->rd.text_offset, ui->rd.text_len);
    if (ui->rd.chapter_count == 0) {
        snprintf(buf, len, "%s", pct);
        return;
    }
    size_t lo = 0, hi = ui->rd.chapter_count;
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (ui->rd.chapters[mid].text_pos <= ui->rd.text_offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    snprintf(buf, len, "%u/%u章 %s", (unsigned)(lo + 1), (unsigned)ui->rd.chapter_count, pct);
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
    if (reader_is_lazy(&ui->rd)) {
        reader_lazy_pos_t pos;
        reader_lazy_pos(&ui->rd, &pos);
        lz_footer_label(ui, &pos, pg, sizeof(pg));
        ESP_LOGI(TAG, "lazy page: off %u section %u page %u/%u footer \"%s\"",
                 (unsigned)ui->rd.text_offset, (unsigned)pos.section,
                 (unsigned)pos.page_in_section + 1, (unsigned)pos.section_pages, pg);
    } else {
        snprintf(pg, sizeof(pg), "%u / %u", (unsigned)(ui->rd.page_index + 1),
                 (unsigned)(ui->rd.page_count ? ui->rd.page_count : 1));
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

    const char *labels[UI_MENU_ROWS] = {"目录", "书签", "跳转进度", "字号", "行距", "清屏",
                                        "返回阅读"};
    char right[24];
    for (int i = 0; i < UI_MENU_ROWS; i++) {
        int y = panel_top + 28 + i * UI_ROW_H;
        right[0] = '\0';
        if (i == 3) {
            snprintf(right, sizeof(right), "%s", scale_label(ui->font_scale));
        } else if (i == 4) {
            snprintf(right, sizeof(right), "%s", spacing_label(ui->line_extra));
        } else if (i == 5) {
            clean_label(ui->clean_every, right, sizeof(right));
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
    if (index < 0 || (size_t)index >= ui->rd.chapter_count) {
        snprintf(buf, buflen, "-");
        return;
    }
    snprintf(buf, buflen, "%s", ui->rd.chapters[index].title);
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
    format_read_pct(pct, sizeof(pct), off, ui->rd.text_len);
    if (reader_is_lazy(&ui->rd)) {
        snprintf(buf, buflen, "%s", pct);        return;
    }
    size_t pg = reader_page_for_offset(&ui->rd, off);
    snprintf(buf, buflen, "页%u · %s", (unsigned)(pg + 1), pct);
}

static void render_toc(ui_state_t *ui)
{
    render_list_screen(ui, "目录", (int)ui->rd.chapter_count, ui->chapter_cursor, ui->chapter_page,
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
    ui->rd.hooks = (reader_hooks_t){
        .toc_scan_begin = on_toc_scan_begin,
        .toc_scan_progress = on_toc_scan_progress,
        .ctx = ui,
    };
    ui->font_scale = 2;
    ui->line_extra = 0;
    ui->clean_every = STORAGE_CLEAN_EVERY_DEFAULT;
    storage_read_settings_t s;
    if (storage_load_read_settings(&s) == ESP_OK) {
        ui->font_scale = s.font_scale;
        ui->line_extra = s.line_extra;
        ui->clean_every = s.clean_every;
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
    reader_close(&ui->rd);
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
    s_sd_lost_book[0] = '\0'; /* another book chosen: don't jump back on card insert */
    ui->progress_saved_valid = false;
    ui->progress_unsaved_turns = 0;
    ui->reading_id[0] = '\0';
    ui->reading_title[0] = '\0';
    reader_close(&ui->rd);
    ui->bookmark_count = 0;
    ui->ghost_turns = 0;

    snprintf(ui->reading_id, sizeof(ui->reading_id), "%s", book->id);
    snprintf(ui->reading_title, sizeof(ui->reading_title), "%s", book->title);

    sync_layout(ui);
    char title[STORAGE_TITLE_MAX];
    esp_err_t err = reader_open(&ui->rd, book->id, title, sizeof(title));
    s_shelf_loading_hint[0] = '\0';
    if (err != ESP_OK) {
        return err;
    }
    if (title[0]) {
        snprintf(ui->reading_title, sizeof(ui->reading_title), "%s", title);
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
    reader_goto(&ui->rd, off);
    if (reader_is_lazy(&ui->rd)) {
        ESP_LOGI(TAG, "lazy open: offset %u → page start %u, %lld ms", (unsigned)off,
                 (unsigned)ui->rd.text_offset, (long long)((esp_timer_get_time() - t_seek) / 1000));
    }
    /* Treat the stored value as saved so merely opening a book never writes. */
    ui->progress_saved_offset = (perr == ESP_OK) ? (size_t)stored : 0;
    ui->progress_saved_valid = true;
    ui->progress_unsaved_turns = 0;
    /* Shelf order: most recently read first. Before save_last_book (see storage.h). */
    (void)storage_touch_book(book->id);
    (void)storage_save_last_book(book->id);
    ESP_LOGI(TAG, "load_book %s: ok pages=%u chapters=%u", book->id, (unsigned)ui->rd.page_count,
             (unsigned)ui->rd.chapter_count);
    return ESP_OK;
}

static void clear_book(ui_state_t *ui)
{
    reader_close(&ui->rd);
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

static void reading_turn(ui_state_t *ui, int delta)
{
    if (!reader_turn(&ui->rd, delta)) {
        return;
    }
    note_progress_turn(ui);
    ui->ghost_turns++;
    /* Full-screen fast for the page body; every `clean_every` turns wash it
     * (black → white → page, about three fast refreshes) to clear gray boxes. */
    flush_mode_t mode = FLUSH_FAST;
    if (ui->clean_every > 0 && ui->ghost_turns >= ui->clean_every) {
        mode = FLUSH_CLEAN_FAST; /* resets ghost_turns */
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
    reader_goto(&ui->rd, off);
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

/* 清屏: Home cycles 关 → 每5 → 10 → 20 → 30 → 50 → 100 页. A value set from the
 * serial console moves on to the next larger step. */
static void cycle_clean_every(ui_state_t *ui)
{
    const int n = (int)(sizeof(k_clean_steps) / sizeof(k_clean_steps[0]));
    int next = k_clean_steps[0];
    for (int i = 0; i < n; i++) {
        if (k_clean_steps[i] > ui->clean_every) {
            next = k_clean_steps[i];
            break;
        }
    }
    ui_set_clean_every(ui, next);
}

void ui_set_clean_every(ui_state_t *ui, int n)
{
    if (!ui) {
        return;
    }
    n = n < 0 ? 0 : (n > 255 ? 255 : n);
    ESP_LOGI(TAG, "ghost wash every %d page turns%s (now at %d)", n, n ? "" : " (off)",
             ui->ghost_turns);
    if (n == ui->clean_every) {
        return;
    }
    ui->clean_every = n;
    persist_settings(ui);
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
    uint32_t off = (uint32_t)ui->rd.text_offset;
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
    if (screen_needs_book(prev) && reader_has_body(&ui->rd) && ui->reading_id[0]) {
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
    out->has_book = (reader_has_body(&ui->rd) && ui->reading_id[0]) ? 1 : 0;
    out->cursor = (int16_t)ui->cursor;
    out->page = (int16_t)ui->page;
    out->menu_cursor = (int16_t)ui->menu_cursor;
    out->chapter_cursor = (int16_t)ui->chapter_cursor;
    out->chapter_page = (int16_t)ui->chapter_page;
    out->bookmark_cursor = (int16_t)ui->bookmark_cursor;
    out->jump_pct = (int16_t)ui->jump_pct;
    out->ghost_turns = (int16_t)ui->ghost_turns;
    out->text_offset = (uint32_t)ui->rd.text_offset;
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
                                   ui->rd.chapter_count ? (int)ui->rd.chapter_count - 1 : 0);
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
             have_book ? ui->reading_id : "-", (unsigned)ui->rd.text_offset, (int)redraw);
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
                if (ui->rd.text_len > 0) {
                    ui->jump_pct =
                        (int)((uint64_t)ui->rd.text_offset * 100ull / (uint64_t)ui->rd.text_len);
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
            case 5: /* 清屏: Home cycles 关→每5/10/20/30/50/100页 */
                cycle_clean_every(ui);
                (void)flush_screen_mode(ui, FLUSH_PARTIAL_FAST);
                break;
            case 6:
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
            list_move(&ui->chapter_cursor, &ui->chapter_page, (int)ui->rd.chapter_count, -1,
                      UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_NEXT) {
            list_move(&ui->chapter_cursor, &ui->chapter_page, (int)ui->rd.chapter_count, +1,
                      UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            list_page(&ui->chapter_cursor, &ui->chapter_page, (int)ui->rd.chapter_count, +1,
                      UI_LIST_ROWS);
            ui_request_flush(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_OK) {
            if (ui->rd.chapter_count > 0 && (size_t)ui->chapter_cursor < ui->rd.chapter_count) {
                jump_to_offset(ui, ui->rd.chapters[ui->chapter_cursor].text_pos);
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
                (uint32_t)((uint64_t)ui->jump_pct * (uint64_t)ui->rd.text_len / 100ull);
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

/*
 * microSD pulled or put back (storage_sd_poll). Pulled: the open book's file is dead,
 * so drop it without saving (the card is gone) and show the shelf, now on LittleFS as
 * after a boot without a card. Put back: rescan, and return to the book that was on
 * screen when the card was pulled, at the page it was on.
 */
static void handle_sd_change(ui_state_t *ui)
{
    storage_sd_event_t ev = storage_sd_poll();
    if (ev == STORAGE_SD_NO_CHANGE) {
        return;
    }
    bool in_book = ui->reading_id[0] && reader_has_body(&ui->rd) && screen_needs_book(ui->screen);
    if (ev == STORAGE_SD_REMOVED) {
        if (in_book) {
            snprintf(s_sd_lost_book, sizeof(s_sd_lost_book), "%s", ui->reading_id);
            s_sd_lost_offset = (uint32_t)ui->rd.text_offset;
            s_sd_lost_unsaved = progress_dirty(ui);
        }
        ESP_LOGW(TAG, "SD card removed (book %s)", in_book ? ui->reading_id : "-");
    } else {
        /* A book opened from LittleFS is still readable: save it before the books dir
         * moves to the card. */
        persist_progress(ui);
        ESP_LOGI(TAG, "SD card inserted");
    }
    clear_book(ui);
    s_shelf_loading_hint[0] = '\0';
    storage_sd_commit();

    if (ev == STORAGE_SD_INSERTED && s_sd_lost_book[0]) {
        char id[STORAGE_BOOK_ID_MAX];
        memcpy(id, s_sd_lost_book, sizeof(id));
        s_sd_lost_book[0] = '\0';
        (void)ui_reload_books(ui);
        if (shelf_find(ui, id) >= 0) {
            if (s_sd_lost_unsaved) {
                esp_err_t err = storage_save_progress(id, s_sd_lost_offset);
                ESP_LOGI(TAG, "SD back: progress %s @%u: %s", id, (unsigned)s_sd_lost_offset,
                         esp_err_to_name(err));
            }
            if (ui_open_book_by_id(ui, id) == ESP_OK) {
                ESP_LOGI(TAG, "SD back: reopened %s", id);
                return;
            }
        }
    }
    (void)ui_show_bookshelf(ui);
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

    /* Not in 传书 (returned above: the web server uses the books dir from its own task)
     * nor 息屏 (deep sleep is next; the wake remounts from scratch). */
    if (ui->screen != UI_SCREEN_BLANK && !ui->transfer_active) {
        handle_sd_change(ui);
    }

    if (reader_index_pending(&ui->rd) && !ui->flush_pending &&
        ui->screen != UI_SCREEN_BLANK && ui->reading_id[0] &&
        now_ms() - s_last_key_ms >= LZ_IDLE_MS) {
        reader_index_tick(&ui->rd);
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
