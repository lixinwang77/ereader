#pragma once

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
    UI_SCREEN_TRANSFER,
    UI_SCREEN_BLANK,
} ui_screen_t;

typedef struct {
    gfx_t gfx;
    ui_screen_t screen;

    /* Bookshelf */
    storage_book_info_t books[64];
    size_t book_count;
    int cursor;      /* 0 = 传书, 1..book_count = books */
    int page;        /* page of list (excluding sticky 传书 on first page of design: we paginate all rows) */
    bool dirty;
    int64_t last_input_ms;
    bool flush_pending;

    /* Reading */
    char reading_id[STORAGE_BOOK_ID_MAX];
    char reading_title[STORAGE_TITLE_MAX];
    uint8_t *text; /* UTF-8 body in PSRAM */
    size_t text_len;
    size_t text_offset; /* byte offset of current page start */
    size_t page_starts[512];
    size_t page_count;
    size_t page_index;

    /* Transfer */
    bool transfer_active;
} ui_state_t;

esp_err_t ui_init(ui_state_t *ui);
void ui_deinit(ui_state_t *ui);

esp_err_t ui_reload_books(ui_state_t *ui);
void ui_request_flush(ui_state_t *ui);

/** Handle one input event; may change screen / start transfer. */
void ui_handle_event(ui_state_t *ui, const input_event_t *ev);

/**
 * Periodic tick: coalesce bookshelf cursor redraws (~400 ms after last move),
 * then full-refresh when pending.
 */
void ui_tick(ui_state_t *ui);

esp_err_t ui_show_bookshelf(ui_state_t *ui);
esp_err_t ui_enter_reading(ui_state_t *ui, const storage_book_info_t *book);
esp_err_t ui_enter_transfer(ui_state_t *ui);
esp_err_t ui_exit_transfer(ui_state_t *ui);
esp_err_t ui_enter_blank(ui_state_t *ui);

#ifdef __cplusplus
}
#endif
