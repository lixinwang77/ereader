/* 传书 screen drawing (private to the ui component; also built by test_host). */
#pragma once

#include "gfx.h"
#include "transfer.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Draw the whole 传书 screen into g (portrait 552×768). sta_count > 0 = 已连接. */
void ui_transfer_render(gfx_t *g, const transfer_ap_info_t *ap, int sta_count);

/** Draw only the status badge in the header (等待连接 / 已连接); returns its rect. */
void ui_transfer_draw_badge(gfx_t *g, int sta_count, int *out_x, int *out_y, int *out_w,
                            int *out_h);

#ifdef __cplusplus
}
#endif
