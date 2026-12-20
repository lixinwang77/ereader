/* Reading menu panel, 目录 / 书签 lists and the 跳转进度 screen.
 *
 * Same native sizes as the bookshelf (ui_layout.h): row text UI_PX_ITEM (36),
 * values, counts and hints UI_PX_META (32), page footer UI_PX_SMALL (24),
 * screen titles UI_PX_TITLE (40). Without font files: built-in 16 px × 2,
 * footer × 1. The menu over a page uses at most four sizes (body, page footer
 * 24, 36, 32), which is what font.c keeps open at once. */
#include "ui_menu.h"

#include <stdio.h>

#include "font.h"
#include "ui_layout.h"

#define MENU_HEADER_H 52 /* 阅读菜单 above the rows */
#define MENU_BOTTOM   12 /* space under the last row */
#define VALUE_GAP     16 /* between a row's label and its value */

static void style_bw(font_style_t *st, int scale)
{
    font_style_default(st);
    st->fg = EPD_COLOR_BLACK;
    st->bg = EPD_COLOR_WHITE;
    st->opaque = true; /* paint white cell then black ink */
    st->scale = scale;
}

/* Text from x up to right; too long → cut and end with "…". */
static void draw_text_fit(gfx_t *g, int x, int y, const char *text, const font_style_t *st,
                          int right)
{
    if (x + font_text_width(text, st->scale) <= right) {
        font_draw_text(g, x, y, text, st, right);
        return;
    }
    static const char ell[] = "…";
    int w = font_draw_text(g, x, y, text, st, right - font_text_width(ell, st->scale));
    font_draw_text(g, x + w, y, ell, st, right);
}

/* One row: label left, optional value right, inverted when selected. */
static void draw_row(gfx_t *g, int y, const char *left, const char *right, bool selected)
{
    font_style_t st, rst;
    style_bw(&st, ui_font(UI_PX_ITEM, 2));
    style_bw(&rst, ui_font(UI_PX_META, 2));
    if (selected) {
        /* Selection only: inverted row (white glyphs on black). */
        gfx_fill_rect(g, 0, y, GFX_W, UI_ROW_H, EPD_COLOR_BLACK);
        st.fg = rst.fg = EPD_COLOR_WHITE;
        st.bg = rst.bg = EPD_COLOR_BLACK;
    } else {
        gfx_draw_hline(g, UI_MARGIN_X, y + UI_ROW_H - 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    }
    int text_right = GFX_W - UI_MARGIN_X;
    if (right && right[0]) {
        int rw = font_text_width(right, rst.scale);
        font_draw_text_right(g, text_right, y + (UI_ROW_H - font_cell_px(rst.scale)) / 2, right,
                             &rst);
        text_right -= rw + VALUE_GAP;
    }
    draw_text_fit(g, UI_MARGIN_X, y + (UI_ROW_H - font_cell_px(st.scale)) / 2, left, &st,
                  text_right);
}

void ui_menu_draw_panel(gfx_t *g, const char *const *labels, const char *const *values, int rows,
                        int cursor)
{
    int panel_top = GFX_H - MENU_BOTTOM - rows * UI_ROW_H - MENU_HEADER_H;
    if (panel_top < 0) {
        panel_top = 0;
    }
    gfx_fill_rect(g, 0, panel_top, GFX_W, GFX_H - panel_top, EPD_COLOR_WHITE);
    gfx_draw_hline(g, UI_MARGIN_X, panel_top + 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, panel_top + 2, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);

    font_style_t hdr;
    style_bw(&hdr, ui_font(UI_PX_META, 2));
    font_draw_text(g, UI_MARGIN_X, panel_top + 3 + (MENU_HEADER_H - 3 - font_cell_px(hdr.scale)) / 2,
                   "阅读菜单", &hdr, 0);

    int rows_top = panel_top + MENU_HEADER_H;
    for (int i = 0; i < rows; i++) {
        draw_row(g, rows_top + i * UI_ROW_H, labels[i], values ? values[i] : NULL, cursor == i);
    }
}

/* Screen title at the left of the header, `meta` at the right on its baseline. */
static void draw_header(gfx_t *g, const char *title, const char *meta)
{
    font_style_t title_st, meta_st;
    style_bw(&title_st, ui_font(UI_PX_TITLE, 2));
    style_bw(&meta_st, ui_font(UI_PX_META, 2));
    int title_y = (UI_HEADER_H - font_cell_px(title_st.scale)) / 2;
    font_draw_text(g, UI_MARGIN_X, title_y, title, &title_st, 0);
    if (meta && meta[0]) {
        int meta_y = title_y + font_cell_px(title_st.scale) - font_cell_px(meta_st.scale);
        font_draw_text_right(g, GFX_W - UI_MARGIN_X, meta_y, meta, &meta_st);
    }
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 2, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
}

void ui_list_draw(gfx_t *g, const char *title, const char *meta, int total, int cursor, int page,
                  ui_list_row_fn row_text, void *ctx)
{
    gfx_clear(g, EPD_COLOR_WHITE);
    draw_header(g, title, meta);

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
        char buf[96];
        row_text(ctx, idx, buf, sizeof(buf));
        draw_row(g, UI_HEADER_H + i * UI_ROW_H, buf, NULL, idx == cursor);
    }

    char foot[24];
    snprintf(foot, sizeof(foot), "%d / %d", page + 1, pages);
    font_style_t foot_st;
    style_bw(&foot_st, ui_font(UI_PX_SMALL, 1));
    int fw = font_text_width(foot, foot_st.scale);
    font_draw_text(g, (GFX_W - fw) / 2,
                   GFX_H - UI_FOOTER_H + (UI_FOOTER_H - font_cell_px(foot_st.scale)) / 2, foot,
                   &foot_st, 0);
}

void ui_jump_draw(gfx_t *g, int pct)
{
    gfx_clear(g, EPD_COLOR_WHITE);
    draw_header(g, "跳转进度", NULL);

    font_style_t big, hint;
    style_bw(&big, ui_font(UI_PX_TITLE, 3));
    style_bw(&hint, ui_font(UI_PX_META, 2));
    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", pct);
    int y = UI_HEADER_H + 88;
    font_draw_text(g, UI_MARGIN_X, y, buf, &big, 0);
    y += font_cell_px(big.scale) + 72;
    font_draw_text(g, UI_MARGIN_X, y, "左右调 确认跳", &hint, 0);
    y += font_cell_px(hint.scale) + 20;
    font_draw_text(g, UI_MARGIN_X, y, "长按左返回", &hint, 0);
}
