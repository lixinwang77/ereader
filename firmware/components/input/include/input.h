#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    INPUT_KEY_PREV = 0, /* Left */
    INPUT_KEY_OK,       /* Home */
    INPUT_KEY_NEXT,     /* Right */
    INPUT_KEY_POWER,
    INPUT_KEY_COUNT
} input_key_t;

typedef enum {
    INPUT_EVT_NONE = 0,
    INPUT_EVT_SHORT,
    INPUT_EVT_LONG,
    INPUT_EVT_REPEAT, /* held NEXT for continuous page-turn */
} input_evt_type_t;

typedef struct {
    input_key_t key;
    input_evt_type_t type;
} input_event_t;

typedef struct {
    int gpio_prev;
    int gpio_ok;
    int gpio_next;
    int gpio_power;
    int active_level;     /* 0 = active-low (typical) */
    int long_ms;          /* CONFIG_EREADER_KEY_LONG_MS, default 500 */
    int repeat_ms;        /* repeat interval while held */
    int debounce_ms;
} input_config_t;

void input_config_defaults(input_config_t *cfg);
esp_err_t input_init(const input_config_t *cfg);

/**
 * Next key event, if any; at most one per call. Keys are sampled by a timer,
 * so presses made while the caller was busy (a page refresh) are kept.
 * Call frequently from the app loop (~10–20 ms).
 */
bool input_poll(input_event_t *out);

/** GPIO number of a logical key (-1 if not initialised / invalid). */
int input_key_gpio(input_key_t key);

/** Bit mask of all key GPIOs (for ext1 deep-sleep wake). */
uint64_t input_all_keys_gpio_mask(void);

/** True when keys are active-low (pull-ups). */
bool input_active_low(void);

/** Map an ext1 wake GPIO mask to the logical key that woke the device. */
bool input_key_from_gpio_mask(uint64_t mask, input_key_t *out);

/**
 * Treat `key` as pressed since boot (docs §4 “唤醒键不能丢”): if it is already
 * released at the next input_poll() a SHORT fires; if still held, the normal
 * long-press / repeat logic continues from boot time.
 */
void input_inject_wake(input_key_t key);

/** True while any key is down, still settling, or has events waiting. */
bool input_any_down(void);

#ifdef __cplusplus
}
#endif
