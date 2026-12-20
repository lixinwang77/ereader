/*
 * Book + web storage for SoftAP transfer (docs §5–6).
 * - LittleFS partition `web`: static transfer page
 * - LittleFS `storage` at /storage: always (native fonts under /storage/fonts)
 * - Books: SD/FATFS at /sdcard/books when card present; else /storage/books
 */
#include "storage.h"

#include <ctype.h>
#include <dirent.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_littlefs.h"
#include "esp_vfs_fat.h"
#include "font_file.h"
#include "sdkconfig.h"
#if CONFIG_EREADER_SD_ENABLE
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_timer.h"
#include "sdmmc_cmd.h"
#include "sd_hotplug.h"
#endif

static const char *TAG = "storage";

/* Mount points; host tests point them at folders of their own. */
#ifndef WEB_BASE
#define WEB_BASE      "/www"
#endif
#ifndef LFS_BOOKS_BASE
#define LFS_BOOKS_BASE "/storage"
#endif
#ifndef SD_BASE
#define SD_BASE       "/sdcard"
#endif
#define MAX_UPLOAD    (16 * 1024 * 1024)
#define META_EXT      ".meta"
#define PART_EXT      ".part"
#define EBK_EXT       ".ebk"
#define FONT_DIR      LFS_BOOKS_BASE "/fonts"
#define FONT_PATH_MAX 64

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
static sd_hp_t s_hp;
/* Change seen by storage_sd_poll(), applied by storage_sd_commit(). */
static storage_sd_event_t s_sd_pending = STORAGE_SD_NO_CHANGE;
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
    if (!s_lfs_storage_ok) {
        return;
    }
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
    return ESP_OK;
}

static void use_sd_for_books(void)
{
    set_books_root(SD_BASE, "sd");
    ESP_LOGI(TAG, "SD mounted; books at %s", s_books_dir);
}

static int64_t sd_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool sd_has_cd(void)
{
    return CONFIG_EREADER_SD_CD_GPIO >= 0;
}

static int sd_cd_level(void)
{
    return sd_has_cd() ? gpio_get_level((gpio_num_t)CONFIG_EREADER_SD_CD_GPIO) : 0;
}

static void sd_cd_init(void)
{
    if (!sd_has_cd()) {
        return;
    }
    /* The board has its own 1 MΩ pull-up (R40); an internal one would only waste
     * current while the switch holds the line. */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << CONFIG_EREADER_SD_CD_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&io) != ESP_OK) {
        ESP_LOGW(TAG, "SD card-detect GPIO%d config failed", CONFIG_EREADER_SD_CD_GPIO);
    }
}

#if CONFIG_EREADER_SD_CD_LOW_WHEN_INSERTED
#define SD_CD_PRESENT_LEVEL 0
#else
#define SD_CD_PRESENT_LEVEL 1
#endif
#endif

static void remove_old_demo_book(void);

