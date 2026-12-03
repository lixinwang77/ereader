#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "font.h"
#include "transfer.h"

static const char *TAG = "ui";

/* Design metrics (墨水屏阅读器 UI 设计稿 · 书架) */
#define UI_MARGIN_X     24
#define UI_HEADER_H     72
#define UI_ROW_H        64
#define UI_FOOTER_H     44
#define UI_ROWS         10 /* 传书 + books visible */
#define UI_FLUSH_IDLE_MS 400

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void draw_wifi_icon(gfx_t *g, int x, int y, uint8_t color)
{
    /* Simple 3-arc Wi-Fi mark ~30×30 */
    for (int r = 4; r <= 14; r += 5) {
        for (int a = -r; a <= r; a++) {
            int yy = y + 16 - (r / 2);
            int xx = x + 15 + a;
            int dy = (r / 2);
            if (a * a + dy * dy >= (r - 1) * (r - 1) && a * a + dy * dy <= (r + 1) * (r + 1) &&
                a * a <= r * r) {
                gfx_set_pixel(g, xx, yy - (14 - r), color);
            }
        }
    }
    gfx_fill_rect(g, x + 13, y + 22, 4, 4, color);
}

static int total_rows(const ui_state_t *ui)
{
    return 1 + (int)ui->book_count; /* 传书 + books */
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

static int page_count(const ui_state_t *ui)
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

esp_err_t ui_reload_books(ui_state_t *ui)
{
    if (!ui) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t n = 0;
    esp_err_t err = storage_list_books(ui->books, sizeof(ui->books) / sizeof(ui->books[0]), &n);
    ui->book_count = n;
    ensure_cursor_visible(ui);
    ESP_LOGI(TAG, "bookshelf books=%u", (unsigned)n);
    return err;
}

void ui_request_flush(ui_state_t *ui)
{
    ui->dirty = true;
    ui->flush_pending = true;
    ui->last_input_ms = now_ms();
}

static void render_bookshelf(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);

    font_style_t title_st, meta_st, item_st, prog_st;
    font_style_default(&title_st);
    title_st.scale = 2; /* ~32px */
    font_style_default(&meta_st);
    meta_st.scale = 1; /* ~16→looks ~20 with padding */
    font_style_default(&item_st);
    item_st.scale = 2;
    font_style_default(&prog_st);
    prog_st.scale = 1;

    /* Header */
    font_draw_text(g, UI_MARGIN_X, 20, "书架", &title_st, 0);
    char count_buf[32];
    snprintf(count_buf, sizeof(count_buf), "共 %u 本", (unsigned)ui->book_count);
    font_draw_text_right(g, GFX_W - UI_MARGIN_X, 28, count_buf, &meta_st);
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

        int text_y = y + (UI_ROW_H - 32) / 2;
        if (row_index == 0) {
            /* 传书 */
            uint8_t ic = selected ? EPD_COLOR_WHITE : EPD_COLOR_BLACK;
            draw_wifi_icon(g, UI_MARGIN_X, y + 17, ic);
            item_st.scale = 2;
            font_draw_text(g, UI_MARGIN_X + 40, text_y, "传书", &item_st, GFX_W - UI_MARGIN_X);
        } else {
            const storage_book_info_t *b = &ui->books[row_index - 1];
            font_draw_text(g, UI_MARGIN_X, text_y, b->title[0] ? b->title : b->id, &item_st,
                           GFX_W - UI_MARGIN_X - 80);
            char prog[16];
            if (b->progress_pct == 0) {
                snprintf(prog, sizeof(prog), "未读");
            } else {
                snprintf(prog, sizeof(prog), "%u%%", (unsigned)b->progress_pct);
            }
            prog_st.scale = 2;
            /* Design uses 24px for %; scale 1 of 16 is small — use scale 1.5≈ keep scale 1 + pad */
            prog_st.scale = 1;
            font_draw_text_right(g, GFX_W - UI_MARGIN_X, text_y + 8, prog, &prog_st);
        }
    }

    /* Footer page indicator */
    char foot[24];
    int pages = page_count(ui);
    snprintf(foot, sizeof(foot), "%d / %d", ui->page + 1, pages);
    font_style_t foot_st;
    font_style_default(&foot_st);
    foot_st.scale = 1;
    int fw = font_text_width(foot, foot_st.scale);
    font_draw_text(g, (GFX_W - fw) / 2, GFX_H - UI_FOOTER_H + 12, foot, &foot_st, 0);
}

/* ---- Minimal .ebk body loader ---- */

