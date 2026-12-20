#pragma once
/*
 * Native font files ("EFN1", docs/字体.md §4) in the storage partition's fonts folder,
 * kept free of ESP-IDF so the host tests can drive them (test_host/test_font_file.c).
 *
 * Installing from the 传书 page (/api/fonts/<px>/begin|chunk|commit): the upload lands
 * in f<px>.part next to the fonts, commit checks it (font_file_check) and renames it to
 * f<px>.new. The font module may have f<px>.bin open, and LittleFS refuses to delete or
 * replace an open file, so the UI task first closes every font (font_ext_reset) and then
 * calls font_file_install_pending(), which moves each valid f<px>.new over f<px>.bin.
 * storage_init() does the same once at boot, before any font is opened.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Same limits as font.c (FONT_EXT_MIN_PX, EXT_MAX_PX, glyph count). */
#define FONT_FILE_PX_MIN     8
#define FONT_FILE_PX_MAX     64
#define FONT_FILE_GLYPHS_MAX 70000
#define FONT_FILE_HDR_BYTES  16

#define FONT_FILE_EXT     ".bin"
#define FONT_FILE_NEW_EXT ".new"  /* checked upload waiting for the UI task to install it */
#define FONT_FILE_PART_EXT ".part" /* upload in progress */
#define FONT_FILE_META_EXT ".upl"  /* upload size + CRC */

typedef enum {
    FONT_FILE_OK = 0,
    FONT_FILE_ERR_IO,    /* cannot open / read */
    FONT_FILE_ERR_MAGIC, /* not "EFN1" */
    FONT_FILE_ERR_PX,    /* pixel size in the header is not the one asked for, or bad row bytes */
    FONT_FILE_ERR_SIZE,  /* file length does not match the glyph count, or count out of range */
    FONT_FILE_ERR_ORDER, /* code points not strictly ascending (font.c binary-searches them) */
} font_file_err_t;

/** Check a 16-byte EFN1 header against the expected px and the file's length. */
font_file_err_t font_file_check_header(const uint8_t *hdr, size_t file_size, int px,
                                       uint32_t *glyphs_out);

/** Header + length + code point order of a whole file. */
font_file_err_t font_file_check(const char *path, int px, uint32_t *glyphs_out);

/** "f36.bin" with ext ".bin" → 36; anything else (or px out of range) → -1. */
int font_file_px_from_name(const char *name, const char *ext);

/** "<dir>/f<px><ext>"; false if it does not fit. */
bool font_file_path(char *buf, size_t len, const char *dir, int px, const char *ext);

typedef struct {
    int px;
    uint32_t glyphs;
    size_t bytes;
    bool pending; /* only f<px>.new so far (installed at the next UI tick or boot) */
} font_file_info_t;

/**
 * Valid font files in dir, smallest px first. A pending f<px>.new stands in for
 * f<px>.bin (it replaces it soon). Returns the number found (may exceed max; only
 * max are written).
 */
size_t font_file_list(const char *dir, font_file_info_t *out, size_t max);

/**
 * Move every valid f<px>.new over f<px>.bin; delete invalid ones. No font file may be
 * open. Returns how many were installed.
 */
int font_file_install_pending(const char *dir);

/** Delete unfinished uploads (f*.part / f*.upl). Returns how many files were removed. */
int font_file_cleanup_partials(const char *dir);

#ifdef __cplusplus
}
#endif
