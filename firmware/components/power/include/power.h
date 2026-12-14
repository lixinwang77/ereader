#pragma once

/*
 * power — deep sleep + ext1 key wake + RTC-retained app state (docs §5).
 *
 * Flow:
 *   boot → power_init()           read wake cause / ext1 status, release RTC IO
 *        → power_rtc_state()      valid only after a deep-sleep wake
 *   idle → power_rtc_commit()     stamp state (magic + CRC) in RTC slow memory
 *        → power_deep_sleep()     ext1 wake on the given key GPIOs; never returns
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    POWER_WAKE_COLD = 0, /* power-on / reset / flash — RTC memory is not trusted */
    POWER_WAKE_KEY,      /* deep sleep → ext1 (a key) */
    POWER_WAKE_OTHER,    /* deep sleep → anything else (timer, etc.) */
} power_wake_t;

/** Bytes reserved in RTC slow memory for the app's resume snapshot. */
#define POWER_RTC_PAYLOAD_MAX 192

/**
 * Call once, early in app_main (before input_init). Records the wake cause and
 * the ext1 GPIO mask, and returns wake-source pins from RTC IO to digital GPIO.
 */
void power_init(void);

power_wake_t power_wake_cause(void);

/**
 * Board power rails (main board v0.2): EPD_3V3 via Q12 and SD_3V3 via Q11,
 * both P-MOS switched by an active-low GPIO. power_init() turns both on;
 * power_deep_sleep() turns SD off (and EPD unless EREADER_EPD_POWER_IN_SLEEP).
 */
void power_rails_set(bool epd_on, bool sd_on);

/** GPIO bit mask that triggered ext1 (0 if not an ext1 wake). */
uint64_t power_wake_gpio_mask(void);

/**
 * Copy the RTC snapshot into `out` (size bytes). Returns false on a cold boot,
 * a size mismatch or a CRC failure.
 */
bool power_rtc_load(void *out, size_t size);

/** Store `size` bytes (≤ POWER_RTC_PAYLOAD_MAX) in RTC slow memory + CRC. */
esp_err_t power_rtc_save(const void *data, size_t size);

/** Forget the RTC snapshot (next wake behaves like a cold boot). */
void power_rtc_clear(void);

/** Idle time before automatic deep sleep (Kconfig, ms). 0 = disabled. */
uint32_t power_idle_sleep_ms(void);

/**
 * Enter deep sleep, waking on any of `wake_gpio_mask` (must be RTC GPIOs).
 * `active_low` keys use internal pull-ups held through sleep (RTC_PERIPH stays
 * on); active-high keys use pull-downs. Does not return on success.
 */
esp_err_t power_deep_sleep(uint64_t wake_gpio_mask, bool active_low);

#ifdef __cplusplus
}
#endif
