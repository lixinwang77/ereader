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
    int long_ms;          /* 500–700 */
    int repeat_ms;        /* repeat interval while held */
    int debounce_ms;
} input_config_t;

void input_config_defaults(input_config_t *cfg);
esp_err_t input_init(const input_config_t *cfg);

/**
 * Poll keys; may return at most one event per call.
 * Call frequently from the app loop (~10–20 ms).
 */
bool input_poll(input_event_t *out);

#ifdef __cplusplus
}
#endif
