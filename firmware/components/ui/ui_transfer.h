/* 传书 screen drawing (private to the ui component; also built by test_host). */
#pragma once

#include "gfx.h"
#include "transfer.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Draw the whole 传书 screen into g (portrait 552×768). sta_count > 0 = 已连接. */
void ui_transfer_render(gfx_t *g, const transfer_ap_info_t *ap, int sta_count);

/** Draw only the yellow status badge in the header; returns its rect. */
void ui_transfer_draw_badge(gfx_t *g, int sta_count, int *out_x, int *out_y, int *out_w,
                            int *out_h);

/**
 * Header strip that holds the badge, for clearing and partial refresh when the
 * status changes (covers both badge widths; x, y, h are multiples of 4).
 */
void ui_transfer_badge_area(int *out_x, int *out_y, int *out_w, int *out_h);

#ifdef __cplusplus
}
#endif
