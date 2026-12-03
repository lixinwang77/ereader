/*
 * eReader app: bookshelf UI (portrait 552×768) + reading entry + SoftAP transfer.
 * Keys: PREV=Left OK=Home NEXT=Right POWER (docs §4).
 */
#include <stdio.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "epd_driver.h"
#include "input.h"
#include "storage.h"
#include "ui.h"

static const char *TAG = "app";

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_LOGI(TAG, "eReader bookshelf UI boot");

    err = storage_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "storage_init: %s", esp_err_to_name(err));
        return;
    }

    err = epd_init(NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epd_init: %s", esp_err_to_name(err));
        /* Continue — serial still usable for debug */
    }

    err = input_init(NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "input_init: %s", esp_err_to_name(err));
    }

    /* Too large for main task stack. */
    static ui_state_t ui;
    err = ui_init(&ui);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ui_init: %s", esp_err_to_name(err));
        return;
    }

    err = ui_show_bookshelf(&ui);
    ESP_LOGI(TAG, "bookshelf shown (%s) books=%u", esp_err_to_name(err),
             (unsigned)ui.book_count);

    while (1) {
        input_event_t ev;
        if (input_poll(&ev)) {
            ESP_LOGI(TAG, "key=%d type=%d screen=%d cursor=%d", (int)ev.key, (int)ev.type,
                     (int)ui.screen, ui.cursor);
            ui_handle_event(&ui, &ev);
        }
        ui_tick(&ui);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
