/*
 * 传书 screen (portrait 552×768).
 *
 *   传书                         ┌等待连接┐   (已连接: white on solid black)
 *   ────────────────────────────────────
 *   ① 手机连接 Wi-Fi
 *        名称  EReader-DBG
 *        密码  33355555
 *   ② 浏览器打开网址
 *        http://192.168.7.1/
 *              ┌╌╌╌╌╌╌╌╌╌┐
 *              ╎ URL QR  ╎
 *              └╌╌╌╌╌╌╌╌╌┘
 *            也可以扫码打开网址
 *
 *   手机提示“此网络无法上网”时，
 *   请选择保持连接。
 *   ────────────────────────────────────
 *   按任意键退出            5 分钟无操作关闭
 *
 * Every line is drawn with max_x = right margin, so nothing can run off the
 * screen; components/ui/test_host checks the layout with and without the
 * native font files.
 */
#include "ui_transfer.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "font.h"
#include "ui_layout.h"

#define XFER_RIGHT        (GFX_W - UI_MARGIN_X)
#define XFER_FOOTER_TOP   (GFX_H - UI_FOOTER_H)
#define XFER_BADGE_PAD_X  10
#define XFER_BADGE_PAD_Y  6
#define XFER_BADGE_BORDER 3 /* thin lines fade on this panel */
#define XFER_STEP_INDENT  40 /* rows under a step heading line up after 「① 」 */
#define XFER_LABEL_GAP    20
#define XFER_SECTION_GAP  28
#define XFER_QR_PAD       12 /* white quiet zone inside the dashed box */
#define XFER_QR_MODULE_MAX 7
#define XFER_QR_MODULE_MIN 4

static const char *status_label(int sta_count)
{
    return sta_count > 0 ? "已连接" : "等待连接";
}

/*
 * Black and white only: the screen goes out with the fast waveform, which
 * does not drive yellow (the old yellow badge showed as bare text). 等待连接 is
 * black text in a black frame, 已连接 white text on solid black.
 */
