/*
 * Font files uploaded from the 传书 page (font_file.c): header and length checks,
 * listing, installing a checked upload over the old font, and cleanup of partials.
 *   make -C firmware/components/storage/test_host
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "font_file.h"

static int s_failures;
static int s_checks;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        s_checks++;                                                        \
        if (!(cond)) {                                                     \
            fprintf(stderr, "  FAIL %s:%d: ", __FILE__, __LINE__);         \
            fprintf(stderr, __VA_ARGS__);                                  \
            fprintf(stderr, "\n");                                         \
            s_failures++;                                                  \
        }                                                                  \
    } while (0)

static char s_dir[64];

static void put_u16(uint8_t *p, unsigned v)
{
    p[0] = v & 0xff;
    p[1] = (v >> 8) & 0xff;
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = v & 0xff;
    p[1] = (v >> 8) & 0xff;
    p[2] = (v >> 16) & 0xff;
    p[3] = (v >> 24) & 0xff;
}

/* An EFN1 file in memory: count glyphs from first_cp upward (step 1, or the given order). */
static uint8_t *make_font(int px, uint32_t count, const uint32_t *cps, size_t *len)
{
    int rb = (px + 7) / 8;
    *len = 16 + (size_t)count * 4 + (size_t)count * rb * px;
    uint8_t *b = calloc(1, *len);
    memcpy(b, "EFN1", 4);
    put_u16(b + 4, (unsigned)px);
    put_u16(b + 6, (unsigned)rb);
    put_u32(b + 8, count);
    for (uint32_t i = 0; i < count; i++) {
        put_u32(b + 16 + i * 4, cps ? cps[i] : 0x4e00 + i);
    }
    for (size_t i = 16 + (size_t)count * 4; i < *len; i++) {
        b[i] = (uint8_t)(i * 7);
    }
    return b;
}

static void write_file(const char *name, const uint8_t *data, size_t len)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", s_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(2);
    }
    fwrite(data, 1, len, f);
    fclose(f);
}

static void write_font(const char *name, int px, uint32_t count)
{
    size_t len;
    uint8_t *b = make_font(px, count, NULL, &len);
    write_file(name, b, len);
    free(b);
}

static bool exists(const char *name)
{
    char path[160];
    struct stat st;
    snprintf(path, sizeof(path), "%s/%s", s_dir, name);
    return stat(path, &st) == 0;
}

static uint32_t glyphs_of(const char *name, int px)
{
    char path[160];
    uint32_t g = 0;
    snprintf(path, sizeof(path), "%s/%s", s_dir, name);
    return font_file_check(path, px, &g) == FONT_FILE_OK ? g : 0;
}

static void clear_dir(void)
{
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -f '%s'/*", s_dir);
    if (system(cmd) != 0) {
        exit(2);
    }
}

static void test_header(void)
{
    size_t len;
    uint32_t g = 99;
    uint8_t *b = make_font(36, 10, NULL, &len);
    CHECK(font_file_check_header(b, len, 36, &g) == FONT_FILE_OK && g == 10, "good header");
    CHECK(font_file_check_header(b, len, 32, &g) == FONT_FILE_ERR_PX && g == 0,
          "f32.bin holding a 36 px font is refused");
    CHECK(font_file_check_header(b, len - 1, 36, NULL) == FONT_FILE_ERR_SIZE, "one byte short");
    CHECK(font_file_check_header(b, len + 1, 36, NULL) == FONT_FILE_ERR_SIZE, "one byte long");
    CHECK(font_file_check_header(b, 10, 36, NULL) == FONT_FILE_ERR_SIZE, "shorter than a header");

    uint8_t h[16];
    memcpy(h, b, 16);
    h[0] = 'X';
    CHECK(font_file_check_header(h, len, 36, NULL) == FONT_FILE_ERR_MAGIC, "bad magic");
    memcpy(h, b, 16);
    put_u16(h + 6, 4);
    CHECK(font_file_check_header(h, len, 36, NULL) == FONT_FILE_ERR_PX, "wrong row bytes");
    memcpy(h, b, 16);
    put_u32(h + 8, 0);
    CHECK(font_file_check_header(h, 16, 36, NULL) == FONT_FILE_ERR_SIZE, "no glyphs");
    memcpy(h, b, 16);
    put_u32(h + 8, FONT_FILE_GLYPHS_MAX + 1);
    CHECK(font_file_check_header(h, len, 36, NULL) == FONT_FILE_ERR_SIZE, "too many glyphs");
    free(b);

    b = make_font(70, 1, NULL, &len);
    CHECK(font_file_check_header(b, len, 70, NULL) == FONT_FILE_ERR_PX, "70 px is past font.c's limit");
    free(b);
    b = make_font(8, 3, NULL, &len);
    CHECK(font_file_check_header(b, len, 8, NULL) == FONT_FILE_OK, "8 px (smallest) ok");
    free(b);
}

static void test_whole_file(void)
{
    clear_dir();
    uint32_t sorted[] = {0x20, 0x41, 0x4e00, 0x9fa5};
    uint32_t dup[] = {0x20, 0x41, 0x41, 0x9fa5};
    uint32_t back[] = {0x20, 0x4e00, 0x41, 0x9fa5};
    size_t len;
    uint8_t *b = make_font(24, 4, sorted, &len);
    write_file("f24.bin", b, len);
    free(b);
    b = make_font(24, 4, dup, &len);
    write_file("dup.bin", b, len);
    free(b);
    b = make_font(24, 4, back, &len);
    write_file("back.bin", b, len);
    /* truncated copy: header says 4 glyphs, bitmaps cut short */
    write_file("short.bin", b, len - 5);
    free(b);

    char path[160];
    snprintf(path, sizeof(path), "%s/f24.bin", s_dir);
    uint32_t g = 0;
    CHECK(font_file_check(path, 24, &g) == FONT_FILE_OK && g == 4, "sorted file ok");
    snprintf(path, sizeof(path), "%s/dup.bin", s_dir);
    CHECK(font_file_check(path, 24, NULL) == FONT_FILE_ERR_ORDER, "duplicate code point");
    snprintf(path, sizeof(path), "%s/back.bin", s_dir);
    CHECK(font_file_check(path, 24, NULL) == FONT_FILE_ERR_ORDER, "code points out of order");
    snprintf(path, sizeof(path), "%s/short.bin", s_dir);
    CHECK(font_file_check(path, 24, NULL) == FONT_FILE_ERR_SIZE, "truncated file");
    snprintf(path, sizeof(path), "%s/missing.bin", s_dir);
    CHECK(font_file_check(path, 24, NULL) == FONT_FILE_ERR_IO, "missing file");
}

