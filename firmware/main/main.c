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
 *   - Battery low (no USB) → save progress, low-battery screen, deep sleep with
 *     only POWER as wake source. POWER wakes it once charged (or on USB) and
 *     redraws the screen from before; still flat → straight back to sleep.
 */
#include <stdio.h>

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "epd_driver.h"
#include "gfx.h"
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

/* ext1 wakes on POWER low: a press still held would wake us straight back up. */
static void wait_power_released(void)
{
    int gpio = input_key_gpio(INPUT_KEY_POWER);
    int pressed = input_active_low() ? 0 : 1;
    for (int i = 0; i < 250 && gpio >= 0 && gpio_get_level((gpio_num_t)gpio) == pressed; i++) {
        (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(20)); /* up to 5 s */
    }
}

static esp_err_t low_battery_sleep(void)
{
    wait_power_released();
    return power_low_battery_sleep(1ULL << input_key_gpio(INPUT_KEY_POWER), input_active_low());
}

/*
 * Battery too low: save, show the low-battery screen and sleep until POWER.
 * `snapshot` keeps the screen to come back to (false at boot, where the RTC
 * snapshot from the previous sleep, if any, is still the right one).
 */
static void enter_low_battery_sleep(ui_state_t *ui, bool snapshot)
{
    power_battery_log();
    ui_flush_progress(ui);
    if (snapshot) {
        ui_resume_state_t snap;
        ui_snapshot(ui, &snap);
        (void)power_rtc_save(&snap, sizeof(snap));
    }
    (void)ui_show_low_battery(ui);
    ESP_LOGW(TAG, "low battery → deep sleep (POWER wakes)");
    esp_err_t err = low_battery_sleep();
    ESP_LOGE(TAG, "low-battery sleep failed: %s", esp_err_to_name(err));
}

