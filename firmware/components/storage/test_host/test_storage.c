/*
 * Host tests for storage.c on the internal "storage" folder (no microSD):
 * progress files, where the reading settings live, upload limits and book titles.
 *
 *   make -C firmware/components/storage/test_host
 *
 * The mount points are folders under tmp_storage_test/ (see the Makefile).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "storage.h"

static int g_checks, g_failed;
static const char *g_test;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] CHECK(%s) failed\n", __FILE__, __LINE__, g_test, #cond);   \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        long long a_ = (long long)(a), b_ = (long long)(b);                                        \
        g_checks++;                                                                                \
        if (a_ != b_) {                                                                            \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] %s == %s failed: %lld != %lld\n", __FILE__, __LINE__,      \
                    g_test, #a, #b, a_, b_);                                                       \
        }                                                                                          \
    } while (0)

#define RUN(fn)                                                                                    \
    do {                                                                                           \
        g_test = #fn;                                                                              \
        int before_ = g_failed;                                                                    \
        fn();                                                                                      \
        printf("%s %s\n", g_failed == before_ ? "ok  " : "FAIL", #fn);                             \
    } while (0)

#define BOOKS LFS_BOOKS_BASE "/books"

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* Minimal valid .ebk (same layout as the 传书 page writes). */
static void write_ebk(const char *id, const char *title, const char *text)
{
    char path[200];
    snprintf(path, sizeof(path), "%s/%s.ebk", BOOKS, id);
    FILE *f = fopen(path, "wb");
    uint16_t version = 1, flags = 0, tl = (uint16_t)strlen(title), al = 0;
    uint32_t len = (uint32_t)strlen(text);
    uint32_t text_off = 4 + 2 + 2 + 2 + tl + 2 + 20;
    uint32_t hdr[5] = {0, text_off, text_off, len, 0};
    fwrite("EBK1", 1, 4, f);
    fwrite(&version, 2, 1, f);
    fwrite(&flags, 2, 1, f);
    fwrite(&tl, 2, 1, f);
    fwrite(title, 1, tl, f);
    fwrite(&al, 2, 1, f);
    fwrite(hdr, 4, 5, f);
    fwrite(text, 1, len, f);
    fclose(f);
}

static void test_init(void)
{
    CHECK_EQ(storage_init(), ESP_OK);
    CHECK(strcmp(storage_books_dir(), BOOKS) == 0);
}

/* The 传书 page (or a book deleted while open) must not leave a progress file behind
 * for a book that is not there. */
static void test_progress_needs_the_book(void)
{
    CHECK_EQ(storage_save_progress("nobook-1234", 100), ESP_ERR_NOT_FOUND);
    CHECK(!exists(BOOKS "/nobook-1234.progress"));

    write_ebk("book-0001", "书", "正文");
    CHECK_EQ(storage_save_progress("book-0001", 3), ESP_OK);
    uint32_t off = 0;
    CHECK_EQ(storage_load_progress("book-0001", &off), ESP_OK);
    CHECK_EQ(off, 3);
}

/* Reading settings live in internal storage, not next to the books (on a card they
 * changed whenever the card came out); an old copy next to the books is moved once. */
static void test_settings_in_internal_storage(void)
{
    const uint8_t old[3] = {40, 8, 50};
    FILE *f = fopen(BOOKS "/read_settings.bin", "wb");
    fwrite(old, 1, sizeof(old), f);
    fclose(f);

    storage_read_settings_t s;
    CHECK_EQ(storage_load_read_settings(&s), ESP_OK);
    CHECK_EQ(s.font_scale, 40);
    CHECK_EQ(s.line_extra, 8);
    CHECK_EQ(s.clean_every, 50);
    CHECK(exists(LFS_BOOKS_BASE "/read_settings.bin"));

    s.font_scale = 32;
    CHECK_EQ(storage_save_read_settings(&s), ESP_OK);
    storage_read_settings_t back;
    CHECK_EQ(storage_load_read_settings(&back), ESP_OK);
    CHECK_EQ(back.font_scale, 32);
    /* the copy next to the books is not where saves go any more */
    f = fopen(BOOKS "/read_settings.bin", "rb");
    uint8_t b0 = 0;
    CHECK(f && fread(&b0, 1, 1, f) == 1 && b0 == 40);
    if (f) {
        fclose(f);
    }
}

/* Over 16 MB says "too large", not a generic bad request. */
static void test_upload_too_large(void)
{
    CHECK_EQ(storage_upload_begin("big-0001", 16u * 1024u * 1024u + 1u, 0, "大"), ESP_ERR_INVALID_SIZE);
    CHECK_EQ(storage_upload_begin("big-0001", 0, 0, "大"), ESP_ERR_INVALID_ARG);
}

/* Never upload over a book that is already there. */
static void test_upload_never_replaces(void)
{
    write_ebk("dup-0001", "旧书", "旧");
    CHECK_EQ(storage_upload_begin("dup-0001", 10, 0, "新书"), ESP_ERR_INVALID_STATE);
}

/* A title longer than the shelf's buffer is cut before a whole character. */
static void test_long_title_whole_chars(void)
{
    char title[200] = "";
    for (int i = 0; i < 60; i++) {
        strcat(title, "字"); /* 180 bytes; the 127-byte buffer ends mid-character */
    }
    write_ebk("long-0001", title, "正文");
    storage_book_info_t b;
    CHECK_EQ(storage_book_info("long-0001", &b), ESP_OK);
    size_t n = strlen(b.title);
    CHECK(n > 0 && n < STORAGE_TITLE_MAX);
    CHECK_EQ(n % 3, 0);
    CHECK(strncmp(b.title, title, n) == 0);
}

static void test_utf8_fit(void)
{
    CHECK_EQ(storage_utf8_fit("ab", 2), 2);
    CHECK_EQ(storage_utf8_fit("a\xe5\xad", 3), 1);         /* cut inside 字 */
    CHECK_EQ(storage_utf8_fit("a\xe5\xad\x97", 4), 4);     /* whole 字 */
    CHECK_EQ(storage_utf8_fit("\xf0\x9f\x98", 3), 0);      /* cut inside an emoji */
}

int main(void)
{
    RUN(test_init);
    RUN(test_progress_needs_the_book);
    RUN(test_settings_in_internal_storage);
    RUN(test_upload_too_large);
    RUN(test_upload_never_replaces);
    RUN(test_long_title_whole_chars);
    RUN(test_utf8_fit);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