typedef struct {
    uint32_t text_offset;
    uint32_t text_len;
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
    (void)chapter_cnt;
    (void)toc_offset;
    info->text_offset = text_offset;
    info->text_len = text_len;
    return ESP_OK;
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

#define READ_MARGIN_X 24
#define READ_TOP      28
#define READ_BODY_H   648
#define READ_LINE_H   54
#define READ_LINES    12
#define READ_FONT_SCALE 2

static void build_page_index(ui_state_t *ui)
{
    ui->page_count = 0;
    if (!ui->text || ui->text_len == 0) {
        return;
    }
    const char *base = (const char *)ui->text;
    const char *end = base + ui->text_len;
    const char *p = base;
    int max_w = GFX_W - 2 * READ_MARGIN_X;

    while (p < end && ui->page_count < (sizeof(ui->page_starts) / sizeof(ui->page_starts[0]))) {
        ui->page_starts[ui->page_count++] = (size_t)(p - base);
        for (int line = 0; line < READ_LINES && p < end; line++) {
            int x = 0;
            bool first = true;
            while (p < end) {
                uint32_t cp = 0;
                const char *next = utf8_next_cp(p, end, &cp);
                if (cp == '\n') {
                    p = next;
                    break;
                }
                if (cp == '\r') {
                    p = next;
                    continue;
                }
                int adv = font_glyph_advance(cp, READ_FONT_SCALE);
                if (!first && x + adv > max_w) {
                    break;
                }
                x += adv;
                first = false;
                p = next;
            }
        }
        if (p >= end) {
            break;
        }
        /* avoid infinite loop on empty page */
        if (ui->page_count > 1 &&
            ui->page_starts[ui->page_count - 1] == (size_t)(p - base)) {
            p++;
        }
    }
}

static void render_reading(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);

    font_style_t body;
    font_style_default(&body);
    body.scale = READ_FONT_SCALE;

    if (!ui->text || ui->page_count == 0) {
        font_draw_text(g, READ_MARGIN_X, READ_TOP, "(空)", &body, 0);
    } else {
        if (ui->page_index >= ui->page_count) {
            ui->page_index = ui->page_count - 1;
        }
        const char *base = (const char *)ui->text;
        const char *end = base + ui->text_len;
        const char *p = base + ui->page_starts[ui->page_index];
        const char *page_end = (ui->page_index + 1 < ui->page_count)
                                   ? base + ui->page_starts[ui->page_index + 1]
                                   : end;
        int max_w = GFX_W - 2 * READ_MARGIN_X;
        int y = READ_TOP;
        for (int line = 0; line < READ_LINES && p < page_end; line++) {
            int x = READ_MARGIN_X;
            while (p < page_end) {
                uint32_t cp = 0;
                const char *next = utf8_next_cp(p, page_end, &cp);
                if (cp == '\n') {
                    p = next;
                    break;
                }
                if (cp == '\r') {
                    p = next;
                    continue;
                }
                int adv = font_glyph_advance(cp, body.scale);
                if (x > READ_MARGIN_X && x + adv > READ_MARGIN_X + max_w) {
                    break;
                }
                char tmp[5] = {0};
                /* draw via font_draw_text one char — reconstruct UTF-8 */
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
            y += READ_LINE_H;
        }
        ui->text_offset = ui->page_starts[ui->page_index];
    }

    /* Footer */
    gfx_draw_hline(g, UI_MARGIN_X, GFX_H - UI_FOOTER_H, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, GFX_H - UI_FOOTER_H + 1, GFX_W - 2 * UI_MARGIN_X,
                   EPD_COLOR_BLACK);
    font_style_t foot;
    font_style_default(&foot);
    foot.scale = 1;
    font_draw_text(g, UI_MARGIN_X, GFX_H - UI_FOOTER_H + 12,
                   ui->reading_title[0] ? ui->reading_title : ui->reading_id, &foot,
                   GFX_W / 2);
    char pg[24];
    snprintf(pg, sizeof(pg), "%u / %u", (unsigned)(ui->page_index + 1),
             (unsigned)(ui->page_count ? ui->page_count : 1));
    font_draw_text_right(g, GFX_W - UI_MARGIN_X, GFX_H - UI_FOOTER_H + 12, pg, &foot);
}

static void render_transfer(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    gfx_clear(g, EPD_COLOR_WHITE);
    font_style_t t, s;
    font_style_default(&t);
    t.scale = 2;
    font_style_default(&s);
    s.scale = 1;

    font_draw_text(g, UI_MARGIN_X, 40, "传书", &t, 0);
    transfer_ap_info_t ap;
    if (transfer_get_ap_info(&ap) == ESP_OK) {
        font_draw_text(g, UI_MARGIN_X, 120, "热点", &s, 0);
        font_draw_text(g, UI_MARGIN_X, 150, ap.ssid, &t, 0);
        font_draw_text(g, UI_MARGIN_X, 220, "密码", &s, 0);
        font_draw_text(g, UI_MARGIN_X, 250, ap.password, &t, 0);
        font_draw_text(g, UI_MARGIN_X, 320, "网址", &s, 0);
        char url[40];
        snprintf(url, sizeof(url), "http://%s", ap.ip);
        font_draw_text(g, UI_MARGIN_X, 350, url, &t, 0);
    }
    font_draw_text(g, UI_MARGIN_X, 480, "任意键退出", &s, 0);
}

static void render_blank(ui_state_t *ui)
{
    gfx_t *g = &ui->gfx;
    /* Simple 4-colour lock pattern (placeholder for user image) */
    gfx_clear(g, EPD_COLOR_BLACK);
    gfx_fill_rect(g, 40, 80, GFX_W - 80, 200, EPD_COLOR_YELLOW);
    gfx_fill_rect(g, 40, 300, GFX_W - 80, 200, EPD_COLOR_RED);
    gfx_fill_rect(g, 40, 520, GFX_W - 80, 160, EPD_COLOR_WHITE);
    font_style_t st;
    font_style_default(&st);
    st.scale = 2;
    st.fg = EPD_COLOR_BLACK;
    font_draw_text(g, UI_MARGIN_X + 80, 580, "息屏", &st, 0);
}

static esp_err_t flush_screen(ui_state_t *ui)
{
    switch (ui->screen) {
    case UI_SCREEN_BOOKSHELF:
        render_bookshelf(ui);
        break;
    case UI_SCREEN_READING:
        render_reading(ui);
        break;
    case UI_SCREEN_TRANSFER:
        render_transfer(ui);
        break;
    case UI_SCREEN_BLANK:
        render_blank(ui);
        break;
    }
    /* Fast R20 LUT for interactive UI; OTP full for privacy blank cover. */
    esp_err_t err = (ui->screen == UI_SCREEN_BLANK) ? gfx_flush_full(&ui->gfx)
                                                    : gfx_flush_fast(&ui->gfx);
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
    ui->cursor = 1; /* prefer first book when present; adjusted after reload */
    return ESP_OK;
}

void ui_deinit(ui_state_t *ui)
{
    if (!ui) {
        return;
    }
    free(ui->text);
    ui->text = NULL;
    gfx_destroy(&ui->gfx);
}

esp_err_t ui_show_bookshelf(ui_state_t *ui)
{
    ui->screen = UI_SCREEN_BOOKSHELF;
    (void)ui_reload_books(ui);
    if (ui->book_count > 0 && ui->cursor == 0) {
        ui->cursor = 1;
    }
    ensure_cursor_visible(ui);
    return flush_screen(ui);
}

esp_err_t ui_enter_reading(ui_state_t *ui, const storage_book_info_t *book)
{
    if (!ui || !book) {
        return ESP_ERR_INVALID_ARG;
    }
    free(ui->text);
    ui->text = NULL;
    ui->text_len = 0;
    ui->page_count = 0;
    ui->page_index = 0;

    strncpy(ui->reading_id, book->id, sizeof(ui->reading_id) - 1);
    strncpy(ui->reading_title, book->title, sizeof(ui->reading_title) - 1);

    char path[160];
    ESP_RETURN_ON_ERROR(storage_book_path(book->id, path, sizeof(path)), TAG, "path");
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_FAIL;
    }
    ebk_info_t info;
    char title[STORAGE_TITLE_MAX];
    esp_err_t err = ebk_read_info(f, &info, title, sizeof(title));
    if (err != ESP_OK) {
        fclose(f);
        return err;
    }
    if (title[0]) {
        strncpy(ui->reading_title, title, sizeof(ui->reading_title) - 1);
    }
    if (info.text_len == 0 || info.text_len > 4 * 1024 * 1024) {
        fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    ui->text = heap_caps_malloc(info.text_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ui->text) {
        ui->text = malloc(info.text_len + 1);
    }
    if (!ui->text) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    if (fseek(f, (long)info.text_offset, SEEK_SET) != 0 ||
        fread(ui->text, 1, info.text_len, f) != info.text_len) {
        free(ui->text);
        ui->text = NULL;
        fclose(f);
        return ESP_FAIL;
    }
    fclose(f);
    ui->text[info.text_len] = '\0';
    ui->text_len = info.text_len;

    build_page_index(ui);

    uint32_t off = 0;
    (void)storage_load_progress(book->id, &off);
    ui->page_index = 0;
    for (size_t i = 0; i < ui->page_count; i++) {
        if (ui->page_starts[i] <= off) {
            ui->page_index = i;
        }
    }

    ui->screen = UI_SCREEN_READING;
    return flush_screen(ui);
}

static void on_transfer_committed(const char *book_id, const char *title, size_t bytes, void *user)
{
    (void)title;
    ui_state_t *ui = user;
    ESP_LOGI(TAG, "upload ok id=%s bytes=%u", book_id, (unsigned)bytes);
    if (ui) {
        (void)ui_reload_books(ui);
    }
}

esp_err_t ui_enter_transfer(ui_state_t *ui)
{
    transfer_config_t cfg = {
        .on_committed = on_transfer_committed,
        .user = ui,
    };
    esp_err_t err = transfer_start(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "transfer_start: %s", esp_err_to_name(err));
        return err;
    }
    ui->transfer_active = true;
    ui->screen = UI_SCREEN_TRANSFER;
    return flush_screen(ui);
}

