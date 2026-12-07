#include "input.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

static const char *TAG = "input";

typedef struct {
    int gpio;
    input_key_t key;
    bool down;
    bool long_fired;
    bool short_pending;
    int64_t down_ms;
    int64_t last_repeat_ms;
} key_state_t;

static input_config_t s_cfg;
static key_state_t s_keys[INPUT_KEY_COUNT];
static bool s_ready;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

void input_config_defaults(input_config_t *cfg)
{
    cfg->gpio_prev = CONFIG_EREADER_KEY_PREV_GPIO;
    cfg->gpio_ok = CONFIG_EREADER_KEY_OK_GPIO;
    cfg->gpio_next = CONFIG_EREADER_KEY_NEXT_GPIO;
    cfg->gpio_power = CONFIG_EREADER_KEY_POWER_GPIO;
#if CONFIG_EREADER_KEY_ACTIVE_LOW
    cfg->active_level = 0;
#else
    cfg->active_level = 1;
#endif
    cfg->long_ms = CONFIG_EREADER_KEY_LONG_MS;
    cfg->repeat_ms = 350;
    cfg->debounce_ms = 30;
}

static bool raw_pressed(int gpio)
{
    int level = gpio_get_level(gpio);
    return level == s_cfg.active_level;
}

esp_err_t input_init(const input_config_t *cfg)
{
    if (cfg) {
        s_cfg = *cfg;
    } else {
        input_config_defaults(&s_cfg);
    }

    int pins[INPUT_KEY_COUNT] = {
        s_cfg.gpio_prev, s_cfg.gpio_ok, s_cfg.gpio_next, s_cfg.gpio_power,
    };
    uint64_t mask = 0;
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        mask |= (1ULL << pins[i]);
        s_keys[i].gpio = pins[i];
        s_keys[i].key = (input_key_t)i;
        s_keys[i].down = false;
        s_keys[i].long_fired = false;
        s_keys[i].short_pending = false;
        s_keys[i].down_ms = 0;
        s_keys[i].last_repeat_ms = 0;
    }

    gpio_config_t io = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = (s_cfg.active_level == 0) ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = (s_cfg.active_level != 0) ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config: %s", esp_err_to_name(err));
        return err;
    }

    s_ready = true;
    ESP_LOGI(TAG, "keys PREV=%d OK=%d NEXT=%d POWER=%d active=%d long=%dms",
             s_cfg.gpio_prev, s_cfg.gpio_ok, s_cfg.gpio_next, s_cfg.gpio_power,
             s_cfg.active_level, s_cfg.long_ms);
    return ESP_OK;
}

bool input_poll(input_event_t *out)
{
    if (!s_ready || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    int64_t t = now_ms();

    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        key_state_t *k = &s_keys[i];
        bool pressed = raw_pressed(k->gpio);

        if (pressed && !k->down) {
            k->down = true;
            k->long_fired = false;
            k->short_pending = true;
            k->down_ms = t;
            k->last_repeat_ms = t;
            continue;
        }

        if (pressed && k->down) {
            int64_t held = t - k->down_ms;
            if (!k->long_fired && held >= s_cfg.long_ms) {
                k->long_fired = true;
                k->short_pending = false;
                out->key = k->key;
                out->type = INPUT_EVT_LONG;
                return true;
            }
            /* Continuous NEXT while held after long */
            if (k->key == INPUT_KEY_NEXT && k->long_fired &&
                (t - k->last_repeat_ms) >= s_cfg.repeat_ms) {
                k->last_repeat_ms = t;
                out->key = k->key;
                out->type = INPUT_EVT_REPEAT;
                return true;
            }
            continue;
        }

        if (!pressed && k->down) {
            k->down = false;
            if (k->short_pending && !k->long_fired) {
                /* Debounce: ignore very short bounces */
                if ((t - k->down_ms) >= s_cfg.debounce_ms) {
                    out->key = k->key;
                    out->type = INPUT_EVT_SHORT;
                    k->short_pending = false;
                    return true;
                }
            }
            k->short_pending = false;
            k->long_fired = false;
        }
    }
    return false;
}

int input_key_gpio(input_key_t key)
{
    if (!s_ready || key < 0 || key >= INPUT_KEY_COUNT) {
        return -1;
    }
    return s_keys[key].gpio;
}

uint64_t input_all_keys_gpio_mask(void)
{
    uint64_t mask = 0;
    if (!s_ready) {
        return 0;
    }
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        mask |= 1ULL << s_keys[i].gpio;
    }
    return mask;
}

bool input_active_low(void)
{
    return s_cfg.active_level == 0;
}

bool input_key_from_gpio_mask(uint64_t mask, input_key_t *out)
{
    if (!s_ready || !out || mask == 0) {
        return false;
    }
    /* POWER first: if several keys are reported, privacy key wins. */
    static const input_key_t order[INPUT_KEY_COUNT] = {
        INPUT_KEY_POWER, INPUT_KEY_OK, INPUT_KEY_NEXT, INPUT_KEY_PREV,
    };
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        if (mask & (1ULL << s_keys[order[i]].gpio)) {
            *out = order[i];
            return true;
        }
    }
    return false;
}

void input_inject_wake(input_key_t key)
{
    if (!s_ready || key < 0 || key >= INPUT_KEY_COUNT) {
        return;
    }
    key_state_t *k = &s_keys[key];
    k->down = true;
    k->long_fired = false;
    k->short_pending = true;
    k->down_ms = 0; /* pressed before boot: count hold time from reset */
    k->last_repeat_ms = 0;
    ESP_LOGI(TAG, "wake key %d injected", (int)key);
}

bool input_any_down(void)
{
    if (!s_ready) {
        return false;
    }
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        if (s_keys[i].down || raw_pressed(s_keys[i].gpio)) {
            return true;
        }
    }
    return false;
}
