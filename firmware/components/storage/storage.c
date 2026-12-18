/*
 * Book + web storage for SoftAP transfer (docs §5–6).
 * - LittleFS partition `web`: static transfer page
 * - LittleFS `storage` at /storage: always (native fonts under /storage/fonts)
 * - Books: SD/FATFS at /sdcard/books when card present; else /storage/books
 */
#include "storage.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_littlefs.h"
#include "esp_vfs_fat.h"
#include "sdkconfig.h"
#if CONFIG_EREADER_SD_ENABLE
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#endif

static const char *TAG = "storage";

#define WEB_BASE      "/www"
#define LFS_BOOKS_BASE "/storage"
#define SD_BASE       "/sdcard"
#define MAX_UPLOAD    (16 * 1024 * 1024)
#define META_EXT      ".meta"
#define PART_EXT      ".part"
#define EBK_EXT       ".ebk"

typedef struct {
    size_t total;
    uint32_t crc32;
    char title[STORAGE_TITLE_MAX];
} upload_meta_t;

static bool s_web_ok;
static bool s_sd_ok;
static bool s_lfs_storage_ok;
static bool s_lfs_books_ok;
static char s_books_dir[48];
static char s_tmp_dir[56];
static const char *s_backend = "none";

#if CONFIG_EREADER_SD_ENABLE
static sdmmc_card_t *s_sd_card;
#endif

/* ---- CRC32 (IEEE) ---- */

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static uint32_t crc32_file(FILE *f, size_t *out_len)
{
    uint8_t buf[1024];
    uint32_t crc = 0;
    size_t total = 0;
    size_t n;
    rewind(f);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        crc = crc32_update(crc, buf, n);
        total += n;
    }
    if (out_len) {
        *out_len = total;
    }
    return crc;
}

bool storage_valid_id(const char *id)
{
    if (!id || !id[0] || strlen(id) >= STORAGE_BOOK_ID_MAX) {
        return false;
    }
    for (const char *p = id; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '-' || *p == '_')) {
            return false;
        }
    }
    return true;
}

static esp_err_t mkdir_p(const char *path)
{
    struct stat st;
    if (stat(path, &st) == 0) {
        return S_ISDIR(st.st_mode) ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    if (mkdir(path, 0755) != 0) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void set_books_root(const char *root, const char *backend)
{
    snprintf(s_books_dir, sizeof(s_books_dir), "%s/books", root);
    snprintf(s_tmp_dir, sizeof(s_tmp_dir), "%s/books/.tmp", root);
    s_backend = backend;
    (void)mkdir_p(s_books_dir);
    (void)mkdir_p(s_tmp_dir);
}

static esp_err_t mount_web_littlefs(void)
{
    esp_vfs_littlefs_conf_t conf = {
        .base_path = WEB_BASE,
        .partition_label = "web",
        .format_if_mount_failed = true,
        .dont_mount = false,
    };
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "web LittleFS: %s", esp_err_to_name(err));
        return err;
    }
    s_web_ok = true;
    ESP_LOGI(TAG, "web LittleFS at %s", WEB_BASE);
    return ESP_OK;
}

static esp_err_t mount_storage_littlefs(void)
{
    esp_vfs_littlefs_conf_t conf = {
        .base_path = LFS_BOOKS_BASE,
        .partition_label = "storage",
        .format_if_mount_failed = true,
        .dont_mount = false,
    };
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "storage LittleFS: %s", esp_err_to_name(err));
        return err;
    }
    s_lfs_storage_ok = true;
    ESP_LOGI(TAG, "storage LittleFS at %s (fonts + books fallback)", LFS_BOOKS_BASE);
    return ESP_OK;
}

static void use_littlefs_for_books(void)
{
    s_lfs_books_ok = true;
    set_books_root(LFS_BOOKS_BASE, "littlefs");
    ESP_LOGW(TAG, "books on LittleFS %s (no SD)", s_books_dir);
}