static void test_names(void)
{
    CHECK(font_file_px_from_name("f36.bin", ".bin") == 36, "f36.bin");
    CHECK(font_file_px_from_name("f8.bin", ".bin") == 8, "f8.bin");
    CHECK(font_file_px_from_name("f64.new", ".new") == 64, "f64.new");
    CHECK(font_file_px_from_name("f7.bin", ".bin") == -1, "7 px too small");
    CHECK(font_file_px_from_name("f65.bin", ".bin") == -1, "65 px too large");
    CHECK(font_file_px_from_name("f036.bin", ".bin") == -1, "leading zero");
    CHECK(font_file_px_from_name("f09.bin", ".bin") == -1, "leading zero, 2 digits");
    CHECK(font_file_px_from_name("f.bin", ".bin") == -1, "no digits");
    CHECK(font_file_px_from_name("fx6.bin", ".bin") == -1, "not a digit");
    CHECK(font_file_px_from_name("F36.bin", ".bin") == -1, "capital F");
    CHECK(font_file_px_from_name("f36.bin.new", ".new") == -1, "f36.bin.new");
    CHECK(font_file_px_from_name("f36.bin", ".new") == -1, "other extension");
    CHECK(font_file_px_from_name("read_settings.bin", ".bin") == -1, "settings file");
    char p[16];
    CHECK(font_file_path(p, sizeof(p), "/a", 36, ".bin") && !strcmp(p, "/a/f36.bin"), "path");
    CHECK(!font_file_path(p, 8, "/abcdef", 36, ".bin"), "path does not fit");
}

static void test_install_and_list(void)
{
    clear_dir();
    /* 36 px: old font replaced by a checked upload */
    write_font("f36.bin", 36, 2);
    write_font("f36.new", 36, 3);
    /* 40 px: first install, no old file */
    write_font("f40.new", 40, 5);
    /* 32 px: damaged upload must not replace the good font */
    write_font("f32.bin", 32, 7);
    write_font("f32.new", 32, 7);
    {
        char path[160];
        snprintf(path, sizeof(path), "%s/f32.new", s_dir);
        if (truncate(path, 100) != 0) {
            exit(2);
        }
    }
    /* 24 px: wrong size inside (a 32 px font named f24) → never listed */
    write_font("f24.bin", 32, 4);
    write_font("notes.txt", 36, 1);

    font_file_info_t info[8];
    size_t n = font_file_list(s_dir, info, 8);
    CHECK(n == 3, "listed %zu fonts before install (want 32, 36, 40)", n);
    CHECK(n >= 3 && info[0].px == 32 && !info[0].pending && info[0].glyphs == 7,
          "32 px: the good installed file (damaged upload ignored)");
    CHECK(n >= 3 && info[1].px == 36 && info[1].pending && info[1].glyphs == 3,
          "36 px: the pending upload stands in for the old file");
    CHECK(n >= 3 && info[2].px == 40 && info[2].pending, "40 px pending");
    CHECK(font_file_list(s_dir, info, 1) == 3 && info[0].px == 32, "max 1 still counts all");

    int done = font_file_install_pending(s_dir);
    CHECK(done == 2, "installed %d (want 2)", done);
    CHECK(!exists("f36.new") && glyphs_of("f36.bin", 36) == 3, "36 px replaced");
    CHECK(!exists("f40.new") && glyphs_of("f40.bin", 40) == 5, "40 px installed");
    CHECK(!exists("f32.new") && glyphs_of("f32.bin", 32) == 7, "damaged 32 px upload dropped, old kept");
    CHECK(font_file_install_pending(s_dir) == 0, "nothing left to install");

    n = font_file_list(s_dir, info, 8);
    CHECK(n == 3 && !info[0].pending && !info[1].pending && !info[2].pending, "all installed");
    CHECK(font_file_list("/nonexistent-dir-for-test", info, 8) == 0, "missing dir lists nothing");
}

static void test_cleanup(void)
{
    clear_dir();
    write_font("f36.bin", 36, 1);
    write_font("f36.part", 36, 1);
    write_font("f36.upl", 36, 1);
    write_font("f40.new", 40, 1);
    write_font("book.part", 36, 1);
    CHECK(font_file_cleanup_partials(s_dir) == 2, "removed 2 partial files");
    CHECK(exists("f36.bin") && exists("f40.new") && exists("book.part") &&
              !exists("f36.part") && !exists("f36.upl"),
          "only f*.part / f*.upl removed");
}

int main(void)
{
    snprintf(s_dir, sizeof(s_dir), "/tmp/test_font_file.XXXXXX");
    if (!mkdtemp(s_dir)) {
        perror("mkdtemp");
        return 2;
    }
    test_header();
    test_whole_file();
    test_names();
    test_install_and_list();
    test_cleanup();
    clear_dir();
    rmdir(s_dir);
    printf("font_file: %d checks, %d failed\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
