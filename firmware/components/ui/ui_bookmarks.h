/*
 * Bookmark list rules (pure C, host-tested in test_host/test_bookmarks.c):
 * the list stays sorted by position in the book, a full list refuses a new bookmark
 * instead of silently dropping one, and deleting takes two long presses on the row.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    UI_BM_ADDED,
    UI_BM_ALREADY, /* a bookmark at this offset exists */
    UI_BM_FULL,    /* max entries: delete one first */
} ui_bm_add_t;

/** Insert `off` into the sorted list `bm[0..*count)` holding at most `max` entries. */
ui_bm_add_t ui_bm_add(uint32_t *bm, size_t *count, size_t max, uint32_t off);

/** Remove entry `i` (no-op when out of range). */
void ui_bm_remove(uint32_t *bm, size_t *count, size_t i);

/**
 * Long press on bookmark row `row` (0 = the "add" row). `armed` is the row waiting for a
 * second long press, -1 for none. Returns true when the bookmark on `row` should be
 * deleted now; otherwise arms `row` (the screen then asks for a second long press).
 */
bool ui_bm_long_press(int *armed, int row);
