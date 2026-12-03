#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TRANSFER_PROTOCOL_VERSION 1
#define TRANSFER_FIRMWARE_VERSION "0.6.0-m6"

/** Debug SoftAP identity (fixed SSID / password / AP IP for lab bring-up). */
#define TRANSFER_AP_SSID     "EReader-DBG"
#define TRANSFER_AP_PASSWORD "33355555"
#define TRANSFER_AP_IP       "192.168.7.1"

typedef struct {
    char ssid[32];
    char password[17];
    char ip[16];
} transfer_ap_info_t;

typedef void (*transfer_upload_cb_t)(const char *book_id, const char *title, size_t bytes, void *user);

typedef struct {
    transfer_upload_cb_t on_committed;
    void *user;
} transfer_config_t;

/**
 * SoftAP TRANSFER_AP_SSID + HTTP at http://TRANSFER_AP_IP/
 * Serves LittleFS static page and docs §6 /api/* routes.
 */
esp_err_t transfer_start(const transfer_config_t *cfg);
esp_err_t transfer_stop(void);
esp_err_t transfer_get_ap_info(transfer_ap_info_t *out);

#ifdef __cplusplus
}
#endif
