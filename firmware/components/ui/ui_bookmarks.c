#include "ui_bookmarks.h"

#include <string.h>

ui_bm_add_t ui_bm_add(uint32_t *bm, size_t *count, size_t max, uint32_t off)
{
    size_t i = 0;
    while (i < *count && bm[i] < off) {
        i++;
    }
    if (i < *count && bm[i] == off) {
        return UI_BM_ALREADY;
    }
    if (*count >= max) {
        return UI_BM_FULL;
    }
    memmove(&bm[i + 1], &bm[i], (*count - i) * sizeof(uint32_t));
    bm[i] = off;
    (*count)++;
    return UI_BM_ADDED;
}

void ui_bm_remove(uint32_t *bm, size_t *count, size_t i)
{
    if (i >= *count) {
        return;
    }
    memmove(&bm[i], &bm[i + 1], (*count - i - 1) * sizeof(uint32_t));
    (*count)--;
}

bool ui_bm_long_press(int *armed, int row)
{
    if (row <= 0) {
        *armed = -1;
        return false;
    }
    if (*armed == row) {
        *armed = -1;
        return true;
    }
    *armed = row;
    return false;
}