#if CONFIG_EREADER_SD_ENABLE
static esp_err_t mount_sd(void)
{
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;

    esp_err_t err = ESP_FAIL;
#if CONFIG_EREADER_SD_4BIT
    const int widths[] = {4, 1};
#else
    const int widths[] = {1};
#endif
    for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
        slot.width = widths[i];
        slot.clk = CONFIG_EREADER_SD_CLK_GPIO;
        slot.cmd = CONFIG_EREADER_SD_CMD_GPIO;
        slot.d0 = CONFIG_EREADER_SD_D0_GPIO;
#if CONFIG_EREADER_SD_4BIT
        if (widths[i] == 4) {
            slot.d1 = CONFIG_EREADER_SD_D1_GPIO;
            slot.d2 = CONFIG_EREADER_SD_D2_GPIO;
            slot.d3 = CONFIG_EREADER_SD_D3_GPIO;
        }
#endif
        slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
        err = esp_vfs_fat_sdmmc_mount(SD_BASE, &host, &slot, &mount_config, &s_sd_card);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "SD %d-bit", widths[i]);
            break;
        }
        ESP_LOGW(TAG, "SD %d-bit mount: %s", widths[i], esp_err_to_name(err));
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD mount failed (%s) — will use LittleFS books fallback",
                 esp_err_to_name(err));
        return err;
    }
    s_sd_ok = true;
    set_books_root(SD_BASE, "sd");
    ESP_LOGI(TAG, "SD mounted; books at %s", s_books_dir);
    return ESP_OK;
}
#endif

/* Linked from EMBED_FILES demo.ebk */
extern const uint8_t demo_ebk_start[] asm("_binary_demo_ebk_start");
extern const uint8_t demo_ebk_end[] asm("_binary_demo_ebk_end");

static void seed_demo_book_if_empty(void)
{
    storage_book_info_t tmp[4];
    size_t n = 0;
    if (storage_list_books(tmp, 4, &n) != ESP_OK || n > 0) {
        return;
    }
    char path[160];
    snprintf(path, sizeof(path), "%s/demo.ebk", s_books_dir);
    FILE *f = fopen(path, "wb");
    if (!f) {
        ESP_LOGW(TAG, "seed demo open failed");
        return;
    }
    size_t len = (size_t)(demo_ebk_end - demo_ebk_start);
    size_t w = fwrite(demo_ebk_start, 1, len, f);
    fclose(f);
    if (w == len) {
        ESP_LOGI(TAG, "seeded demo.ebk (%u bytes)", (unsigned)len);
    } else {
        unlink(path);
        ESP_LOGW(TAG, "seed demo write failed");
    }
}

esp_err_t storage_init(void)
{
    /* Idempotent: transfer_start re-calls after app already mounted FS. */
    if (s_web_ok && s_lfs_storage_ok && (s_sd_ok || s_lfs_books_ok)) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(mount_web_littlefs(), TAG, "web");
    ESP_RETURN_ON_ERROR(mount_storage_littlefs(), TAG, "storage");

#if CONFIG_EREADER_SD_ENABLE
    if (mount_sd() != ESP_OK) {
        use_littlefs_for_books();
    }
#else
    use_littlefs_for_books();
#endif
    seed_demo_book_if_empty();
    return ESP_OK;
}

esp_err_t storage_get_status(storage_status_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->backend = s_backend;
    out->books_dir = s_books_dir;
    out->web_dir = WEB_BASE;
    out->sd_mounted = s_sd_ok;
    out->web_mounted = s_web_ok;

    if (s_sd_ok) {
        uint64_t total = 0, free_b = 0;
        if (esp_vfs_fat_info(SD_BASE, &total, &free_b) == ESP_OK) {
            out->total_bytes = (size_t)total;
            out->free_bytes = (size_t)free_b;
        }
    } else if (s_lfs_books_ok) {
        size_t total = 0, used = 0;
        if (esp_littlefs_info("storage", &total, &used) == ESP_OK) {
            out->total_bytes = total;
            out->free_bytes = (total > used) ? (total - used) : 0;
        }
    }
    return ESP_OK;
}

