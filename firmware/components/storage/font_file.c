/*
 * Native font files in the fonts folder: checks, listing and installing uploads.
 * See font_file.h. No ESP-IDF here (host tests: test_host/test_font_file.c).
 */
#include "font_file.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t rd_u32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

font_file_err_t font_file_check_header(const uint8_t *hdr, size_t file_size, int px,
                                       uint32_t *glyphs_out)
{
    if (glyphs_out) {
        *glyphs_out = 0;
    }
    if (!hdr || file_size < FONT_FILE_HDR_BYTES) {
        return FONT_FILE_ERR_SIZE;
    }
    if (memcmp(hdr, "EFN1", 4) != 0) {
        return FONT_FILE_ERR_MAGIC;
    }
    int fpx = hdr[4] | (hdr[5] << 8);
    int row_bytes = hdr[6] | (hdr[7] << 8);
    uint32_t count = rd_u32(hdr + 8);
    if (fpx != px || px < FONT_FILE_PX_MIN || px > FONT_FILE_PX_MAX ||
        row_bytes != (px + 7) / 8) {
        return FONT_FILE_ERR_PX;
    }
    if (count == 0 || count > FONT_FILE_GLYPHS_MAX) {
        return FONT_FILE_ERR_SIZE;
    }
    uint64_t want = FONT_FILE_HDR_BYTES + (uint64_t)count * 4u +
                    (uint64_t)count * (uint64_t)row_bytes * (uint64_t)px;
    if ((uint64_t)file_size != want) {
        return FONT_FILE_ERR_SIZE;
    }
    if (glyphs_out) {
        *glyphs_out = count;
    }
    return FONT_FILE_OK;
}

font_file_err_t font_file_check(const char *path, int px, uint32_t *glyphs_out)
{
    if (glyphs_out) {
        *glyphs_out = 0;
    }
    struct stat st;
    if (!path || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return FONT_FILE_ERR_IO;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return FONT_FILE_ERR_IO;
    }
    uint8_t hdr[FONT_FILE_HDR_BYTES];
    uint32_t count = 0;
    font_file_err_t err = FONT_FILE_ERR_SIZE;
    if (fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr)) {
        err = font_file_check_header(hdr, (size_t)st.st_size, px, &count);
    }
    /* Code points must be strictly ascending: font.c binary-searches them. */
    uint8_t buf[256 * 4];
    uint32_t prev = 0;
    for (uint32_t done = 0; err == FONT_FILE_OK && done < count;) {
        uint32_t n = count - done;
        if (n > sizeof(buf) / 4) {
            n = sizeof(buf) / 4;
        }
        if (fread(buf, 4, n, f) != n) {
            err = FONT_FILE_ERR_IO;
            break;
        }
        for (uint32_t i = 0; i < n; i++) {
            uint32_t cp = rd_u32(buf + i * 4);
            if ((done + i) > 0 && cp <= prev) {
                err = FONT_FILE_ERR_ORDER;
                break;
            }
            prev = cp;
        }
        done += n;
    }
    fclose(f);
    if (err == FONT_FILE_OK && glyphs_out) {
        *glyphs_out = count;
    }
    return err;
}

int font_file_px_from_name(const char *name, const char *ext)
{
    if (!name || !ext || name[0] != 'f') {
        return -1;
    }
    size_t n = strlen(name);
    size_t e = strlen(ext);
    if (n <= 1 + e || strcmp(name + n - e, ext) != 0) {
        return -1;
    }
    int px = 0;
    size_t digits = n - 1 - e;
    if (digits > 2) {
        return -1;
    }
    for (size_t i = 1; i < 1 + digits; i++) {
        if (name[i] < '0' || name[i] > '9') {
            return -1;
        }
        px = px * 10 + (name[i] - '0');
    }
    if (name[1] == '0' || px < FONT_FILE_PX_MIN || px > FONT_FILE_PX_MAX) {
        return -1;
    }
    return px;
}

bool font_file_path(char *buf, size_t len, const char *dir, int px, const char *ext)
{
    int n = snprintf(buf, len, "%s/f%d%s", dir, px, ext);
    return n > 0 && (size_t)n < len;
}

size_t font_file_list(const char *dir, font_file_info_t *out, size_t max)
{
    /* One entry per px: index by px, then compact. */
    font_file_info_t by_px[FONT_FILE_PX_MAX + 1];
    memset(by_px, 0, sizeof(by_px));
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        bool pending = false;
        int px = font_file_px_from_name(ent->d_name, FONT_FILE_EXT);
        if (px < 0) {
            px = font_file_px_from_name(ent->d_name, FONT_FILE_NEW_EXT);
            pending = true;
        }
        if (px < 0 || (by_px[px].px && !pending)) {
            continue; /* not a font, or .bin after its .new was already taken */
        }
        char path[300];
        uint32_t glyphs = 0;
        struct stat st;
        if (!font_file_path(path, sizeof(path), dir, px, pending ? FONT_FILE_NEW_EXT : FONT_FILE_EXT) ||
            stat(path, &st) != 0) {
            continue;
        }
        /* Header + length only: listing must stay quick. */
        FILE *f = fopen(path, "rb");
        uint8_t hdr[FONT_FILE_HDR_BYTES];
        bool ok = f && fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
                  font_file_check_header(hdr, (size_t)st.st_size, px, &glyphs) == FONT_FILE_OK;
        if (f) {
            fclose(f);
        }
        if (!ok) {
            continue;
        }
        by_px[px] = (font_file_info_t){
            .px = px, .glyphs = glyphs, .bytes = (size_t)st.st_size, .pending = pending};
    }
    closedir(d);
    size_t found = 0;
    for (int px = FONT_FILE_PX_MIN; px <= FONT_FILE_PX_MAX; px++) {
        if (!by_px[px].px) {
            continue;
        }
        if (out && found < max) {
            out[found] = by_px[px];
        }
        found++;
    }
    return found;
}

int font_file_install_pending(const char *dir)
{
    int installed = 0;
    for (int px = FONT_FILE_PX_MIN; px <= FONT_FILE_PX_MAX; px++) {
        char src[300], dst[300];
        if (!font_file_path(src, sizeof(src), dir, px, FONT_FILE_NEW_EXT) ||
            !font_file_path(dst, sizeof(dst), dir, px, FONT_FILE_EXT)) {
            continue;
        }
        struct stat st;
        if (stat(src, &st) != 0) {
            continue;
        }
        if (font_file_check(src, px, NULL) != FONT_FILE_OK) {
            unlink(src); /* commit checked it; a damaged one must not replace a good font */
            continue;
        }
        /* rename() over an existing file is not guaranteed on every VFS: remove first. */
        unlink(dst);
        if (rename(src, dst) == 0) {
            installed++;
        }
    }
    return installed;
}

int font_file_cleanup_partials(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    int removed = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        int px = font_file_px_from_name(ent->d_name, FONT_FILE_PART_EXT);
        if (px < 0) {
            px = font_file_px_from_name(ent->d_name, FONT_FILE_META_EXT);
        }
        if (px < 0) {
            continue;
        }
        char path[300];
        if (snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name) < (int)sizeof(path) &&
            unlink(path) == 0) {
            removed++;
        }
    }
    closedir(d);
    return removed;
}