esp_err_t ui_exit_transfer(ui_state_t *ui)
{
    if (ui->transfer_active) {
        (void)transfer_stop();
        ui->transfer_active = false;
    }
    return ui_show_bookshelf(ui);
}

esp_err_t ui_enter_blank(ui_state_t *ui)
{
    if (ui->screen == UI_SCREEN_READING && ui->reading_id[0]) {
        (void)storage_save_progress(ui->reading_id, (uint32_t)ui->text_offset);
    }
    if (ui->transfer_active) {
        (void)transfer_stop();
        ui->transfer_active = false;
    }
    ui->screen = UI_SCREEN_BLANK;
    return flush_screen(ui);
}

static void bookshelf_move(ui_state_t *ui, int delta)
{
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
    int pages = page_count(ui);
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
    if (ui->page_count == 0) {
        return;
    }
    if (delta < 0) {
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
    ui->text_offset = ui->page_starts[ui->page_index];
    (void)storage_save_progress(ui->reading_id, (uint32_t)ui->text_offset);
    /* Reading: flush immediately (full page change) */
    (void)flush_screen(ui);
}

void ui_handle_event(ui_state_t *ui, const input_event_t *ev)
{
    if (!ui || !ev || ev->type == INPUT_EVT_NONE) {
        return;
    }

    if (ev->key == INPUT_KEY_POWER && ev->type == INPUT_EVT_SHORT) {
        if (ui->screen == UI_SCREEN_BLANK) {
            (void)ui_show_bookshelf(ui);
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
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_OK) {
            if (ui->cursor == 0) {
                (void)ui_enter_transfer(ui);
            } else if (ui->cursor > 0 && (size_t)(ui->cursor - 1) < ui->book_count) {
                (void)ui_enter_reading(ui, &ui->books[ui->cursor - 1]);
            }
        }
        break;

    case UI_SCREEN_READING:
        if (ev->type == INPUT_EVT_LONG &&
            (ev->key == INPUT_KEY_OK || ev->key == INPUT_KEY_PREV)) {
            (void)storage_save_progress(ui->reading_id, (uint32_t)ui->text_offset);
            (void)ui_show_bookshelf(ui);
        } else if (ev->type == INPUT_EVT_SHORT && ev->key == INPUT_KEY_PREV) {
            reading_turn(ui, -1);
        } else if ((ev->type == INPUT_EVT_SHORT || ev->type == INPUT_EVT_REPEAT) &&
                   ev->key == INPUT_KEY_NEXT) {
            reading_turn(ui, +1);
        } else if (ev->type == INPUT_EVT_LONG && ev->key == INPUT_KEY_NEXT) {
            reading_turn(ui, +1);
        }
        /* Home short = reading menu — deferred; ignore for this slice */
        break;

    case UI_SCREEN_TRANSFER:
        /* Any nav key exits */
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
    if (!ui || !ui->flush_pending) {
        return;
    }
    if (ui->screen != UI_SCREEN_BOOKSHELF) {
        return;
    }
    if ((now_ms() - ui->last_input_ms) >= UI_FLUSH_IDLE_MS) {
        (void)flush_screen(ui);
    }
}
