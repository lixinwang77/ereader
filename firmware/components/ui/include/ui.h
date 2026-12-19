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

/** Rows per bookshelf page (the first page starts with 传书). */
#define UI_SHELF_ROWS 10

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

    /* Bookshelf: every book in reading order (ids only, heap), plus the details of
     * the rows on one page, so the shelf has no book limit and RAM stays small. */
    storage_shelf_entry_t *shelf;
    size_t book_count;
    storage_book_info_t page_books[UI_SHELF_ROWS]; /* rows of page `page_books_page` */
    int page_books_page;                           /* -1 = not loaded */
    int cursor; /* 0 = 传书, 1..book_count = books */
    int page;
    bool dirty;
    int64_t last_input_ms;
    bool flush_pending;

    /* Reading */
    char reading_id[STORAGE_BOOK_ID_MAX];
    char reading_title[STORAGE_TITLE_MAX];
    uint8_t *text; /* full UTF-8 body in PSRAM when text_len <= UI_TEXT_RAM_MAX */
    size_t text_len;
    /* File-backed body for larger books: sliding window in text_win for layout/reader. */
    bool text_streaming;
    char text_path[160];
    uint32_t text_file_off; /* .ebk file offset of first text byte */
    uint8_t *text_win;
    uint32_t text_win_base;
    size_t text_win_len;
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

    /* Power / resume */
    ui_screen_t blank_prev; /* screen to restore when POWER wakes 息屏 */
} ui_state_t;

/**
 * Compact UI snapshot kept in RTC memory across deep sleep (docs §5: current
 * screen, current book and page offset). Plain data — no pointers.
 */
typedef struct {
    uint8_t screen;     /* ui_screen_t */
    uint8_t blank_prev; /* ui_screen_t */
    uint8_t has_book;
    uint8_t reserved;
    int16_t cursor;
    int16_t page;
    int16_t menu_cursor;
    int16_t chapter_cursor;
    int16_t chapter_page;
    int16_t bookmark_cursor;
    int16_t jump_pct;
    int16_t ghost_turns;
    uint32_t text_offset;
    char book_id[STORAGE_BOOK_ID_MAX];
} ui_resume_state_t;

esp_err_t ui_init(ui_state_t *ui);
void ui_deinit(ui_state_t *ui);

esp_err_t ui_reload_books(ui_state_t *ui);
void ui_request_flush(ui_state_t *ui);

/** Handle one input event; may change screen / start transfer. */
void ui_handle_event(ui_state_t *ui, const input_event_t *ev);
/** Wash the page (fast black → white) every `n` page turns; 0 = never. */
void ui_set_wash_every(int n);

/**
 * Periodic tick: coalesce bookshelf / menu cursor redraws (~400 ms after last
 * move), then refresh when pending.
 */
void ui_tick(ui_state_t *ui);

/** Wake-from-poster refresh: OTP four-colour at this PLL, or 0 for the fast wash. */
void ui_set_wake_pll(int pll);
/** Lock-screen poster OTP refresh PLL (0 = dynamic, ~15 s). */
void ui_set_poster_pll(int pll);
/** Draw the next screen with the four-colour OTP refresh (cold boot: clears a poster). */
void ui_flush_next_otp(void);
/** Wash (black → white) before the next screen, e.g. over the low-battery screen. */
void ui_flush_next_clean(void);

esp_err_t ui_show_bookshelf(ui_state_t *ui);
esp_err_t ui_enter_reading(ui_state_t *ui, const storage_book_info_t *book);
esp_err_t ui_enter_transfer(ui_state_t *ui);
esp_err_t ui_exit_transfer(ui_state_t *ui);
esp_err_t ui_enter_blank(ui_state_t *ui);

/**
 * Save progress, stop 传书 and show the low-battery screen (fast refreshes
 * only). `ui->screen` is left as it was, so a snapshot taken before or after
 * still describes the screen to come back to.
 */
esp_err_t ui_show_low_battery(ui_state_t *ui);

/** Open a shelf book by id (cold-boot resume). ESP_ERR_NOT_FOUND if gone. */
esp_err_t ui_open_book_by_id(ui_state_t *ui, const char *book_id);

/**
 * Write the current reading offset to storage if it changed. Page turns are only
 * written every few pages / after idle; call this before deep sleep or power-off.
 */
void ui_flush_progress(ui_state_t *ui);

/** True when nothing is pending (no SoftAP, no coalesced redraw). */
bool ui_can_sleep(const ui_state_t *ui);

void ui_snapshot(const ui_state_t *ui, ui_resume_state_t *out);

/**
 * Rebuild in-RAM state from a snapshot after deep-sleep wake. With
 * `redraw == false` the panel is left alone (e-ink still shows the page).
 * Falls back to the bookshelf (redrawn) if the book can no longer be opened.
 */
esp_err_t ui_resume(ui_state_t *ui, const ui_resume_state_t *st, bool redraw);

#ifdef __cplusplus
}
#endif
