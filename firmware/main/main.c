/*
 * eReader app: bookshelf UI (portrait 552×768) + reading entry + SoftAP transfer.
 * Keys: PREV=Left OK=Home NEXT=Right POWER (docs §4).
 *
 * Power / resume (docs §4–5):
 *   - Cold boot → reopen the last-read book at its saved offset (else bookshelf).
 *   - Idle for CONFIG_EREADER_DEEP_SLEEP_IDLE_MS → snapshot UI to RTC memory,
 *     flush progress, deep sleep with the page left on the e-ink; any key wakes.
 *   - 息屏 (POWER) → lock poster, then deep sleep with only POWER as wake source.
 *   - Wake → rebuild UI from RTC without redrawing, then replay the wake key.
 */
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "epd_driver.h"
#include "input.h"
#include "power.h"
#include "storage.h"
#include "ui.h"

static const char *TAG = "app";

_Static_assert(sizeof(ui_resume_state_t) <= POWER_RTC_PAYLOAD_MAX,
               "ui_resume_state_t must fit in RTC payload");

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* Too large for main task stack. */
static ui_state_t s_ui;

static void enter_deep_sleep(ui_state_t *ui, bool power_key_only)
{
    ui_flush_progress(ui);

    ui_resume_state_t snap;
    ui_snapshot(ui, &snap);
    (void)power_rtc_save(&snap, sizeof(snap));

    uint64_t mask = power_key_only ? (1ULL << input_key_gpio(INPUT_KEY_POWER))
                                   : input_all_keys_gpio_mask();
    ESP_LOGI(TAG, "sleep screen=%d book=%s off=%u wake=%s", (int)snap.screen,
             snap.has_book ? snap.book_id : "-", (unsigned)snap.text_offset,
             power_key_only ? "POWER" : "any key");
    esp_err_t err = power_deep_sleep(mask, input_active_low());
    /* Only reached on failure: stay awake, keep polling. */
    ESP_LOGE(TAG, "deep sleep failed: %s", esp_err_to_name(err));
}

/* Cold boot: docs §4 “开机直接回到上次读的书和页”. */
static void boot_cold(ui_state_t *ui)
{
    char last[STORAGE_BOOK_ID_MAX];
    if (storage_load_last_book(last, sizeof(last)) == ESP_OK) {
        esp_err_t err = ui_open_book_by_id(ui, last);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "resumed last book %s", last);
            return;
        }
        ESP_LOGW(TAG, "last book %s: %s → bookshelf", last, esp_err_to_name(err));
    }
    esp_err_t err = ui_show_bookshelf(ui);
    ESP_LOGI(TAG, "bookshelf shown (%s) books=%u", esp_err_to_name(err),
             (unsigned)ui->book_count);
}

/* Deep-sleep wake: panel still shows the last screen, so rebuild RAM only. */
static bool boot_resume(ui_state_t *ui)
{
    ui_resume_state_t snap;
    if (!power_rtc_load(&snap, sizeof(snap))) {
        return false;
    }
    if (ui_resume(ui, &snap, false) != ESP_OK) {
        return false;
    }
    input_key_t key;
    if (power_wake_cause() == POWER_WAKE_KEY &&
        input_key_from_gpio_mask(power_wake_gpio_mask(), &key)) {
        /* Docs §4 “唤醒键不能丢”: replay the key that woke us. */
        input_inject_wake(key);
    }
    return true;
}

void app_main(void)
{
    power_init();

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_LOGI(TAG, "eReader boot (wake=%d)", (int)power_wake_cause());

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

    ui_state_t *ui = &s_ui;
    err = ui_init(ui);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ui_init: %s", esp_err_to_name(err));
        return;
    }

    bool resumed = false;
    if (power_wake_cause() != POWER_WAKE_COLD) {
        resumed = boot_resume(ui);
        if (!resumed) {
            ESP_LOGW(TAG, "no usable RTC snapshot — cold path");
        }
    }
    if (!resumed) {
        boot_cold(ui);
    }
    power_rtc_clear();

    const uint32_t idle_sleep_ms = power_idle_sleep_ms();
    int64_t last_activity = now_ms();

    while (1) {
        input_event_t ev;
        if (input_poll(&ev)) {
            ESP_LOGI(TAG, "key=%d type=%d screen=%d cursor=%d", (int)ev.key, (int)ev.type,
                     (int)ui->screen, ui->cursor);
            ui_handle_event(ui, &ev);
            /* Refreshes block for a while; count idle from when they finish. */
            last_activity = now_ms();
        }
        ui_tick(ui);

        if (idle_sleep_ms > 0 && ui_can_sleep(ui) && !input_any_down()) {
            if (ui->screen == UI_SCREEN_BLANK) {
                /* 息屏: poster is already on the panel; only POWER may wake. */
                enter_deep_sleep(ui, true);
                last_activity = now_ms();
            } else if (now_ms() - last_activity >= (int64_t)idle_sleep_ms) {
                /* Idle: same as pressing POWER — show the lock-screen poster, then
                 * the 息屏 branch above puts us to sleep (POWER wakes, back to the page). */
                ESP_LOGI(TAG, "idle %u ms → 息屏", (unsigned)idle_sleep_ms);
                (void)ui_enter_blank(ui);
                last_activity = now_ms();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
