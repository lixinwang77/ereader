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

/** Absolute VFS dirs (no trailing slash). */
const char *storage_books_dir(void);
const char *storage_web_dir(void);
const char *storage_tmp_dir(void);

esp_err_t storage_list_books(storage_book_info_t *out, size_t max, size_t *count);
esp_err_t storage_delete_book(const char *id);

/** Byte offset progress (docs: save offset, not page). Missing file → 0. */
esp_err_t storage_load_progress(const char *id, uint32_t *offset_out);
esp_err_t storage_save_progress(const char *id, uint32_t offset);

#define STORAGE_BOOKMARKS_MAX 16

/** Per-book bookmarks: sorted unique byte offsets. Missing file → count 0. */
esp_err_t storage_load_bookmarks(const char *id, uint32_t *offsets, size_t max, size_t *count);
esp_err_t storage_save_bookmarks(const char *id, const uint32_t *offsets, size_t count);

typedef struct {
    uint8_t font_scale;   /* 1..3: 16 px glyph × scale; 8..64: native px font */
    uint8_t line_extra;   /* 0..24 px added to line height; default 0 */
} storage_read_settings_t;

/** Global reading typography prefs (LittleFS/SD under books dir). */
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
esp_err_t storage_upload_begin(const char *id, size_t total_size, uint32_t crc32, const char *title);
esp_err_t storage_upload_chunk(const char *id, size_t offset, const uint8_t *data, size_t len, uint32_t chunk_crc32);
esp_err_t storage_upload_status(const char *id, size_t *received, size_t *total, bool *exists);
esp_err_t storage_upload_commit(const char *id);
/**
 * Delete every unfinished upload (*.part / *.meta) in the temp dir. Called when a
 * transfer session starts, so cancelled or abandoned uploads do not eat space forever.
 */
esp_err_t storage_cleanup_uploads(void);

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