/* Cold boot: docs §4 “开机直接回到上次读的书和页”. */
static void boot_cold(ui_state_t *ui)
{
    char last[STORAGE_BOOK_ID_MAX];
    /* The panel may still show the lock-screen poster; only the four-colour
     * waveform clears its yellow/red, same as waking from 息屏. */
    ui_flush_next_otp();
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

/* Deep-sleep wake: panel still shows the last screen, so rebuild RAM only.
 * After a low-battery sleep it shows that screen instead: redraw, and don't
 * replay POWER (it would only 息屏 again). */
static bool boot_resume(ui_state_t *ui, bool after_low_battery)
{
    ui_resume_state_t snap;
    if (!power_rtc_load(&snap, sizeof(snap))) {
        return false;
    }
    if (after_low_battery) {
        if (snap.screen == UI_SCREEN_BLANK) {
            snap.screen = snap.blank_prev; /* went flat during 息屏: back to the page */
        }
        ui_flush_next_clean();
        return ui_resume(ui, &snap, true) == ESP_OK;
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

#if CONFIG_EREADER_BENCH_CONSOLE
/*
 * Bench console on the console port (same as the log): one command per line.
 * Built when CONFIG_EREADER_BENCH_CONSOLE is set (menuconfig → eReader debug).
 *   n / p / ok / okl / pw   inject NEXT, PREV, OK, OK-long, POWER
 *   nn COUNT                inject COUNT NEXT presses back to back
 *   wave [V B W VSN1]       show / set the experimental fast waveform
 *   full                    OTP four-colour redraw of the current screen
 *   white / whitefull       blank white screen via fast / OTP refresh
 *   touch [COUNT SCANS]     show / set touch-ups for freshly whitened pixels
 *   wakepll HEX             OTP PLL for wake from poster (0 = fast wash)
 *   rstms MS                RST low time before OTP refreshes
 *   pagetime 0|1            per-stage timing line for every fast refresh
 *   keepinit 0|1            fast refresh warm path (skip the panel reset) off / on
 *   fastio 0|1              BUSY interrupt + frame DMA pipeline off / on
 *   scheme N                fast refresh scheme 0–3 (= menu 刷新方案 A–D, not saved)
 *   posterpll HEX           OTP PLL for the lock-screen poster (0 = dynamic)
 *   inv                     next fast refresh drives every pixel
 *   cleanevery [N]          show / set the black/white wash every N page turns (0 = off)
 *   sleep 0|1               disable / enable the idle sleep
 *   bat                     battery voltage, charge and USB state
 *   lowbat                  run the low-battery path now (screen + sleep)
 */
static bool s_bench_nosleep;

static void bench_key(ui_state_t *ui, input_key_t key, input_evt_type_t type)
{
    input_event_t ev = {.key = key, .type = type};
    ESP_LOGI(TAG, "bench key=%d type=%d", (int)key, (int)type);
    ui_handle_event(ui, &ev);
}

static bool bench_poll(ui_state_t *ui)
{
    static bool inited;
    static char line[64];
    static int len;
    if (!inited) {
        inited = true;
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
        usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
        if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
#else
        if (uart_driver_install(UART_NUM_0, 512, 0, 0, NULL, 0) != ESP_OK) {
#endif
            ESP_LOGW(TAG, "bench console unavailable");
        }
    }
    bool acted = false;
    uint8_t ch;
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    while (usb_serial_jtag_read_bytes(&ch, 1, 0) == 1) {
#else
    while (uart_read_bytes(UART_NUM_0, &ch, 1, 0) == 1) {
#endif
        if (ch != '\n' && ch != '\r') {
            if (len < (int)sizeof(line) - 1) {
                line[len++] = (char)ch;
            }
            continue;
        }
        if (len == 0) {
            continue;
        }
        line[len] = 0;
        len = 0;
        acted = true;
        int a = -1, b = -1, c = -1, d = -1;
        if (!strcmp(line, "n")) {
            bench_key(ui, INPUT_KEY_NEXT, INPUT_EVT_SHORT);
        } else if (!strcmp(line, "p")) {
            bench_key(ui, INPUT_KEY_PREV, INPUT_EVT_SHORT);
        } else if (!strcmp(line, "ok")) {
            bench_key(ui, INPUT_KEY_OK, INPUT_EVT_SHORT);
        } else if (!strcmp(line, "okl")) {
            bench_key(ui, INPUT_KEY_OK, INPUT_EVT_LONG);
        } else if (!strcmp(line, "pw")) {
            bench_key(ui, INPUT_KEY_POWER, INPUT_EVT_SHORT);
        } else if (sscanf(line, "nn %d", &a) == 1) {
            int64_t t0 = now_ms();
            for (int i = 0; i < a; i++) {
                bench_key(ui, INPUT_KEY_NEXT, INPUT_EVT_SHORT);
            }
            ESP_LOGI(TAG, "bench nn %d done in %lld ms", a, (long long)(now_ms() - t0));
        } else if (!strncmp(line, "wave", 4)) {
            sscanf(line + 4, "%d %d %d %x", &a, &b, &c, &d);
            if (a >= 0 || b >= 0 || c >= 0 || d >= 0) {
                epd_fast_set_wave(a, b, c, d);
            }
            epd_fast_get_wave(&a, &b, &c, &d);
            ESP_LOGW(TAG, "bench wave v=%d P%d N%d VSN_1=0x%02X", a, b, c, d);
        } else if (!strcmp(line, "full")) {
            esp_err_t e = gfx_flush_full(&ui->gfx);
            epd_fast_invalidate();
            ESP_LOGW(TAG, "bench OTP full redraw: %s", esp_err_to_name(e));
        } else if (!strcmp(line, "white") || !strcmp(line, "whitefull")) {
            gfx_clear(&ui->gfx, EPD_COLOR_WHITE);
            esp_err_t e = line[5] ? gfx_flush_full(&ui->gfx) : gfx_flush_fast(&ui->gfx);
            if (line[5]) {
                epd_fast_invalidate();
            }
            ESP_LOGW(TAG, "bench %s done: %s", line, esp_err_to_name(e));
        } else if (!strncmp(line, "touch", 5)) {
            sscanf(line + 5, "%d %d", &a, &b);
            if (a >= 0 || b >= 0) {
                epd_fast_set_touch(a, b);
            }
            epd_fast_get_touch(&a, &b);
            ESP_LOGW(TAG, "bench touch count=%d N%d", a, b);
        } else if (sscanf(line, "rstms %d", &a) == 1) {
            epd_set_otp_reset_ms((uint32_t)a);
        } else if (sscanf(line, "posterpll %x", &a) == 1) {
            ui_set_poster_pll(a);
        } else if (sscanf(line, "wakepll %x", &a) == 1) {
            ui_set_wake_pll(a);
        } else if (!strcmp(line, "inv")) {
            epd_fast_invalidate();
            ESP_LOGW(TAG, "bench history cleared");
        } else if (sscanf(line, "pagetime %d", &a) == 1) {
            epd_perf_set_enabled(a != 0);
        } else if (!strcmp(line, "pagetime")) {
            ESP_LOGW(TAG, "bench pagetime %d", (int)epd_perf_enabled());
        } else if (sscanf(line, "keepinit %d", &a) == 1) {
            epd_fast_set_keep_init(a != 0);
        } else if (!strcmp(line, "keepinit")) {
            ESP_LOGW(TAG, "bench keepinit %d", (int)epd_fast_get_keep_init());
        } else if (sscanf(line, "scheme %d", &a) == 1) {
            epd_fast_set_scheme(a);
        } else if (sscanf(line, "fastio %d", &a) == 1) {
            epd_set_fast_io(a != 0);
        } else if (!strcmp(line, "bat")) {
            power_battery_poll();
            power_battery_log();
        } else if (!strcmp(line, "lowbat")) {
            enter_low_battery_sleep(ui, true);
        } else if (sscanf(line, "cleanevery %d", &a) == 1) {
            ui_set_clean_every(ui, a);
        } else if (!strcmp(line, "cleanevery")) {
            ESP_LOGW(TAG, "bench cleanevery %d (page turns since last wash: %d)", ui->clean_every,
                     ui->ghost_turns);
        } else if (sscanf(line, "sleep %d", &a) == 1) {
            s_bench_nosleep = (a == 0);
            ESP_LOGW(TAG, "bench idle sleep %s", s_bench_nosleep ? "off" : "on");
        } else {
            ESP_LOGW(TAG, "bench ? '%s'", line);
        }
    }
    return acted;
}
#else
static const bool s_bench_nosleep = false;

static bool bench_poll(ui_state_t *ui)
{
    (void)ui;
    return false;
}
#endif /* CONFIG_EREADER_BENCH_CONSOLE */

void app_main(void)
{
    power_init();

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_LOGI(TAG, "eReader boot (wake=%d)", (int)power_wake_cause());

    (void)esp_task_wdt_add(NULL);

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

    /* power_init() took a first battery reading. */
    const bool lowbat_wake = power_woke_from_low_battery();
    if (lowbat_wake && !power_battery_can_resume()) {
        /* POWER pressed on the low-battery screen, still not charged: it is
         * still on the panel, so go straight back to sleep. */
        power_battery_log();
        ESP_LOGW(TAG, "still low battery → back to sleep");
        (void)low_battery_sleep();
    } else if (!lowbat_wake && power_battery_low()) {
        /* Nothing drawn yet and the panel may still show the colour poster:
         * have the low-battery screen wash it like one. */
        ui_flush_next_otp();
        enter_low_battery_sleep(ui, false);
    }

    bool resumed = false;
    if (power_wake_cause() != POWER_WAKE_COLD) {
        resumed = boot_resume(ui, lowbat_wake);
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
        if (bench_poll(ui)) {
            last_activity = now_ms();
        }
        ui_tick(ui);

        power_battery_poll();
        if (power_battery_low()) {
            enter_low_battery_sleep(ui, true);
            last_activity = now_ms();
        }

        if (idle_sleep_ms > 0 && !s_bench_nosleep && ui_can_sleep(ui) && !input_any_down()) {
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
        (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
