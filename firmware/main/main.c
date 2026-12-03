/*
 * M6 SoftAP transfer bring-up: EReader-DBG + http://192.168.7.1/
 * Panel shows SSID / password / URL; refresh again after a successful commit.
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "epd_driver.h"
#include "panel_status.h"
#include "transfer.h"

static const char *TAG = "app";

static void on_committed(const char *book_id, const char *title, size_t bytes, void *user)
{
    (void)user;
    (void)title;
    ESP_LOGI(TAG, "book committed id=%s bytes=%u", book_id, (unsigned)bytes);
    char l1[40], l2[40], l3[40];
    snprintf(l1, sizeof(l1), "OK %s", book_id);
    snprintf(l2, sizeof(l2), "%u bytes", (unsigned)bytes);
    snprintf(l3, sizeof(l3), "http://%s", TRANSFER_AP_IP);
    /* Full refresh is slow — only after commit, not per chunk. */
    (void)panel_status_show(l1, l2, l3);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_LOGI(TAG, "eReader SoftAP transfer (M6) protocol=%d fw=%s",
             TRANSFER_PROTOCOL_VERSION, TRANSFER_FIRMWARE_VERSION);

    err = epd_init(NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epd_init failed: %s (continuing without panel status)",
                 esp_err_to_name(err));
    }

    transfer_config_t cfg = {
        .on_committed = on_committed,
        .user = NULL,
    };
    err = transfer_start(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "transfer_start failed: %s", esp_err_to_name(err));
        return;
    }

    transfer_ap_info_t ap;
    transfer_get_ap_info(&ap);
    ESP_LOGI(TAG, "Join Wi-Fi SSID=%s password=%s then open http://%s/",
             ap.ssid, ap.password, ap.ip);

    char line2[40];
    char line3[40];
    snprintf(line2, sizeof(line2), "PWD %s", ap.password);
    snprintf(line3, sizeof(line3), "http://%s", TRANSFER_AP_IP);
    (void)panel_status_show(ap.ssid, line2, line3);

    while (1) {
        ESP_LOGI(TAG, "transfer idle SSID=%s URL=http://%s/", ap.ssid, TRANSFER_AP_IP);
        vTaskDelay(pdMS_TO_TICKS(30000));
    }
}
