/* Host stand-in for the espressif/qrcode component (only what gfx.c uses). */
#pragma once
#include <stdbool.h>
#include "esp_err.h"

typedef const void *esp_qrcode_handle_t;

#define ESP_QRCODE_ECC_LOW 0

typedef struct {
    void (*display_func)(esp_qrcode_handle_t qrcode);
    int max_qrcode_version;
    int qrcode_ecc_level;
} esp_qrcode_config_t;

#define ESP_QRCODE_CONFIG_DEFAULT()                                                            \
    (esp_qrcode_config_t) { .display_func = 0, .max_qrcode_version = 10, .qrcode_ecc_level = 0 }

esp_err_t esp_qrcode_generate(esp_qrcode_config_t *cfg, const char *text);
int esp_qrcode_get_size(esp_qrcode_handle_t qrcode);
bool esp_qrcode_get_module(esp_qrcode_handle_t qrcode, int x, int y);

/* Test hooks: every text passed to esp_qrcode_generate. */
#define HOST_QR_MAX 4
extern char host_qr_text[HOST_QR_MAX][128];
extern int host_qr_count;
