/* Screen metrics and font sizes shared by ui.c and ui_transfer.c (private to the ui component). */
#pragma once

#include "font.h"

/* Design metrics (墨水屏阅读器 UI 设计稿 · 书架) */
#define UI_MARGIN_X 24
#define UI_HEADER_H 72
#define UI_FOOTER_H 44
#define UI_ROW_H    64 /* list and menu rows */

/* Native font sizes for the bookshelf and transfer screens. */
#define UI_PX_TITLE 40 /* screen titles: 书架, 传书 */
#define UI_PX_ITEM  36 /* book titles in the list; 传书 Wi-Fi name / password / address */
#define UI_PX_META  32 /* progress, counts, 传书 step headings and labels */
#define UI_PX_SMALL 24 /* footers, captions, tips */

/* Style scale for a native size, or the built-in 16 px font × fallback when
 * the font file is missing. */
static inline int ui_font(int px, int fallback_scale)
{
    return font_ext_available(px) ? px : fallback_scale;
}