const char *storage_books_dir(void)
{
    return s_books_dir;
}

const char *storage_web_dir(void)
{
    return WEB_BASE;
}

const char *storage_tmp_dir(void)
{
    return s_tmp_dir;
}

static void paths_for_id(const char *id, char *ebk, size_t ebk_len,
                         char *part, size_t part_len, char *meta, size_t meta_len)
{
    snprintf(ebk, ebk_len, "%s/%s%s", s_books_dir, id, EBK_EXT);
    snprintf(part, part_len, "%s/%s%s", s_tmp_dir, id, PART_EXT);
    snprintf(meta, meta_len, "%s/%s%s", s_tmp_dir, id, META_EXT);
}

/* A saved offset this close to the end counts as finished: the reader stores the start of
 * the page on screen, so the last page starts up to one page (a few hundred bytes of CJK
 * at the largest font) before text_len and would otherwise never show 100%. */
#define STORAGE_FINISHED_SLACK 4096

static esp_err_t read_title_from_ebk(const char *path, char *title, size_t title_len,
                                     uint32_t *text_len_out)
{
    title[0] = '\0';
    if (text_len_out) {
        *text_len_out = 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_FAIL;
    }
    char magic[4];
    uint16_t version = 0, flags = 0, title_field = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "EBK1", 4) != 0) {
        fclose(f);
        return ESP_ERR_INVALID_ARG;
    }
    if (fread(&version, 2, 1, f) != 1 || fread(&flags, 2, 1, f) != 1 ||
        fread(&title_field, 2, 1, f) != 1) {
        fclose(f);
        return ESP_FAIL;
    }
    (void)version;
    (void)flags;
    uint16_t keep = title_field;
    if (keep >= title_len) {
        keep = (uint16_t)(title_len - 1);
    }
    if (keep && fread(title, 1, keep, f) != keep) {
        fclose(f);
        title[0] = '\0';
        return ESP_FAIL;
    }
    title[keep] = '\0';
    if (text_len_out) {
        /* skip rest of title + author, then chapter_cnt/toc_offset/text_offset → text_len */
        uint16_t author_len = 0;
        uint32_t hdr[4];
        if (fseek(f, (long)(title_field - keep), SEEK_CUR) == 0 &&
            fread(&author_len, 2, 1, f) == 1 && fseek(f, (long)author_len, SEEK_CUR) == 0 &&
            fread(hdr, sizeof(uint32_t), 4, f) == 4) {
            *text_len_out = hdr[3];
        }
    }
    fclose(f);
    return ESP_OK;
}

esp_err_t storage_list_books(storage_book_info_t *out, size_t max, size_t *count)
{
    if (!out || !count) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    DIR *d = opendir(s_books_dir);
    if (!d) {
        return ESP_OK;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *count < max) {
        const char *name = ent->d_name;
        size_t n = strlen(name);
        if (n < 5 || strcmp(name + n - 4, EBK_EXT) != 0) {
            continue;
        }
        storage_book_info_t *b = &out[*count];
        memset(b, 0, sizeof(*b));
        size_t id_len = n - 4;
        if (id_len >= STORAGE_BOOK_ID_MAX) {
            id_len = STORAGE_BOOK_ID_MAX - 1;
        }
        memcpy(b->id, name, id_len);
        b->id[id_len] = '\0';

        char path[320];
        snprintf(path, sizeof(path), "%s/%s", s_books_dir, name);
        struct stat st;
        if (stat(path, &st) == 0) {
            b->size = (size_t)st.st_size;
        }
        uint32_t text_len = 0;
        if (read_title_from_ebk(path, b->title, sizeof(b->title), &text_len) != ESP_OK ||
            !b->title[0]) {
            strncpy(b->title, b->id, sizeof(b->title) - 1);
        }
        uint32_t off = 0;
        (void)storage_load_progress(b->id, &off);
        b->progress_offset = off;
        b->text_len = text_len;
        /* Progress offsets are relative to the text body, so compare against text_len
         * (file size includes header + TOC and kept finished books below 100%). */
        uint32_t denom = text_len ? text_len : (uint32_t)b->size;
        if (denom > 0 && off > 0) {
            uint32_t pct;
            if ((uint64_t)off + STORAGE_FINISHED_SLACK >= (uint64_t)denom) {
                pct = 100;
            } else {
                pct = (uint32_t)((uint64_t)off * 100ull / (uint64_t)denom);
                if (pct > 99) {
                    pct = 99; /* only the last page reads as finished */
                } else if (pct == 0) {
                    /* 0 means 未读 on the shelf; in a 15 MB book the first few hundred
                     * pages are still under 1%. */
                    pct = 1;
                }
            }
            b->progress_pct = pct;
        } else {
            b->progress_pct = 0;
        }
        (*count)++;
    }
    closedir(d);
    return ESP_OK;
}

