#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TRANSFER_PROTOCOL_VERSION 1
#define TRANSFER_FIRMWARE_VERSION "0.6.0-m6"

/**
 * SoftAP identity — fixed by design (no per-device random password / NVS).
 * Keep docs §6 and web/README.md in sync if these change.
 */
#define TRANSFER_AP_SSID     "EReader-DBG"
#define TRANSFER_AP_PASSWORD "33355555"
#define TRANSFER_AP_IP       "192.168.7.1"

typedef struct {
    char ssid[32];
    char password[17];
    char ip[16];
} transfer_ap_info_t;

typedef void (*transfer_upload_cb_t)(const char *book_id, const char *title, size_t bytes, void *user);

/** Fired when SoftAP station count changes (0 = 等待连接, >0 = 已连接). */
typedef void (*transfer_sta_cb_t)(int sta_count, void *user);

/**
 * Fired (on the httpd task) when a font file f<px>.bin was uploaded. It waits as
 * f<px>.new: the UI task closes the fonts (font_ext_reset) and installs it
 * (storage_fonts_install_pending).
 */
typedef void (*transfer_font_cb_t)(int px, void *user);

typedef struct {
    transfer_upload_cb_t on_committed;
    transfer_sta_cb_t on_sta_change;
    transfer_font_cb_t on_font_committed;
    void *user;
} transfer_config_t;

/**
 * SoftAP TRANSFER_AP_SSID + HTTP at http://TRANSFER_AP_IP/
 * Serves the embedded 传书 page (web/index.html, gzipped) and docs §6 /api/ routes.
 */
esp_err_t transfer_start(const transfer_config_t *cfg);
esp_err_t transfer_stop(void);
esp_err_t transfer_get_ap_info(transfer_ap_info_t *out);

/** Current SoftAP associated station count. */
int transfer_get_sta_count(void);

/**
 * Monotonic ms of last SoftAP/HTTP activity (start, STA join/leave, or HTTP).
 * Used by UI for 5-minute idle auto-close.
 */
int64_t transfer_last_activity_ms(void);

#ifdef __cplusplus
}
#endif
