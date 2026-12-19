/*
 * Host QR stand-in: a placeholder of the right size (version from the
 * byte-mode, ECC-low capacity; three finder squares, the rest a hash pattern),
 * not a scannable code. The test only needs its size and the encoded text.
 */
#include "qrcode.h"

#include <stdint.h>
#include <string.h>

char host_qr_text[HOST_QR_MAX][128];
int host_qr_count;

static int s_size;

int esp_qrcode_get_size(esp_qrcode_handle_t q)
{
    (void)q;
    return s_size;
}

static bool in_finder(int x, int y, int ox, int oy)
{
    int dx = x - ox, dy = y - oy;
    if (dx < 0 || dy < 0 || dx > 6 || dy > 6) {
        return false;
    }
    return dx == 0 || dy == 0 || dx == 6 || dy == 6 || (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4);
}

bool esp_qrcode_get_module(esp_qrcode_handle_t q, int x, int y)
{
    (void)q;
    int n = s_size;
    if (in_finder(x, y, 0, 0) || in_finder(x, y, n - 7, 0) || in_finder(x, y, 0, n - 7)) {
        return true;
    }
    if ((x < 8 && y < 8) || (x >= n - 8 && y < 8) || (x < 8 && y >= n - 8)) {
        return false;
    }
    uint32_t h = (uint32_t)(x * 73856093) ^ (uint32_t)(y * 19349663);
    return (h >> 7) & 1;
}

static esp_err_t encode(const esp_qrcode_config_t *cfg, const char *text)
{
    static const int cap_low[] = {17, 32, 53, 78, 106, 134, 154, 192, 230, 271};
    size_t len = strlen(text);
    for (int v = 1; v <= cfg->max_qrcode_version && v <= 10; v++) {
        if (len <= (size_t)cap_low[v - 1]) {
            s_size = 17 + 4 * v;
            return ESP_OK;
        }
    }
    return ESP_FAIL;
}

esp_err_t esp_qrcode_generate(esp_qrcode_config_t *cfg, const char *text)
{
    if (host_qr_count < HOST_QR_MAX) {
        strncpy(host_qr_text[host_qr_count], text, sizeof(host_qr_text[0]) - 1);
    }
    host_qr_count++;
    esp_err_t err = encode(cfg, text);
    if (err == ESP_OK && cfg->display_func) {
        cfg->display_func(&s_size);
    }
    return err;
}
