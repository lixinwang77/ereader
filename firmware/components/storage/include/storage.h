#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_BOOK_ID_MAX 64
#define STORAGE_TITLE_MAX   128

/**
 * Length of the first `n` bytes of `s` without a cut UTF-8 character at the end (a
 * title read into a fixed buffer must not end in half a character).
 */
static inline size_t storage_utf8_fit(const char *s, size_t n)
{
    size_t i = n;
    size_t back = 0;
    while (i > 0 && back < 4 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) {
        i--;
        back++;
    }
    if (i == 0) {
        return n; /* not UTF-8 anyway: leave it */
    }
    unsigned char lead = (unsigned char)s[i - 1];
    size_t need = lead < 0x80 ? 1 : (lead >= 0xF0 ? 4 : (lead >= 0xE0 ? 3 : (lead >= 0xC0 ? 2 : 1)));
    return (back + 1 >= need) ? n : i - 1;
}

typedef struct {
    char id[STORAGE_BOOK_ID_MAX];
    char title[STORAGE_TITLE_MAX];
    size_t size;
    uint32_t progress_pct;    /* 0 only when never read; any saved progress is >= 1 */
    uint32_t progress_offset; /* saved text offset (0 = none) */
    uint32_t text_len;
} storage_book_info_t;

typedef struct {
    const char *backend; /* "sd" or "littlefs" */
    const char *books_dir;
    const char *web_dir;
    size_t free_bytes;
    size_t total_bytes;
    bool sd_mounted;
    bool web_mounted;
} storage_status_t;

/**
 * Mount LittleFS (`web`) for static transfer page; LittleFS (`storage`) at /storage
 * always (native fonts). Books on SD when present; else LittleFS /storage/books.
 */
esp_err_t storage_init(void);

esp_err_t storage_get_status(storage_status_t *out);

/** microSD insert / remove, as seen by storage_sd_poll(). */
typedef enum {
    STORAGE_SD_NO_CHANGE = 0,
    STORAGE_SD_REMOVED,  /* card gone: its files are dead; close them, then commit */
    STORAGE_SD_INSERTED, /* card mounted at /sdcard, books dir not switched yet */
} storage_sd_event_t;

/**
 * Watch the microSD slot (card-detect pin, periodic status check, retries). Call from
 * the UI task every main-loop pass, never while another task may use the books dir
 * (the transfer server). On REMOVED or INSERTED, close any open book file (on
 * INSERTED it is still usable, so save its progress first), then call
 * storage_sd_commit(): REMOVED unmounts the card and moves the books dir to LittleFS
 * (as when booting without a card), INSERTED moves it to the card. Until the commit
 * no further event is reported.
 */
storage_sd_event_t storage_sd_poll(void);
void storage_sd_commit(void);

/** A microSD card is mounted and holds the books dir. */
bool storage_sd_mounted(void);

/** Absolute VFS dirs (no trailing slash). */
const char *storage_books_dir(void);
const char *storage_web_dir(void);
const char *storage_tmp_dir(void);

/** Fill up to `max` books in directory order (title read from every .ebk). */
esp_err_t storage_list_books(storage_book_info_t *out, size_t max, size_t *count);

/** Title, size and progress of one book. ESP_ERR_NOT_FOUND if `{id}.ebk` is gone. */
esp_err_t storage_book_info(const char *id, storage_book_info_t *out);

/** One shelf row before its details are loaded (see storage_scan_shelf). */
typedef struct {
    char id[STORAGE_BOOK_ID_MAX];
    uint32_t seq;      /* read sequence: higher = opened more recently, 0 = not recorded */
    bool has_progress; /* a saved offset > 0 exists */
} storage_shelf_entry_t;

/**
 * Every book in the books dir, most recently opened first; books read on older
 * firmware (progress but no read sequence) next, never-read books last, each group
 * by id. No book count limit: `*out` is heap memory (PSRAM preferred, ~70 bytes per
 * book) that the caller frees with free(). Only `.progress` files are read, not the
 * .ebk headers, so this stays quick with many books; load the rows actually shown
 * with storage_book_info(). ESP_ERR_NO_MEM leaves the books listed so far in `*out`.
 */
esp_err_t storage_scan_shelf(storage_shelf_entry_t **out, size_t *count);

/**
 * Mark a book as the most recently read one (call when it is opened). Writes the
 * book's `.progress` file only when another book was opened since; keeps its offset.
 * Call it before storage_save_last_book(): on the first open after an upgrade it
 * also gives the previous last book a sequence, so that book stays second.
 */
esp_err_t storage_touch_book(const char *id);
esp_err_t storage_delete_book(const char *id);

/**
 * Byte offset progress (docs: save offset, not page). Missing file → 0.
 * Saving keeps the book's read sequence (its place on the shelf).
 */
esp_err_t storage_load_progress(const char *id, uint32_t *offset_out);
esp_err_t storage_save_progress(const char *id, uint32_t offset);

#define STORAGE_BOOKMARKS_MAX 16