esp_err_t storage_init(void)
{
    /* Idempotent: transfer_start re-calls after app already mounted FS. */
    if (s_web_ok && s_lfs_storage_ok && (s_sd_ok || s_lfs_books_ok)) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(mount_web_littlefs(), TAG, "web");
    ESP_RETURN_ON_ERROR(mount_storage_littlefs(), TAG, "storage");
    /* A font uploaded just before a reset or sleep is still f<px>.new: no font is open
     * yet, so put it in place now. */
    (void)mkdir_p(FONT_DIR);
    (void)storage_fonts_install_pending();

#if CONFIG_EREADER_SD_ENABLE
    sd_cd_init();
    sd_hp_init(&s_hp, sd_has_cd(), sd_cd_level(), SD_CD_PRESENT_LEVEL, sd_now_ms());
    esp_err_t sd_err = mount_sd();
    sd_hp_mount_result(&s_hp, sd_now_ms(), sd_err == ESP_OK);
    if (sd_has_cd()) {
        ESP_LOGI(TAG, "SD card-detect GPIO%d level %d", CONFIG_EREADER_SD_CD_GPIO, s_hp.stable);
    }
    if (sd_err == ESP_OK) {
        use_sd_for_books();
    } else {
        use_littlefs_for_books();
    }
#else
    use_littlefs_for_books();
#endif
    remove_old_demo_book();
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

#if CONFIG_EREADER_SD_ENABLE
storage_sd_event_t storage_sd_poll(void)
{
    if (s_sd_pending != STORAGE_SD_NO_CHANGE || !s_lfs_storage_ok) {
        return STORAGE_SD_NO_CHANGE; /* not initialised, or waiting for storage_sd_commit() */
    }
    int64_t now = sd_now_ms();
    sd_hp_action_t act = sd_hp_step(&s_hp, now, sd_cd_level(), s_sd_ok);
    if (act == SD_HP_CHECK) {
        esp_err_t err = sdmmc_get_status(s_sd_card);
        if (err == ESP_OK) {
            return STORAGE_SD_NO_CHANGE;
        }
        ESP_LOGW(TAG, "SD card gone (%s, card-detect level %d)", esp_err_to_name(err),
                 sd_cd_level());
        sd_hp_card_lost(&s_hp, now);
        /* From here on nothing may touch the card's files: books_dir still names the
         * dead mount until storage_sd_commit(), so writes just fail. */
        s_sd_ok = false;
        s_sd_pending = STORAGE_SD_REMOVED;
        return STORAGE_SD_REMOVED;
    }
    if (act == SD_HP_MOUNT) {
        int64_t t0 = esp_timer_get_time();
        esp_err_t err = mount_sd();
        int64_t ms = (esp_timer_get_time() - t0) / 1000;
        sd_hp_mount_result(&s_hp, sd_now_ms(), err == ESP_OK);
        if (err != ESP_OK) {
            ESP_LOGI(TAG, "SD mount attempt: %s in %lld ms (next in %lld ms)",
                     esp_err_to_name(err), (long long)ms,
                     s_hp.next_mount == SD_HP_NEVER ? -1LL
                                                    : (long long)(s_hp.next_mount - sd_now_ms()));
            return STORAGE_SD_NO_CHANGE;
        }
        ESP_LOGI(TAG, "SD card inserted, mounted in %lld ms", (long long)ms);
        s_sd_pending = STORAGE_SD_INSERTED;
        return STORAGE_SD_INSERTED;
    }
    return STORAGE_SD_NO_CHANGE;
}

void storage_sd_commit(void)
{
    storage_sd_event_t ev = s_sd_pending;
    s_sd_pending = STORAGE_SD_NO_CHANGE;
    if (ev == STORAGE_SD_REMOVED) {
        if (s_sd_card) {
            esp_err_t err = esp_vfs_fat_sdcard_unmount(SD_BASE, s_sd_card);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "SD unmount: %s", esp_err_to_name(err));
            }
            s_sd_card = NULL;
        }
        use_littlefs_for_books();
    } else if (ev == STORAGE_SD_INSERTED) {
        use_sd_for_books();
        remove_old_demo_book();
    }
}
#else
storage_sd_event_t storage_sd_poll(void)
{
    return STORAGE_SD_NO_CHANGE;
}

void storage_sd_commit(void)
{
}
#endif