void ui_transfer_draw_badge(gfx_t *g, int sta_count, int *out_x, int *out_y, int *out_w,
                            int *out_h)
{
    const bool connected = sta_count > 0;
    font_style_t st;
    font_style_default(&st);
    st.scale = ui_font(UI_PX_META, 2);
    st.fg = connected ? EPD_COLOR_WHITE : EPD_COLOR_BLACK;
    st.bg = connected ? EPD_COLOR_BLACK : EPD_COLOR_WHITE;
    st.opaque = true;

    const char *label = status_label(sta_count);
    int bw = font_text_width(label, st.scale) + 2 * XFER_BADGE_PAD_X;
    int bh = font_cell_px(st.scale) + 2 * XFER_BADGE_PAD_Y;
    int bx = XFER_RIGHT - bw;
    int by = (UI_HEADER_H - bh) / 2;

    gfx_fill_rect(g, bx, by, bw, bh, st.bg);
    if (!connected) {
        for (int i = 0; i < XFER_BADGE_BORDER; i++) {
            gfx_draw_rect(g, bx + i, by + i, bw - 2 * i, bh - 2 * i, EPD_COLOR_BLACK);
        }
    }
    font_draw_text(g, bx + XFER_BADGE_PAD_X, by + XFER_BADGE_PAD_Y, label, &st, XFER_RIGHT);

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

/* Glyphs sit on a baseline 0.88 × cell below the cell top (docs/字体.md), so a
 * smaller label next to a bigger value moves down by the difference. */
static int baseline_shift(int big_cell, int small_cell)
{
    return (big_cell - small_cell) * 88 / 100;
}

/* Label + value on one row; returns the row height. */
static int draw_field(gfx_t *g, int x, int y, const char *label, const char *value,
                      const font_style_t *lab, const font_style_t *val)
{
    int lc = font_cell_px(lab->scale);
    int vc = font_cell_px(val->scale);
    int value_x = x + font_text_width("名称", lab->scale) + XFER_LABEL_GAP;
    font_draw_text(g, x, y + baseline_shift(vc, lc), label, lab, XFER_RIGHT);
    font_draw_text(g, value_x, y, value, val, XFER_RIGHT);
    return vc > lc ? vc : lc;
}

/* Side of a version-v QR code in modules; v = smallest that holds n bytes
 * (byte mode, ECC low, as gfx_draw_qrcode encodes). */
static int qr_modules_for(size_t n)
{
    static const int cap_low[] = {17, 32, 53, 78, 106, 134, 154, 192};
    for (int v = 1; v <= 8; v++) {
        if (n <= (size_t)cap_low[v - 1]) {
            return 17 + 4 * v;
        }
    }
    return 17 + 4 * 8;
}

void ui_transfer_render(gfx_t *g, const transfer_ap_info_t *ap, int sta_count)
{
    gfx_clear(g, EPD_COLOR_WHITE);

    /* Header */
    font_style_t title;
    font_style_default(&title);
    title.scale = ui_font(UI_PX_TITLE, 2);
    font_draw_text(g, UI_MARGIN_X, (UI_HEADER_H - font_cell_px(title.scale)) / 2, "传书",
                   &title, XFER_RIGHT);
    ui_transfer_draw_badge(g, sta_count, NULL, NULL, NULL, NULL);
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 2, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    gfx_draw_hline(g, UI_MARGIN_X, UI_HEADER_H - 1, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);

    font_style_t head, lab, val, small;
    font_style_default(&head);
    head.scale = ui_font(UI_PX_META, 2);
    font_style_default(&lab);
    lab.scale = ui_font(UI_PX_META, 2);
    font_style_default(&val);
    val.scale = ui_font(UI_PX_ITEM, 2);
    font_style_default(&small);
    small.scale = ui_font(UI_PX_SMALL, 2);
    const int head_h = font_cell_px(head.scale);
    const int small_h = font_cell_px(small.scale);
    const int row_x = UI_MARGIN_X + XFER_STEP_INDENT;

    /* ① Wi-Fi name and password */
    int y = UI_HEADER_H + XFER_SECTION_GAP;
    font_draw_text(g, UI_MARGIN_X, y, "① 手机连接 Wi-Fi", &head, XFER_RIGHT);
    y += head_h + 14;
    y += draw_field(g, row_x, y, "名称", ap->ssid, &lab, &val) + 10;
    y += draw_field(g, row_x, y, "密码", ap->password, &lab, &val);

    /* ② Address */
    y += XFER_SECTION_GAP;
    font_draw_text(g, UI_MARGIN_X, y, "② 浏览器打开网址", &head, XFER_RIGHT);
    y += head_h + 14;
    char url[48];
    snprintf(url, sizeof(url), "http://%s/", ap->ip);
    font_draw_text(g, row_x, y, url, &val, XFER_RIGHT);
    y += font_cell_px(val.scale) + 20;

    /* Tip and footer are anchored to the bottom; the URL QR takes the space in between. */
    const int tip_gap = 6;
    const int tip_y = XFER_FOOTER_TOP - 16 - 2 * small_h - tip_gap;
    const int cap_gap = 8;
    const int qr_bottom_limit = tip_y - 16 - small_h - cap_gap; /* box bottom */
    const int n = qr_modules_for(strlen(url));
    int module = XFER_QR_MODULE_MAX;
    while (module > XFER_QR_MODULE_MIN && y + n * module + 2 * XFER_QR_PAD > qr_bottom_limit) {
        module--;
    }
    const int box = n * module + 2 * XFER_QR_PAD;
    const int box_x = (GFX_W - box) / 2;
    gfx_draw_dashed_rect(g, box_x, y, box, box, EPD_COLOR_BLACK, 6, 4);
    if (gfx_draw_qrcode(g, box_x + XFER_QR_PAD, y + XFER_QR_PAD, module, url) < 0) {
        const char *ph = "[网址二维码]";
        font_draw_text(g, box_x + (box - font_text_width(ph, small.scale)) / 2,
                       y + (box - small_h) / 2, ph, &small, XFER_RIGHT);
    }
    y += box + cap_gap;
    const char *cap = "也可以扫码打开网址";
    font_draw_text(g, (GFX_W - font_text_width(cap, small.scale)) / 2, y, cap, &small,
                   XFER_RIGHT);

    /* Two lines: one does not fit across the screen. */
    font_draw_text(g, UI_MARGIN_X, tip_y, "手机提示“此网络无法上网”时，", &small, XFER_RIGHT);
    font_draw_text(g, UI_MARGIN_X, tip_y + small_h + tip_gap, "请选择保持连接。", &small,
                   XFER_RIGHT);

    /* Footer */
    gfx_draw_hline(g, UI_MARGIN_X, XFER_FOOTER_TOP, GFX_W - 2 * UI_MARGIN_X, EPD_COLOR_BLACK);
    int fy = XFER_FOOTER_TOP + (UI_FOOTER_H - small_h) / 2 + 1;
    font_draw_text(g, UI_MARGIN_X, fy, "按任意键退出", &small, XFER_RIGHT);
    font_draw_text_right(g, XFER_RIGHT, fy, "5 分钟无操作关闭", &small);
}
