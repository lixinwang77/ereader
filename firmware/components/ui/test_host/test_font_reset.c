/*
 * font_ext_reset() is what the reader calls when the microSD card is pulled or put
 * back (fonts may live in /sdcard/fonts): a size that was missing is found once the
 * file appears, and a font whose file went away is no longer used.
 *   make -C firmware/components/ui/test_host
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "font.h"

static int g_checks, g_failed;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(c)) {                                                                                \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d CHECK(%s) failed\n", __FILE__, __LINE__, #c);                   \
        }                                                                                          \
    } while (0)

/* EFN1 file with one glyph (字), px × px all ink. */
static void write_font(int px)
{
    char path[32];
    snprintf(path, sizeof(path), "fonts/f%d.bin", px);
    FILE *f = fopen(path, "wb");
    uint16_t p16 = (uint16_t)px, rb = (uint16_t)((px + 7) / 8);
    uint32_t count = 1, reserved = 0, cp = 0x5B57;
    fwrite("EFN1", 1, 4, f);
    fwrite(&p16, 2, 1, f);
    fwrite(&rb, 2, 1, f);
    fwrite(&count, 4, 1, f);
    fwrite(&reserved, 4, 1, f);
    fwrite(&cp, 4, 1, f);
    for (int i = 0; i < rb * px; i++) {
        fputc(0xFF, f);
    }
    fclose(f);
}

int main(void)
{
    char dir[] = "/tmp/font-reset-XXXXXX";
    if (!mkdtemp(dir) || chdir(dir) != 0 || mkdir("fonts", 0755) != 0) {
        perror("setup");
        return 2;
    }

    /* Card without fonts: 36 px is missing, and stays "missing" until a reset. */
    CHECK(!font_ext_available(36));
    write_font(36);
    CHECK(!font_ext_available(36));
    font_ext_reset(); /* card put back with the font on it */
    CHECK(font_ext_available(36));
    CHECK(font_cell_px(36) == 36); /* opens the file and keeps it open */

    /* Card pulled: after the reset the gone file is not used any more. */
    unlink("fonts/f36.bin");
    font_ext_reset();
    CHECK(!font_ext_available(36));
    CHECK(font_cell_px(36) != 36); /* built-in fallback */

    rmdir("fonts");
    if (chdir("/") == 0) {
        rmdir(dir);
    }
    printf("font reset: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