bool storage_sd_mounted(void)
{
    return s_sd_ok;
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
    if (keep < title_field) {
        title[storage_utf8_fit(title, keep)] = '\0';
    }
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

/* Fill `b` (title, size, progress %) for the book `{id}.ebk`. */
static esp_err_t fill_book_info(const char *id, storage_book_info_t *b)
{
    memset(b, 0, sizeof(*b));
    snprintf(b->id, sizeof(b->id), "%s", id);

    char path[320];
    snprintf(path, sizeof(path), "%s/%s%s", s_books_dir, id, EBK_EXT);
    struct stat st;
    if (stat(path, &st) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    b->size = (size_t)st.st_size;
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
    return ESP_OK;
}

/* `{id}` from a directory entry named `{id}.ebk`; false for anything else. */
static bool ebk_name_to_id(const char *name, char *id, size_t id_len)
{
    size_t n = strlen(name);
    if (n < 5 || strcmp(name + n - 4, EBK_EXT) != 0 || n - 4 >= id_len) {
        return false;
    }
    memcpy(id, name, n - 4);
    id[n - 4] = '\0';
    return true;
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
    char id[STORAGE_BOOK_ID_MAX];
    while ((ent = readdir(d)) != NULL && *count < max) {
        if (!ebk_name_to_id(ent->d_name, id, sizeof(id))) {
            continue;
        }
        if (fill_book_info(id, &out[*count]) == ESP_OK) {
            (*count)++;
        }
    }
    closedir(d);
    return ESP_OK;
}

esp_err_t storage_book_info(const char *id, storage_book_info_t *out)
{
    if (!storage_valid_id(id) || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    return fill_book_info(id, out);
}

/*
 * ---- Small state files: crash-safe replace ----
 *
 * Progress, bookmarks, read settings and the last-read book are rewritten often. Writing
 * them with fopen("wb") truncated the file first, so a power cut mid-write (FAT on the SD
 * card in particular) left an empty file and the book went back to the start. Now every
 * save writes `{path}.tmp`, flushes and fsyncs it, and only then swaps it in:
 *
 *  - LittleFS (and POSIX) rename() replaces the target atomically: one step.
 *  - FatFs refuses to rename onto an existing name, so: drop any stale `{path}.bak`,
 *    rename the current file to `.bak`, rename `.tmp` to the real name, drop `.bak`.
 *
 * At every point of that sequence one complete copy is on storage. Readers go through
 * read_state_file(), which accepts a copy only when the caller's check passes (the right
 * length, a valid id) and takes the real file first. Only when the real name is missing
 * and a `.bak` exists (a cut between the two renames) does it look at the others: `.tmp`
 * is then known to be complete, because the old file is moved aside only after the new
 * one was written and synced, so `.tmp` wins and `.bak` is the last resort. A `.tmp` with
 * no `.bak` may have been cut mid-write and is never read. The next save first puts the
 * surviving copy back under the real name, so it never truncates the only good copy.
 */
#define STATE_TMP_EXT ".tmp"
#define STATE_BAK_EXT ".bak"
#define STATE_PATH_MAX 192

typedef bool (*state_check_fn)(const void *buf, size_t len);

static void state_sibling(const char *path, const char *ext, char *out, size_t len)
{
    snprintf(out, len, "%s%s", path, ext);
}

static bool state_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* Unlink a state file and its leftovers, so a later read cannot fall back to them. */
static void remove_state_file(const char *path)
{
    char side[STATE_PATH_MAX];
    unlink(path);
    state_sibling(path, STATE_TMP_EXT, side, sizeof(side));
    unlink(side);
    state_sibling(path, STATE_BAK_EXT, side, sizeof(side));
    unlink(side);
}

static esp_err_t write_state_file(const char *path, const void *data, size_t len)
{
    char tmp[STATE_PATH_MAX], bak[STATE_PATH_MAX];
    state_sibling(path, STATE_TMP_EXT, tmp, sizeof(tmp));
    state_sibling(path, STATE_BAK_EXT, bak, sizeof(bak));

    if (!state_exists(path) && state_exists(bak)) {
        /* A save was cut between its two renames: the complete `.tmp` (or else `.bak`)
         * is the only good copy, and fopen(tmp, "wb") below would truncate it. */
        if (rename(tmp, path) != 0) {
            (void)rename(bak, path);
        }
        unlink(bak);
    }

    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    bool ok = fwrite(data, 1, len, f) == len;
    ok = fflush(f) == 0 && ok;
    /* fclose() syncs on both FatFs and LittleFS too; fsync() makes it explicit and its
     * result is not trusted alone (a VFS without it answers ENOSYS). */
    (void)fsync(fileno(f));
    ok = fclose(f) == 0 && ok;
    if (ok) {
        struct stat st;
        ok = stat(tmp, &st) == 0 && (size_t)st.st_size == len;
    }
    if (!ok) {
        unlink(tmp);
        return ESP_FAIL;
    }

    if (rename(tmp, path) == 0) {
        return ESP_OK; /* LittleFS / POSIX: replaced atomically, or there was no file yet */
    }
    /* FatFs: the target exists. Keep it as .bak until the new copy has its name. */
    unlink(bak);
    if (rename(path, bak) != 0) {
        ESP_LOGW(TAG, "state: rename %s -> .bak failed", path);
        unlink(tmp);
        return ESP_FAIL;
    }
    if (rename(tmp, path) != 0) {
        ESP_LOGW(TAG, "state: rename .tmp -> %s failed", path);
        if (rename(bak, path) != 0) {
            /* Both copies stay on storage; read_state_file() still finds one. */
            ESP_LOGE(TAG, "state: could not restore %s", path);
        }
        return ESP_FAIL;
    }
    unlink(bak);
    return ESP_OK;
}

/* Read one copy into buf (at most cap bytes); false when missing, too long or rejected. */
static bool read_state_copy(const char *path, void *buf, size_t cap, size_t *len,
                            state_check_fn check, bool *exists)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    *exists = true;
    size_t n = fread(buf, 1, cap, f);
    bool too_long = n == cap && fgetc(f) != EOF;
    bool err = ferror(f) != 0;
    fclose(f);
    if (too_long || err || !check(buf, n)) {
        return false;
    }
    *len = n;
    return true;
}

/* ESP_ERR_NOT_FOUND when no copy exists, ESP_FAIL when copies exist but none is valid. */
static esp_err_t read_state_file(const char *path, void *buf, size_t cap, size_t *len,
                                 state_check_fn check)
{
    char tmp[STATE_PATH_MAX], bak[STATE_PATH_MAX];
    bool exists = false;
    *len = 0;
    if (read_state_copy(path, buf, cap, len, check, &exists)) {
        return ESP_OK;
    }
    bool real_exists = exists;
    state_sibling(path, STATE_TMP_EXT, tmp, sizeof(tmp));
    state_sibling(path, STATE_BAK_EXT, bak, sizeof(bak));
    if (state_exists(bak)) {
        /* `.tmp` counts only when the real name is gone, i.e. the cut came between the two
         * renames; next to a real file it may be a half-written save. */
        if (!real_exists && read_state_copy(tmp, buf, cap, len, check, &exists)) {
            ESP_LOGW(TAG, "state: %s missing, using the new copy", path);
            return ESP_OK;
        }
        if (read_state_copy(bak, buf, cap, len, check, &exists)) {
            ESP_LOGW(TAG, "state: %s unreadable, using the previous copy", path);
            return ESP_OK;
        }
    }
    if (exists) {
        ESP_LOGW(TAG, "state: %s has no valid copy", path);
        return ESP_FAIL;
    }
    return ESP_ERR_NOT_FOUND;
}

/*
 * ---- Reading order ----
 *
 * `{id}.progress` is the text offset (uint32, little-endian) followed by an optional
 * uint32 "read sequence": a counter that goes up each time a book is opened, so the
 * shelf can list the most recently read book first without a real-time clock. Files
 * written by older firmware have only the offset (sequence 0); older firmware reads
 * just the first 4 bytes of the new layout, so both directions stay compatible.
 */
static uint32_t s_read_seq;      /* highest read sequence seen on storage */
static bool s_read_seq_known;    /* s_read_seq is valid (a scan has run) */

typedef struct {
    uint32_t offset;
    uint32_t seq;
} progress_rec_t;

static void progress_path(const char *id, char *path, size_t len)
{
    snprintf(path, len, "%s/%s.progress", s_books_dir, id);
}

/* 4 bytes (older firmware) or 8 bytes; an empty or cut file is not progress. */
static bool progress_check(const void *buf, size_t len)
{
    (void)buf;
    return len == sizeof(uint32_t) || len == 2 * sizeof(uint32_t);
}

/* ESP_ERR_NOT_FOUND when the file is missing; seq 0 for the old 4-byte layout. */
static esp_err_t read_progress_rec(const char *id, progress_rec_t *rec)
{
    rec->offset = 0;
    rec->seq = 0;
    char path[176];
    progress_path(id, path, sizeof(path));
    uint32_t v[2] = {0, 0};
    size_t len = 0;
    esp_err_t err = read_state_file(path, v, sizeof(v), &len, progress_check);
    if (err != ESP_OK) {
        return err;
    }
    rec->offset = v[0];
    rec->seq = len >= sizeof(v) ? v[1] : 0;
    return ESP_OK;
}

static esp_err_t write_progress_rec(const char *id, const progress_rec_t *rec)
{
    char path[176];
    progress_path(id, path, sizeof(path));
    uint32_t v[2] = {rec->offset, rec->seq};
    return write_state_file(path, v, sizeof(v));
}

/* Largest read sequence over all `*.progress` files (cheap: no .ebk is opened). */
static void scan_read_seq(void)
{
    uint32_t max_seq = 0;
    DIR *d = opendir(s_books_dir);
    if (d) {
        struct dirent *ent;
        char id[STORAGE_BOOK_ID_MAX];
        while ((ent = readdir(d)) != NULL) {
            if (!ebk_name_to_id(ent->d_name, id, sizeof(id))) {
                continue;
            }
            progress_rec_t rec;
            if (read_progress_rec(id, &rec) == ESP_OK && rec.seq > max_seq) {
                max_seq = rec.seq;
            }
        }
        closedir(d);
    }
    s_read_seq = max_seq;
    s_read_seq_known = true;
}

esp_err_t storage_touch_book(const char *id)
{
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_read_seq_known) {
        scan_read_seq();
    }
    if (s_read_seq == 0) {
        /* First open after an upgrade: the previous last-read book (see
         * storage_scan_shelf) gets a real sequence first so it stays second, not
         * back among the other books read on older firmware. Call this before
         * storage_save_last_book() replaces it. */
        char last[STORAGE_BOOK_ID_MAX];
        progress_rec_t lrec;
        if (storage_load_last_book(last, sizeof(last)) == ESP_OK && strcmp(last, id) != 0 &&
            read_progress_rec(last, &lrec) == ESP_OK) {
            lrec.seq = ++s_read_seq;
            (void)write_progress_rec(last, &lrec);
        }
    }
    progress_rec_t rec;
    (void)read_progress_rec(id, &rec);
    if (rec.seq != 0 && rec.seq == s_read_seq) {
        return ESP_OK; /* already the most recent book — spare SD / flash */
    }
    if (s_read_seq == UINT32_MAX) {
        return ESP_OK; /* never happens in practice (4 billion opens) */
    }
    rec.seq = ++s_read_seq;
    return write_progress_rec(id, &rec);
}

static int shelf_tier(const storage_shelf_entry_t *e)
{
    if (e->seq) {
        return 0; /* opened since the reading order was recorded */
    }
    return e->has_progress ? 1 : 2; /* read on older firmware : never read */
}

static int cmp_shelf(const void *a, const void *b)
{
    const storage_shelf_entry_t *x = a, *y = b;
    int tx = shelf_tier(x), ty = shelf_tier(y);
    if (tx != ty) {
        return tx - ty;
    }
    if (x->seq != y->seq) {
        return x->seq > y->seq ? -1 : 1;
    }
    return strcmp(x->id, y->id);
}

#define SHELF_GROW_MIN 64

esp_err_t storage_scan_shelf(storage_shelf_entry_t **out, size_t *count)
{
    if (!out || !count) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = NULL;
    *count = 0;
    DIR *d = opendir(s_books_dir);
    if (!d) {
        s_read_seq = 0;
        s_read_seq_known = true;
        return ESP_OK;
    }
    char last[STORAGE_BOOK_ID_MAX];
    if (storage_load_last_book(last, sizeof(last)) != ESP_OK) {
        last[0] = '\0';
    }

    esp_err_t ret = ESP_OK;
    storage_shelf_entry_t *arr = NULL;
    size_t cap = 0, n = 0;
    uint32_t max_seq = 0;
    struct dirent *ent;
    char id[STORAGE_BOOK_ID_MAX];
    while ((ent = readdir(d)) != NULL) {
        if (!ebk_name_to_id(ent->d_name, id, sizeof(id))) {
            continue;
        }
        if (n == cap) {
            size_t ncap = cap ? cap * 2 : SHELF_GROW_MIN;
            /* PSRAM first: one entry is ~70 bytes, a few thousand books stay well
             * under a megabyte and keep internal RAM free for Wi-Fi / HTTP. */
            storage_shelf_entry_t *p = heap_caps_realloc_prefer(
                arr, ncap * sizeof(*arr), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                MALLOC_CAP_8BIT);
            if (!p) {
                ESP_LOGW(TAG, "shelf: out of memory after %u books", (unsigned)n);
                ret = ESP_ERR_NO_MEM;
                break;
            }
            arr = p;
            cap = ncap;
        }
        storage_shelf_entry_t *e = &arr[n];
        memcpy(e->id, id, sizeof(e->id));
        progress_rec_t rec;
        e->has_progress = read_progress_rec(id, &rec) == ESP_OK && rec.offset > 0;
        e->seq = rec.seq;
        if (rec.seq > max_seq) {
            max_seq = rec.seq;
        }
        n++;
    }
    closedir(d);

    /* After an upgrade nothing has a sequence yet; the book that cold boot reopens is
     * the one read last, so list it first until the order is rebuilt. */
    if (max_seq == 0 && last[0]) {
        for (size_t i = 0; i < n; i++) {
            if (strcmp(arr[i].id, last) == 0) {
                arr[i].seq = 1; /* in RAM only; the next open writes a real one */
                break;
            }
        }
    }
    if (n > 1) {
        qsort(arr, n, sizeof(*arr), cmp_shelf);
    }
    s_read_seq = max_seq;
    s_read_seq_known = true;
    *out = arr;
    *count = n;
    return ret;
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
    progress_rec_t rec;
    esp_err_t err = read_progress_rec(id, &rec);
    *offset_out = err == ESP_OK ? rec.offset : 0;
    return err;
}

esp_err_t storage_save_progress(const char *id, uint32_t offset)
{
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    /* No progress file for a book that is not there (a stale id from the 传书 page, or
     * the book open on screen was just deleted): it would only be left behind. */
    char ebk[160];
    struct stat est;
    snprintf(ebk, sizeof(ebk), "%s/%s%s", s_books_dir, id, EBK_EXT);
    if (stat(ebk, &est) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    /* Keep the book's place in the reading order: only opening a book moves it up
     * (a remapped offset from the 传书 page must not). */
    progress_rec_t rec;
    (void)read_progress_rec(id, &rec);
    rec.offset = offset;
    return write_progress_rec(id, &rec);
}

static void bookmarks_path(const char *id, char *path, size_t len)
{
    snprintf(path, len, "%s/%s.bm", s_books_dir, id);
}

/* Whole offsets only; an empty list is stored as no file. */
static bool bookmarks_check(const void *buf, size_t len)
{
    (void)buf;
    return len > 0 && len % sizeof(uint32_t) == 0 &&
           len <= STORAGE_BOOKMARKS_MAX * sizeof(uint32_t);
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
    bookmarks_path(id, path, sizeof(path));
    uint32_t buf[STORAGE_BOOKMARKS_MAX];
    size_t len = 0;
    esp_err_t err = read_state_file(path, buf, sizeof(buf), &len, bookmarks_check);
    if (err != ESP_OK) {
        return err;
    }
    size_t n = len / sizeof(uint32_t);
    if (n > max) {
        n = max;
    }
    memcpy(offsets, buf, n * sizeof(uint32_t));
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
    bookmarks_path(id, path, sizeof(path));
    if (n == 0) {
        remove_state_file(path);
        return ESP_OK;
    }
    return write_state_file(path, tmp, n * sizeof(uint32_t));
}

/* 2 bytes (older firmware: font + spacing) or 3 bytes (+ wash interval). Test
 * builds of the page-turn work wrote a 4th byte (display flags); it is ignored. */
static bool read_settings_check(const void *buf, size_t len)
{
    (void)buf;
    return len == offsetof(storage_read_settings_t, clean_every) ||
           len == sizeof(storage_read_settings_t) || len == sizeof(storage_read_settings_t) + 1;
}

/* Reading settings belong to the reader, not to a card: keep them in internal storage
 * (where the fonts are), so taking the card out does not change font size or spacing. */
static void settings_path(char *path, size_t len)
{
    if (s_lfs_storage_ok) {
        snprintf(path, len, "%s/read_settings.bin", LFS_BOOKS_BASE);
    } else {
        snprintf(path, len, "%s/read_settings.bin", s_books_dir);
    }
}

esp_err_t storage_load_read_settings(storage_read_settings_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    out->font_scale = 2;
    out->line_extra = 0;
    out->clean_every = STORAGE_CLEAN_EVERY_DEFAULT;
    char path[96];
    settings_path(path, sizeof(path));
    /* Room for the ignored 4th byte; a short file leaves the later fields at default. */
    union {
        storage_read_settings_t s;
        uint8_t raw[sizeof(storage_read_settings_t) + 1];
    } u = {.s = *out};
    size_t len = 0;
    esp_err_t err = read_state_file(path, u.raw, sizeof(u.raw), &len, read_settings_check);
    if (err == ESP_ERR_NOT_FOUND && s_lfs_storage_ok) {
        /* Older firmware kept the file next to the books (on the card when there was
         * one). Take that copy once and keep it in internal storage from now on. */
        char old_path[96];
        snprintf(old_path, sizeof(old_path), "%s/read_settings.bin", s_books_dir);
        err = read_state_file(old_path, u.raw, sizeof(u.raw), &len, read_settings_check);
        if (err == ESP_OK && write_state_file(path, u.raw, len) == ESP_OK) {
            ESP_LOGI(TAG, "reading settings moved from %s to %s", old_path, path);
        }
    }
    if (err != ESP_OK) {
        return err;
    }
    storage_read_settings_t s = u.s;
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
    settings_path(path, sizeof(path));
    return write_state_file(path, &s, sizeof(s));
}

static void last_book_path(char *path, size_t len)
{
    snprintf(path, len, "%s/last_book.txt", s_books_dir);
}

/* NUL-terminate buf[0..n) without trailing CR/LF; returns the id length. */
static size_t last_book_trim(char *buf, size_t n)
{
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) {
        buf[--n] = '\0';
    }
    return n;
}

static bool last_book_check(const void *buf, size_t len)
{
    char id[STORAGE_BOOK_ID_MAX + 2];
    if (len == 0 || len >= sizeof(id)) {
        return false;
    }
    memcpy(id, buf, len);
    size_t n = last_book_trim(id, len);
    return n > 0 && storage_valid_id(id);
}

esp_err_t storage_load_last_book(char *id_out, size_t len)
{
    if (!id_out || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    id_out[0] = '\0';
    char path[96];
    last_book_path(path, sizeof(path));
    char buf[STORAGE_BOOK_ID_MAX + 2]; /* id + optional CR/LF from a hand-edited file */
    size_t n = 0;
    if (read_state_file(path, buf, sizeof(buf) - 1, &n, last_book_check) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    n = last_book_trim(buf, n);
    if (n >= len) {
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
        remove_state_file(path);
        return ESP_OK;
    }
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char cur[STORAGE_BOOK_ID_MAX];
    if (storage_load_last_book(cur, sizeof(cur)) == ESP_OK && strcmp(cur, id) == 0) {
        return ESP_OK; /* unchanged — spare SD / flash */
    }
    return write_state_file(path, id, strlen(id));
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
    progress_path(id, prog, sizeof(prog));
    bookmarks_path(id, bm, sizeof(bm));
    unlink(cache);
    remove_state_file(prog);
    remove_state_file(bm);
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

/*
 * Older firmware copied a built-in sample book, demo.ebk titled 演示小说, onto any
 * empty shelf (SD card or the internal storage partition). The sample is gone from the
 * firmware; delete the copy it left behind, with its progress and bookmarks. Book ids
 * from the transfer page always end in "-" and hex digits, so the id "demo" plus the exact old
 * title and size only ever match that copy.
 */
#define OLD_DEMO_ID    "demo"
#define OLD_DEMO_TITLE "演示小说"
#define OLD_DEMO_SIZE  2734

static void remove_old_demo_book(void)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s%s", s_books_dir, OLD_DEMO_ID, EBK_EXT);
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size != OLD_DEMO_SIZE) {
        return;
    }
    char title[32];
    if (read_title_from_ebk(path, title, sizeof(title), NULL) != ESP_OK ||
        strcmp(title, OLD_DEMO_TITLE) != 0) {
        return;
    }
    esp_err_t err = storage_delete_book(OLD_DEMO_ID);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "removed old sample book %s", path);
    } else {
        ESP_LOGW(TAG, "remove old sample book %s: %s", path, esp_err_to_name(err));
    }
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
    if (s_lfs_storage_ok) {
        int fonts = font_file_cleanup_partials(FONT_DIR);
        if (fonts > 0) {
            ESP_LOGI(TAG, "removed %d unfinished font upload file(s)", fonts);
        }
    }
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

/* ---- Upload steps shared by books ({id}.part → {id}.ebk) and fonts (f<px>.part → f<px>.new) ---- */

static esp_err_t upload_begin_at(const char *part, const char *meta, size_t total_size,
                                 uint32_t crc32, const char *title)
{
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
    if (title) {
        strncpy(m.title, title, sizeof(m.title) - 1);
    }
    return write_meta(meta, &m);
}

static esp_err_t upload_chunk_at(const char *part, const char *meta, size_t offset,
                                 const uint8_t *data, size_t len, uint32_t chunk_crc32)
{
    if (!data || len == 0 || len > (64 * 1024)) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t got = crc32_update(0, data, len);
    if (got != chunk_crc32) {
        return ESP_ERR_INVALID_CRC;
    }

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

/* Received bytes of an upload in progress; ESP_ERR_NOT_FOUND if there is none. */
static esp_err_t upload_progress_at(const char *part, const char *meta, size_t *received,
                                    size_t *total)
{
    upload_meta_t m;
    if (read_meta(meta, &m) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    *total = m.total;
    struct stat st;
    if (stat(part, &st) == 0) {
        *received = (size_t)st.st_size;
    }
    return ESP_OK;
}

/* Whole-file size + CRC against what begin announced. */
static esp_err_t upload_verify_at(const char *part, const char *meta, size_t *len_out)
{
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
        ESP_LOGW(TAG, "commit size mismatch %s got=%u want=%u", part, (unsigned)len,
                 (unsigned)m.total);
        return ESP_ERR_INVALID_SIZE;
    }
    if (crc != m.crc32) {
        ESP_LOGW(TAG, "commit crc mismatch %s got=%08lx want=%08lx", part,
                 (unsigned long)crc, (unsigned long)m.crc32);
        return ESP_ERR_INVALID_CRC;
    }
    *len_out = len;
    return ESP_OK;
}

esp_err_t storage_upload_begin(const char *id, size_t total_size, uint32_t crc32, const char *title)
{
    if (!storage_valid_id(id) || total_size == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (total_size > MAX_UPLOAD) {
        return ESP_ERR_INVALID_SIZE; /* too_large: the reader opens books up to 16 MB */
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

    /* Never write over a book that is already there: two uploads that end up with the
     * same id (the page once made colliding ids for Chinese titles) would otherwise
     * silently replace the first book. Replacing a book is upload-new + delete-old. */
    struct stat est;
    if (stat(ebk, &est) == 0) {
        ESP_LOGW(TAG, "begin: %s already exists", ebk);
        return ESP_ERR_INVALID_STATE;
    }
    return upload_begin_at(part, meta, total_size, crc32, (title && title[0]) ? title : id);
}

esp_err_t storage_upload_chunk(const char *id, size_t offset, const uint8_t *data, size_t len,
                               uint32_t chunk_crc32)
{
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char ebk[160], part[160], meta[160];
    paths_for_id(id, ebk, sizeof(ebk), part, sizeof(part), meta, sizeof(meta));
    return upload_chunk_at(part, meta, offset, data, len, chunk_crc32);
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
    return upload_progress_at(part, meta, received, total);
}

esp_err_t storage_upload_commit(const char *id)
{
    if (!storage_valid_id(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char ebk[160], part[160], meta[160];
    paths_for_id(id, ebk, sizeof(ebk), part, sizeof(part), meta, sizeof(meta));

    size_t len = 0;
    ESP_RETURN_ON_ERROR(upload_verify_at(part, meta, &len), TAG, "verify %s", id);

    /* Require EBK1 magic so half-baked TXT is rejected until M7 converter lands. */
    FILE *f = fopen(part, "rb");
    if (!f) {
        return ESP_FAIL;
    }
    char magic[4];
    size_t n = fread(magic, 1, 4, f);
    fclose(f);
    if (n != 4 || memcmp(magic, "EBK1", 4) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Same rule as begin: never replace an existing book (and never leave a moment where
     * neither the old book nor the new one is under its name). */
    struct stat est;
    if (stat(ebk, &est) == 0) {
        ESP_LOGW(TAG, "commit: %s already exists", ebk);
        return ESP_ERR_INVALID_STATE;
    }
    if (rename(part, ebk) != 0) {
        return ESP_FAIL;
    }
    unlink(meta);
    ESP_LOGI(TAG, "committed %s (%u bytes)", ebk, (unsigned)len);
    return ESP_OK;
}

/* ---- Native fonts uploaded from the 传书 page (font_file.h) ---- */

static bool font_px_ok(int px)
{
    return px >= FONT_FILE_PX_MIN && px <= FONT_FILE_PX_MAX;
}

static void font_paths(int px, char *part, char *meta, char *fresh, char *installed)
{
    (void)font_file_path(part, FONT_PATH_MAX, FONT_DIR, px, FONT_FILE_PART_EXT);
    (void)font_file_path(meta, FONT_PATH_MAX, FONT_DIR, px, FONT_FILE_META_EXT);
    (void)font_file_path(fresh, FONT_PATH_MAX, FONT_DIR, px, FONT_FILE_NEW_EXT);
    (void)font_file_path(installed, FONT_PATH_MAX, FONT_DIR, px, FONT_FILE_EXT);
}

esp_err_t storage_fonts_space(size_t *free_bytes, size_t *total_bytes)
{
    size_t total = 0, used = 0;
    *free_bytes = 0;
    *total_bytes = 0;
    if (!s_lfs_storage_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_ERROR(esp_littlefs_info("storage", &total, &used), TAG, "littlefs info");
    *total_bytes = total;
    *free_bytes = total > used ? total - used : 0;
    return ESP_OK;
}

size_t storage_list_fonts(storage_font_info_t *out, size_t max)
{
    font_file_info_t found[STORAGE_FONTS_MAX];
    size_t n = font_file_list(FONT_DIR, found, STORAGE_FONTS_MAX);
    if (n > STORAGE_FONTS_MAX) {
        n = STORAGE_FONTS_MAX;
    }
    size_t k = 0;
    for (size_t i = 0; i < n && k < max; i++, k++) {
        out[k] = (storage_font_info_t){
            .px = found[i].px,
            .glyphs = found[i].glyphs,
            .bytes = found[i].bytes,
            .pending = found[i].pending,
        };
    }
    return k;
}

esp_err_t storage_font_upload_begin(int px, size_t total_size, uint32_t crc32)
{
    if (!font_px_ok(px) || total_size <= FONT_FILE_HDR_BYTES || total_size > MAX_UPLOAD) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_lfs_storage_ok || mkdir_p(FONT_DIR) != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    char part[FONT_PATH_MAX], meta[FONT_PATH_MAX], fresh[FONT_PATH_MAX], inst[FONT_PATH_MAX];
    font_paths(px, part, meta, fresh, inst);
    /* An unfinished upload of this size gives its space back first. */
    unlink(part);
    unlink(meta);
    size_t free_b = 0, total = 0;
    if (storage_fonts_space(&free_b, &total) == ESP_OK && total > 0 &&
        total_size + 8192 > free_b) {
        return ESP_ERR_NO_MEM;
    }
    return upload_begin_at(part, meta, total_size, crc32, "");
}

esp_err_t storage_font_upload_chunk(int px, size_t offset, const uint8_t *data, size_t len,
                                    uint32_t chunk_crc32)
{
    if (!font_px_ok(px)) {
        return ESP_ERR_INVALID_ARG;
    }
    char part[FONT_PATH_MAX], meta[FONT_PATH_MAX], fresh[FONT_PATH_MAX], inst[FONT_PATH_MAX];
    font_paths(px, part, meta, fresh, inst);
    return upload_chunk_at(part, meta, offset, data, len, chunk_crc32);
}

esp_err_t storage_font_upload_status(int px, size_t *received, size_t *total, bool *exists)
{
    if (!font_px_ok(px) || !received || !total || !exists) {
        return ESP_ERR_INVALID_ARG;
    }
    *received = 0;
    *total = 0;
    *exists = false;
    char part[FONT_PATH_MAX], meta[FONT_PATH_MAX], fresh[FONT_PATH_MAX], inst[FONT_PATH_MAX];
    font_paths(px, part, meta, fresh, inst);
    /* The size is usually installed already (replacing a font), so an upload in
     * progress wins over the existing file. */
    if (upload_progress_at(part, meta, received, total) == ESP_OK) {
        return ESP_OK;
    }
    struct stat st;
    if (stat(fresh, &st) == 0 || stat(inst, &st) == 0) {
        *exists = true;
        *received = (size_t)st.st_size;
        *total = (size_t)st.st_size;
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t storage_font_upload_commit(int px, uint32_t *glyphs_out)
{
    if (!font_px_ok(px)) {
        return ESP_ERR_INVALID_ARG;
    }
    char part[FONT_PATH_MAX], meta[FONT_PATH_MAX], fresh[FONT_PATH_MAX], inst[FONT_PATH_MAX];
    font_paths(px, part, meta, fresh, inst);

    size_t len = 0;
    ESP_RETURN_ON_ERROR(upload_verify_at(part, meta, &len), TAG, "verify f%d", px);
    font_file_err_t ferr = font_file_check(part, px, glyphs_out);
    if (ferr != FONT_FILE_OK) {
        ESP_LOGW(TAG, "f%d upload is not a %d px font file (check %d)", px, px, (int)ferr);
        unlink(part);
        unlink(meta);
        return ESP_ERR_INVALID_ARG;
    }
    /* f<px>.bin may be open in the font module; the UI task swaps it in
     * (storage_fonts_install_pending) after closing the fonts. */
    unlink(fresh);
    if (rename(part, fresh) != 0) {
        return ESP_FAIL;
    }
    unlink(meta);
    ESP_LOGI(TAG, "font f%d.bin uploaded (%u bytes), waiting to install", px, (unsigned)len);
    return ESP_OK;
}

int storage_fonts_install_pending(void)
{
    if (!s_lfs_storage_ok) {
        return 0;
    }
    int n = font_file_install_pending(FONT_DIR);
    if (n > 0) {
        ESP_LOGI(TAG, "installed %d uploaded font file(s) in %s", n, FONT_DIR);
    }
    return n;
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