/** Per-book bookmarks: sorted unique byte offsets. Missing file → count 0. */
esp_err_t storage_load_bookmarks(const char *id, uint32_t *offsets, size_t max, size_t *count);
esp_err_t storage_save_bookmarks(const char *id, const uint32_t *offsets, size_t count);

/** Page turns between ghost-clearing washes when no setting is saved yet. */
#define STORAGE_CLEAN_EVERY_DEFAULT 30

typedef struct {
    uint8_t font_scale;   /* 1..3: 16 px glyph × scale; 8..64: native px font */
    uint8_t line_extra;   /* 0..24 px added to line height; default 0 */
    uint8_t clean_every;  /* page turns between black/white washes, 0 = off; missing in
                           * 2-byte files from older firmware (→ STORAGE_CLEAN_EVERY_DEFAULT) */
} storage_read_settings_t;

/** Global reading prefs: typography and wash interval (LittleFS/SD under books dir). */
esp_err_t storage_load_read_settings(storage_read_settings_t *out);
esp_err_t storage_save_read_settings(const storage_read_settings_t *in);

/**
 * Last opened book id (cold-boot resume, docs §4 “开机直接回到上次读的书和页”).
 * Missing file → ESP_ERR_NOT_FOUND. Saving the same id again skips the write.
 * `id == NULL` or "" clears it.
 */
esp_err_t storage_load_last_book(char *id_out, size_t len);
esp_err_t storage_save_last_book(const char *id);

/** Absolute path to `{id}.ebk` (buf ≥ 160). */
esp_err_t storage_book_path(const char *id, char *buf, size_t buflen);

/** Upload session helpers (temp → final .ebk). */
/** begin / commit return ESP_ERR_INVALID_STATE when {id}.ebk already exists (never overwritten). */
esp_err_t storage_upload_begin(const char *id, size_t total_size, uint32_t crc32, const char *title);
esp_err_t storage_upload_chunk(const char *id, size_t offset, const uint8_t *data, size_t len, uint32_t chunk_crc32);
esp_err_t storage_upload_status(const char *id, size_t *received, size_t *total, bool *exists);
esp_err_t storage_upload_commit(const char *id);
/**
 * Delete every unfinished upload (books: *.part / *.meta in the temp dir; fonts:
 * f*.part / f*.upl in /storage/fonts). Called when a
 * transfer session starts, so cancelled or abandoned uploads do not eat space forever.
 */
esp_err_t storage_cleanup_uploads(void);

/* ---- Native font files (docs/字体.md), uploaded from the 传书 page ---- */

#define STORAGE_FONTS_MAX 16

typedef struct {
    int px;          /* pixel size: /storage/fonts/f<px>.bin */
    uint32_t glyphs; /* characters in the file */
    size_t bytes;
    bool pending;    /* uploaded, installed at the next UI tick (or boot) */
} storage_font_info_t;

/** Free / total bytes of the `storage` partition, where fonts always live. */
esp_err_t storage_fonts_space(size_t *free_bytes, size_t *total_bytes);

/** Valid font files, smallest size first (pending uploads included). Returns the count. */
size_t storage_list_fonts(storage_font_info_t *out, size_t max);

/**
 * Upload f<px>.bin like a book: begin (size + CRC32), chunks, commit. Books and
 * progress are not touched. Commit checks size, CRC and the EFN1 header (pixel size,
 * length, code point order; ESP_ERR_INVALID_ARG if it is not a px font file) and
 * leaves the file as f<px>.new: the font module may have f<px>.bin open, so the UI
 * task closes the fonts and calls storage_fonts_install_pending().
 * status: an upload in progress reports its bytes; otherwise exists = the size is
 * installed or pending.
 */
esp_err_t storage_font_upload_begin(int px, size_t total_size, uint32_t crc32);
esp_err_t storage_font_upload_chunk(int px, size_t offset, const uint8_t *data, size_t len,
                                    uint32_t chunk_crc32);
esp_err_t storage_font_upload_status(int px, size_t *received, size_t *total, bool *exists);
esp_err_t storage_font_upload_commit(int px, uint32_t *glyphs_out);

/**
 * Move uploaded fonts (f<px>.new) over the old files. No font file may be open
 * (call font_ext_reset() first). Also runs once in storage_init(). Returns how many.
 */
int storage_fonts_install_pending(void);

bool storage_valid_id(const char *id);

/**
 * User lock-screen image on the onboard LittleFS (never SD): packed 2bpp BWRY portrait
 * 552×768, same layout as the gfx frame buffer (tools/quantize_bwry.py).
 */
#define STORAGE_LOCKSCREEN_PATH  "/storage/lockscreen.bin"
#define STORAGE_LOCKSCREEN_BYTES ((552 / 4) * 768)

/** Write via a temp file + rename, so a failed write keeps the previous image. */
esp_err_t storage_lockscreen_save(const uint8_t *data, size_t len);
/** ESP_ERR_NOT_FOUND when absent; ESP_ERR_INVALID_SIZE when the file has the wrong size. */
esp_err_t storage_lockscreen_load(uint8_t *dst, size_t len);
/** Missing file is not an error. */
esp_err_t storage_lockscreen_delete(void);
bool storage_lockscreen_exists(void);

#ifdef __cplusplus
}
#endif
