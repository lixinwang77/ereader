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

/** False only in debug builds (EREADER_DEBUG_NO_SLEEP): POWER (息屏) and the idle
 *  timeout then leave the chip awake. Low-battery sleep is not affected. */
bool power_sleep_enabled(void);

/** Idle time before automatic 息屏 + deep sleep (Kconfig, ms). 0 = disabled. */
uint32_t power_idle_sleep_ms(void);

/**
 * Enter deep sleep, waking on any of `wake_gpio_mask` (must be RTC GPIOs).
 * `active_low` keys use internal pull-ups held through sleep (RTC_PERIPH stays
 * on); active-high keys use pull-downs. Does not return on success.
 */
esp_err_t power_deep_sleep(uint64_t wake_gpio_mask, bool active_low);

/*
 * Battery monitor (main board v0.2, Kconfig "Battery monitor"):
 *   GPIO1  VBAT / 2 through R17/R18 (ADC1, curve-fitting calibration)
 *   GPIO2  TP4056 CHRG through D13, internal pull-up, low = charging
 *   GPIO38 VBUS through R19/R20, high = USB 5 V present
 * power_init() configures the pins and takes a first reading; the app calls
 * power_battery_poll() from its main loop to keep the smoothed value fresh.
 */
typedef struct {
    bool valid;    /* battery voltage read and in range (ADC wired, cell present) */
    int mv;        /* smoothed battery voltage, mV (0 when !valid) */
    int percent;   /* 0..100 from mv; on battery it only goes down (no bounce) */
    bool usb;      /* USB 5 V present */
    bool charging; /* USB present and TP4056 reports charging */
} power_battery_t;

void power_battery_get(power_battery_t *out);

/** Sample the battery if the last sample is older than ~2 s. Cheap; call often. */
void power_battery_poll(void);

/**
 * True once the battery has stayed under EREADER_BAT_LOW_MV for several samples
 * with no USB power (a first reading at boot counts on its own). Always false
 * without EREADER_BAT_LOW_PROTECT or a valid reading.
 */
bool power_battery_low(void);

/**
 * After a low-battery sleep: true if the reader may wake up properly (USB
 * present, battery back above EREADER_BAT_RESUME_MV, or no valid reading).
 */
bool power_battery_can_resume(void);

/** This boot is a wake from power_low_battery_sleep() (panel shows that screen). */
bool power_woke_from_low_battery(void);

/** Log raw ADC, pin levels and the derived values (serial console `bat`). */
void power_battery_log(void);

/** Like power_deep_sleep(), but marks the sleep as low-battery for the next boot. */
esp_err_t power_low_battery_sleep(uint64_t wake_gpio_mask, bool active_low);

#ifdef __cplusplus
}
#endif
