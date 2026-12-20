/* Reading menu panel and the screens it opens (目录, 书签, 跳转进度).
 * Private to the ui component; drawing only, no state. */
#pragma once

#include <stddef.h>

#include "gfx.h"

/* Rows on one page of the 目录 / 书签 lists. */
#define UI_LIST_ROWS 10

/* Panel over the bottom of the page already drawn in g: a header and one row
 * per label; values[i] (may be NULL or "") is shown at the right of row i. */
void ui_menu_draw_panel(gfx_t *g, const char *const *labels, const char *const *values, int rows,
                        int cursor);

/* Text of list row `index` (0-based over the whole list). */
typedef void (*ui_list_row_fn)(void *ctx, int index, char *buf, size_t len);

/* Full-screen list (目录 / 书签): title with `meta` (e.g. a count) at the
 * right, UI_LIST_ROWS of the `total` rows on page `page`, cursor row inverted,
 * "page / pages" footer. A row too long for the line ends in "…". */
void ui_list_draw(gfx_t *g, const char *title, const char *meta, int total, int cursor, int page,
                  ui_list_row_fn row_text, void *ctx);

/* 跳转进度 screen. */
void ui_jump_draw(gfx_t *g, int pct);
