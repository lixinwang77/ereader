#include "input.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"

#include "input_fsm.h"

static const char *TAG = "input";

/*
 * Keys are sampled every INPUT_SAMPLE_MS by an esp_timer, not by the app loop.
 * The app loop stops for a whole page refresh (~0.7 s, longer with a wash), and
 * a tap made inside that time used to be missed completely. The timer runs in
 * its own high-priority task, so it keeps sampling during refreshes, SD writes
 * and indexing, and the events wait in a small queue until input_poll().
 */
#define INPUT_SAMPLE_MS 5

static input_config_t s_cfg;
static int s_gpio[INPUT_KEY_COUNT];
static key_fsm_t s_keys[INPUT_KEY_COUNT];
static key_fsm_cfg_t s_fsm_cfg;
static input_evq_t s_queue;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static esp_timer_handle_t s_timer;
static uint32_t s_dropped;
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
    cfg->debounce_ms = 20; /* level must hold this long; taps still count */
}

static bool raw_pressed(int gpio)
{
    int level = gpio_get_level(gpio);
    return level == s_cfg.active_level;
}

/* esp_timer task, every INPUT_SAMPLE_MS. */
static void sample_keys(void *arg)
{
    (void)arg;
    bool raw[INPUT_KEY_COUNT];
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        raw[i] = raw_pressed(s_gpio[i]);
    }
    int64_t t = now_ms();
    portENTER_CRITICAL(&s_lock);
    s_dropped += (uint32_t)input_sample_tick(s_keys, raw, t, &s_fsm_cfg, &s_queue);
    portEXIT_CRITICAL(&s_lock);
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
        s_gpio[i] = pins[i];
        key_fsm_reset(&s_keys[i]);
    }
    s_fsm_cfg.long_ms = s_cfg.long_ms;
    s_fsm_cfg.repeat_ms = s_cfg.repeat_ms;
    s_fsm_cfg.debounce_ms = s_cfg.debounce_ms;
    evq_init(&s_queue);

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

    const esp_timer_create_args_t targs = {
        .callback = sample_keys,
        .name = "keys",
        .skip_unhandled_events = true,
    };
    err = esp_timer_create(&targs, &s_timer);
    if (err == ESP_OK) {
        err = esp_timer_start_periodic(s_timer, INPUT_SAMPLE_MS * 1000);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "key timer: %s", esp_err_to_name(err));
        return err;
    }

    s_ready = true;
    ESP_LOGI(TAG, "keys PREV=%d OK=%d NEXT=%d POWER=%d active=%d long=%dms sample=%dms",
             s_cfg.gpio_prev, s_cfg.gpio_ok, s_cfg.gpio_next, s_cfg.gpio_power,
             s_cfg.active_level, s_cfg.long_ms, INPUT_SAMPLE_MS);
    return ESP_OK;
}

bool input_poll(input_event_t *out)
{
    if (!s_ready || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    uint32_t dropped;
    portENTER_CRITICAL(&s_lock);
    bool got = evq_pop(&s_queue, out);
    dropped = s_dropped;
    s_dropped = 0;
    portEXIT_CRITICAL(&s_lock);
    if (dropped) {
        ESP_LOGW(TAG, "%u key events dropped (queue full)", (unsigned)dropped);
    }
    return got;
}

int input_key_gpio(input_key_t key)
{
    if (!s_ready || key < 0 || key >= INPUT_KEY_COUNT) {
        return -1;
    }
    return s_gpio[key];
}

uint64_t input_all_keys_gpio_mask(void)
{
    uint64_t mask = 0;
    if (!s_ready) {
        return 0;
    }
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        mask |= 1ULL << s_gpio[i];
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
        if (mask & (1ULL << s_gpio[order[i]])) {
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
    portENTER_CRITICAL(&s_lock);
    /* Pressed before boot: count hold time from reset. */
    key_fsm_inject_down(&s_keys[key], 0);
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "wake key %d injected", (int)key);
}

bool input_any_down(void)
{
    if (!s_ready) {
        return false;
    }
    bool busy = false;
    portENTER_CRITICAL(&s_lock);
    busy = s_queue.count > 0;
    for (int i = 0; i < INPUT_KEY_COUNT && !busy; i++) {
        busy = key_fsm_busy(&s_keys[i]);
    }
    portEXIT_CRITICAL(&s_lock);
    for (int i = 0; i < INPUT_KEY_COUNT && !busy; i++) {
        busy = raw_pressed(s_gpio[i]);
    }
    return busy;
}