esp_err_t storage_book_path(const char *id, char *buf, size_t buflen)
{
    if (!storage_valid_id(id) || !buf || buflen < 16) {
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(buf, buflen, "%s/%s%s", s_books_dir, id, EBK_EXT);
    return ESP_OK;
}

esp_err_t storage_load_progress(const char *id, uint32_t *offset_out)
{
    if (!storage_valid_id(id) || !offset_out) {
        return ESP_ERR_INVALID_ARG;
    }
    *offset_out = 0;
    char path[176];
    snprintf(path, sizeof(path), "%s/%s.progress", s_books_dir, id);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    uint32_t off = 0;
    bool ok = fread(&off, sizeof(off), 1, f) == 1;
    fclose(f);
    if (!ok) {
        return ESP_FAIL;
    }
    *offset_out = off;
    return ESP_OK;
}

esp_err_t storage_save_progress(const char *id, uint32_t offset)
{
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char path[176];
    snprintf(path, sizeof(path), "%s/%s.progress", s_books_dir, id);
    FILE *f = fopen(path, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    bool ok = fwrite(&offset, sizeof(offset), 1, f) == 1;
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

esp_err_t storage_load_bookmarks(const char *id, uint32_t *offsets, size_t max, size_t *count)
{
    if (!storage_valid_id(id) || !offsets || !count || max == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    char path[176];
    snprintf(path, sizeof(path), "%s/%s.bm", s_books_dir, id);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t n = 0;
    while (n < max && n < STORAGE_BOOKMARKS_MAX) {
        uint32_t off = 0;
        if (fread(&off, sizeof(off), 1, f) != 1) {
            break;
        }
        offsets[n++] = off;
    }
    fclose(f);
    *count = n;
    return ESP_OK;
}

esp_err_t storage_save_bookmarks(const char *id, const uint32_t *offsets, size_t count)
{
    if (!storage_valid_id(id) || (count > 0 && !offsets)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (count > STORAGE_BOOKMARKS_MAX) {
        count = STORAGE_BOOKMARKS_MAX;
    }
    uint32_t tmp[STORAGE_BOOKMARKS_MAX];
    size_t n = 0;
    if (count) {
        memcpy(tmp, offsets, count * sizeof(uint32_t));
        qsort(tmp, count, sizeof(uint32_t), cmp_u32);
        for (size_t i = 0; i < count; i++) {
            if (n == 0 || tmp[i] != tmp[n - 1]) {
                tmp[n++] = tmp[i];
            }
        }
    }
    char path[176];
    snprintf(path, sizeof(path), "%s/%s.bm", s_books_dir, id);
    if (n == 0) {
        unlink(path);
        return ESP_OK;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    bool ok = fwrite(tmp, sizeof(uint32_t), n, f) == n;
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t storage_load_read_settings(storage_read_settings_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    out->font_scale = 2;
    out->line_extra = 0;
    char path[96];
    snprintf(path, sizeof(path), "%s/read_settings.bin", s_books_dir);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    storage_read_settings_t s;
    bool ok = fread(&s, sizeof(s), 1, f) == 1;
    fclose(f);
    if (!ok) {
        return ESP_FAIL;
    }
    /* 1..3: built-in 16 px font × scale; 8..64: native px font file. */
    if (s.font_scale < 1 || (s.font_scale > 3 && s.font_scale < 8) || s.font_scale > 64) {
        s.font_scale = 2;
    }
    if (s.line_extra > 24) {
        s.line_extra = 24;
    }
    *out = s;
    return ESP_OK;
}

esp_err_t storage_save_read_settings(const storage_read_settings_t *in)
{
    if (!in) {
        return ESP_ERR_INVALID_ARG;
    }
    storage_read_settings_t s = *in;
    /* 1..3: built-in 16 px font × scale; 8..64: native px font file. */
    if (s.font_scale < 1 || (s.font_scale > 3 && s.font_scale < 8) || s.font_scale > 64) {
        s.font_scale = 2;
    }
    if (s.line_extra > 24) {
        s.line_extra = 24;
    }
    char path[96];
    snprintf(path, sizeof(path), "%s/read_settings.bin", s_books_dir);
    FILE *f = fopen(path, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    bool ok = fwrite(&s, sizeof(s), 1, f) == 1;
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

static void last_book_path(char *path, size_t len)
{
    snprintf(path, len, "%s/last_book.txt", s_books_dir);
}

esp_err_t storage_load_last_book(char *id_out, size_t len)
{
    if (!id_out || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    id_out[0] = '\0';
    char path[96];
    last_book_path(path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    char buf[STORAGE_BOOK_ID_MAX];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) {
        buf[--n] = '\0';
    }
    if (n == 0 || !storage_valid_id(buf) || n >= len) {
        return ESP_ERR_NOT_FOUND;
    }
    memcpy(id_out, buf, n + 1);
    return ESP_OK;
}

esp_err_t storage_save_last_book(const char *id)
{
    char path[96];
    last_book_path(path, sizeof(path));
    if (!id || !id[0]) {
        unlink(path);
        return ESP_OK;
    }
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char cur[STORAGE_BOOK_ID_MAX];
    if (storage_load_last_book(cur, sizeof(cur)) == ESP_OK && strcmp(cur, id) == 0) {
        return ESP_OK; /* unchanged — spare SD / flash */
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    size_t n = strlen(id);
    bool ok = fwrite(id, 1, n, f) == n;
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t storage_delete_book(const char *id)
{
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char ebk[160], part[160], meta[160];
    paths_for_id(id, ebk, sizeof(ebk), part, sizeof(part), meta, sizeof(meta));
    unlink(part);
    unlink(meta);
    /* page-cache / progress / bookmarks */
    char cache[176], prog[176], bm[176];
    snprintf(cache, sizeof(cache), "%s/%s.pages", s_books_dir, id);
    snprintf(prog, sizeof(prog), "%s/%s.progress", s_books_dir, id);
    snprintf(bm, sizeof(bm), "%s/%s.bm", s_books_dir, id);
    unlink(cache);
    unlink(prog);
    unlink(bm);
    char last[STORAGE_BOOK_ID_MAX];
    if (storage_load_last_book(last, sizeof(last)) == ESP_OK && strcmp(last, id) == 0) {
        (void)storage_save_last_book(NULL);
    }
    if (unlink(ebk) != 0) {
        struct stat st;
        if (stat(ebk, &st) != 0) {
            return ESP_ERR_NOT_FOUND;
        }
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t write_meta(const char *path, const upload_meta_t *m)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    bool ok = fwrite(m, sizeof(*m), 1, f) == 1;
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t read_meta(const char *path, upload_meta_t *m)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    bool ok = fread(m, sizeof(*m), 1, f) == 1;
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t storage_cleanup_uploads(void)
{
    DIR *d = opendir(s_tmp_dir);
    if (!d) {
        return ESP_OK;
    }
    size_t removed = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        size_t n = strlen(name);
        bool is_part = n > strlen(PART_EXT) && !strcmp(name + n - strlen(PART_EXT), PART_EXT);
        bool is_meta = n > strlen(META_EXT) && !strcmp(name + n - strlen(META_EXT), META_EXT);
        if (!is_part && !is_meta) {
            continue;
        }
        char path[320];
        snprintf(path, sizeof(path), "%s/%s", s_tmp_dir, name);
        if (unlink(path) == 0) {
            removed++;
        }
    }
    closedir(d);
    if (removed) {
        ESP_LOGI(TAG, "removed %u stale upload file(s) from %s", (unsigned)removed, s_tmp_dir);
    }
    return ESP_OK;
}

esp_err_t storage_upload_begin(const char *id, size_t total_size, uint32_t crc32, const char *title)
{
    if (!storage_valid_id(id) || total_size == 0 || total_size > MAX_UPLOAD) {
        return ESP_ERR_INVALID_ARG;
    }

    storage_status_t st;
    storage_get_status(&st);
    /*
     * total_bytes > 0 means the filesystem reported its size, so free_bytes is real —
     * including 0 when the card/partition is full. (The old `free_bytes > 0` guard
     * skipped the check exactly when storage was full.) If the size is unknown,
     * let the upload proceed and fail at write time.
     */
    if (st.total_bytes > 0 && total_size + 4096 > st.free_bytes) {
        return ESP_ERR_NO_MEM; /* mapped to insufficient_space by API */
    }

    char ebk[160], part[160], meta[160];
    paths_for_id(id, ebk, sizeof(ebk), part, sizeof(part), meta, sizeof(meta));

    unlink(part);
    unlink(meta);

    FILE *f = fopen(part, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    /* pre-size optional: leave sparse by writing nothing; truncate to 0 */
    fclose(f);

    upload_meta_t m = {
        .total = total_size,
        .crc32 = crc32,
    };
    if (title && title[0]) {
        strncpy(m.title, title, sizeof(m.title) - 1);
    } else {
        strncpy(m.title, id, sizeof(m.title) - 1);
    }
    return write_meta(meta, &m);
}

esp_err_t storage_upload_chunk(const char *id, size_t offset, const uint8_t *data, size_t len,
                               uint32_t chunk_crc32)
{
    if (!storage_valid_id(id) || !data || len == 0 || len > (64 * 1024)) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t got = crc32_update(0, data, len);
    if (got != chunk_crc32) {
        return ESP_ERR_INVALID_CRC;
    }

    char ebk[160], part[160], meta[160];
    paths_for_id(id, ebk, sizeof(ebk), part, sizeof(part), meta, sizeof(meta));

    upload_meta_t m;
    ESP_RETURN_ON_ERROR(read_meta(meta, &m), TAG, "meta");
    if (offset + len > m.total) {
        return ESP_ERR_INVALID_SIZE;
    }

    FILE *f = fopen(part, "r+b");
    if (!f) {
        f = fopen(part, "w+b");
    }
    if (!f) {
        return ESP_FAIL;
    }
    if (fseek(f, (long)offset, SEEK_SET) != 0) {
        fclose(f);
        return ESP_FAIL;
    }
    size_t wrote = fwrite(data, 1, len, f);
    fclose(f);
    return (wrote == len) ? ESP_OK : ESP_FAIL;
}

esp_err_t storage_upload_status(const char *id, size_t *received, size_t *total, bool *exists)
{
    if (!storage_valid_id(id) || !received || !total || !exists) {
        return ESP_ERR_INVALID_ARG;
    }
    *received = 0;
    *total = 0;
    *exists = false;

    char ebk[160], part[160], meta[160];
    paths_for_id(id, ebk, sizeof(ebk), part, sizeof(part), meta, sizeof(meta));

    struct stat st;
    if (stat(ebk, &st) == 0) {
        *exists = true;
        *received = (size_t)st.st_size;
        *total = (size_t)st.st_size;
        return ESP_OK;
    }

    upload_meta_t m;
    if (read_meta(meta, &m) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    *total = m.total;
    if (stat(part, &st) == 0) {
        *received = (size_t)st.st_size;
    }
    return ESP_OK;
}

esp_err_t storage_upload_commit(const char *id)
{
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char ebk[160], part[160], meta[160];
    paths_for_id(id, ebk, sizeof(ebk), part, sizeof(part), meta, sizeof(meta));

    upload_meta_t m;
    ESP_RETURN_ON_ERROR(read_meta(meta, &m), TAG, "meta");

    FILE *f = fopen(part, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t len = 0;
    uint32_t crc = crc32_file(f, &len);
    fclose(f);

    if (len != m.total) {
        ESP_LOGW(TAG, "commit size mismatch id=%s got=%u want=%u", id, (unsigned)len,
                 (unsigned)m.total);
        return ESP_ERR_INVALID_SIZE;
    }
    if (crc != m.crc32) {
        ESP_LOGW(TAG, "commit crc mismatch id=%s got=%08lx want=%08lx", id,
                 (unsigned long)crc, (unsigned long)m.crc32);
        return ESP_ERR_INVALID_CRC;
    }

    /* Require EBK1 magic so half-baked TXT is rejected until M7 converter lands. */
    f = fopen(part, "rb");
    if (!f) {
        return ESP_FAIL;
    }
    char magic[4];
    size_t n = fread(magic, 1, 4, f);
    fclose(f);
    if (n != 4 || memcmp(magic, "EBK1", 4) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    unlink(ebk);
    if (rename(part, ebk) != 0) {
        return ESP_FAIL;
    }
    unlink(meta);
    ESP_LOGI(TAG, "committed %s (%u bytes)", ebk, (unsigned)len);
    return ESP_OK;
}

#define LOCKSCREEN_TMP LFS_BOOKS_BASE "/lockscreen.tmp"

esp_err_t storage_lockscreen_save(const uint8_t *data, size_t len)
{
    if (!data || len != STORAGE_LOCKSCREEN_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (!s_lfs_storage_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    FILE *f = fopen(LOCKSCREEN_TMP, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    size_t n = fwrite(data, 1, len, f);
    bool ok = (n == len) && fflush(f) == 0;
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        ESP_LOGE(TAG, "lockscreen write short %u/%u", (unsigned)n, (unsigned)len);
        unlink(LOCKSCREEN_TMP);
        return ESP_ERR_NO_MEM;
    }
    /* LittleFS rename replaces the destination atomically. */
    if (rename(LOCKSCREEN_TMP, STORAGE_LOCKSCREEN_PATH) != 0) {
        ESP_LOGE(TAG, "lockscreen rename failed");
        unlink(LOCKSCREEN_TMP);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "lockscreen saved %s (%u bytes)", STORAGE_LOCKSCREEN_PATH, (unsigned)len);
    return ESP_OK;
}

esp_err_t storage_lockscreen_load(uint8_t *dst, size_t len)
{
    if (!dst || len != STORAGE_LOCKSCREEN_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    struct stat st;
    if (!s_lfs_storage_ok || stat(STORAGE_LOCKSCREEN_PATH, &st) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    if ((size_t)st.st_size != len) {
        return ESP_ERR_INVALID_SIZE;
    }
    FILE *f = fopen(STORAGE_LOCKSCREEN_PATH, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t n = fread(dst, 1, len, f);
    fclose(f);
    return n == len ? ESP_OK : ESP_FAIL;
}

esp_err_t storage_lockscreen_delete(void)
{
    if (!s_lfs_storage_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    unlink(LOCKSCREEN_TMP);
    if (unlink(STORAGE_LOCKSCREEN_PATH) == 0) {
        ESP_LOGI(TAG, "lockscreen removed — default poster");
    }
    return ESP_OK;
}

bool storage_lockscreen_exists(void)
{
    struct stat st;
    return s_lfs_storage_ok && stat(STORAGE_LOCKSCREEN_PATH, &st) == 0 &&
           (size_t)st.st_size == STORAGE_LOCKSCREEN_BYTES;
}
