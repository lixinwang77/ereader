#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "gfx.h"
#include "input.h"
#include "storage.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_SCREEN_BOOKSHELF = 0,
    UI_SCREEN_READING,
    UI_SCREEN_READ_MENU,
    UI_SCREEN_TOC,
    UI_SCREEN_BOOKMARKS,
    UI_SCREEN_JUMP,
    UI_SCREEN_TRANSFER,
    UI_SCREEN_BLANK,
} ui_screen_t;

typedef struct {
    uint32_t text_pos;
    char title[48];
} ui_chapter_t;

typedef struct {
    gfx_t gfx;
    ui_screen_t screen;

    /* Bookshelf */
    storage_book_info_t books[64];
    size_t book_count;
    int cursor; /* 0 = 传书, 1..book_count = books */
    int page;
    bool dirty;
    int64_t last_input_ms;
    bool flush_pending;

    /* Reading */
    char reading_id[STORAGE_BOOK_ID_MAX];
    char reading_title[STORAGE_TITLE_MAX];
    uint8_t *text; /* UTF-8 body in PSRAM */
    size_t text_len;
    size_t text_offset; /* byte offset of current page start */
    /* Byte offset of each page start. Grown on demand (PSRAM preferred) so
     * long books are fully paginated; freed when leaving / switching books. */
    uint32_t *page_starts;
    size_t page_cap;
    size_t page_count;
    size_t page_index;
    int font_scale;  /* 1..3 */
    int line_extra;  /* 0..24 px */
    int ghost_turns; /* fast page turns since last OTP full */

    /* Coalesced progress writes (see UI_PROGRESS_* in ui.c). */
    size_t progress_saved_offset; /* text_offset last written to storage */
    bool progress_saved_valid;
    int progress_unsaved_turns;   /* page turns since last write */
    int64_t progress_dirty_ms;    /* time of last unsaved turn */

    /* TOC (EBK or heuristic) */
    ui_chapter_t *chapters;
    size_t chapter_count;
    int chapter_cursor;
    int chapter_page;

    /* Bookmarks */
    uint32_t bookmarks[STORAGE_BOOKMARKS_MAX];
    size_t bookmark_count;
    int bookmark_cursor;

    /* Menus */
    int menu_cursor;
    int jump_pct;

    /* Transfer */
    bool transfer_active;
    int transfer_sta_count;   /* SoftAP associated stations */
    bool transfer_status_dirty; /* STA count changed → partial badge redraw */
    bool transfer_books_dirty;  /* commit from httpd → reload shelf on UI tick */
} ui_state_t;

esp_err_t ui_init(ui_state_t *ui);
void ui_deinit(ui_state_t *ui);

esp_err_t ui_reload_books(ui_state_t *ui);
void ui_request_flush(ui_state_t *ui);

/** Handle one input event; may change screen / start transfer. */
void ui_handle_event(ui_state_t *ui, const input_event_t *ev);

/**
 * Periodic tick: coalesce bookshelf / menu cursor redraws (~400 ms after last
 * move), then refresh when pending.
 */
void ui_tick(ui_state_t *ui);

esp_err_t ui_show_bookshelf(ui_state_t *ui);
esp_err_t ui_enter_reading(ui_state_t *ui, const storage_book_info_t *book);
esp_err_t ui_enter_transfer(ui_state_t *ui);
esp_err_t ui_exit_transfer(ui_state_t *ui);
esp_err_t ui_enter_blank(ui_state_t *ui);

/**
 * Write the current reading offset to storage if it changed. Page turns are only
 * written every few pages / after idle; call this before deep sleep or power-off.
 */
void ui_flush_progress(ui_state_t *ui);

#ifdef __cplusplus
}
#endif
