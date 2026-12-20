/* Host tests for ui_bookmarks.c: make -C firmware/components/ui/test_host */
#include <stdio.h>

#include "ui_bookmarks.h"

static int g_checks, g_failed;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(c)) {                                                                                \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d CHECK(%s) failed\n", __FILE__, __LINE__, #c);                   \
        }                                                                                          \
    } while (0)

int main(void)
{
    uint32_t bm[4];
    size_t n = 0;

    /* Added in any order, kept in book order; a duplicate is not added twice. */
    CHECK(ui_bm_add(bm, &n, 4, 300) == UI_BM_ADDED);
    CHECK(ui_bm_add(bm, &n, 4, 100) == UI_BM_ADDED);
    CHECK(ui_bm_add(bm, &n, 4, 200) == UI_BM_ADDED);
    CHECK(ui_bm_add(bm, &n, 4, 200) == UI_BM_ALREADY);
    CHECK(n == 3 && bm[0] == 100 && bm[1] == 200 && bm[2] == 300);

    /* Full: refused, nothing silently dropped (it used to drop the first one). */
    CHECK(ui_bm_add(bm, &n, 4, 50) == UI_BM_ADDED);
    CHECK(ui_bm_add(bm, &n, 4, 400) == UI_BM_FULL);
    CHECK(n == 4 && bm[0] == 50 && bm[3] == 300);

    ui_bm_remove(bm, &n, 0);
    ui_bm_remove(bm, &n, 9); /* out of range: nothing */
    CHECK(n == 3 && bm[0] == 100);
    CHECK(ui_bm_add(bm, &n, 4, 400) == UI_BM_ADDED);
    CHECK(n == 4 && bm[3] == 400);

    /* Delete needs two long presses on the same row; another row re-arms, the add row
     * never deletes. */
    int armed = -1;
    CHECK(!ui_bm_long_press(&armed, 2) && armed == 2);
    CHECK(!ui_bm_long_press(&armed, 3) && armed == 3);
    CHECK(ui_bm_long_press(&armed, 3) && armed == -1);
    CHECK(!ui_bm_long_press(&armed, 0) && armed == -1);
    CHECK(!ui_bm_long_press(&armed, 0) && armed == -1);

    printf("bookmarks: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
