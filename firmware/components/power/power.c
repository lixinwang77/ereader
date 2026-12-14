#include "power.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_rom_sys.h"
#include "esp_idf_version.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_bit_defs.h"
#include "esp_system.h"
#include "esp_rom_crc.h"
#include "esp_sleep.h"
#include "sdkconfig.h"

static const char *TAG = "power";

#define POWER_RTC_MAGIC 0x45524450u /* 'ERDP' */

typedef struct {
    uint32_t magic;
    uint32_t size;
    uint32_t crc;
    uint8_t data[POWER_RTC_PAYLOAD_MAX];
} power_rtc_blob_t;

/* RTC slow memory: zeroed on cold boot, kept across deep sleep. */
static RTC_DATA_ATTR power_rtc_blob_t s_rtc;

static power_wake_t s_wake = POWER_WAKE_COLD;
static uint64_t s_wake_mask;

static uint32_t blob_crc(const power_rtc_blob_t *b)
{
    return esp_rom_crc32_le(POWER_RTC_MAGIC, b->data, b->size);
}

static void rail_set(int gpio, bool on)
{
    if (gpio < 0) {
        return;
    }
    gpio_hold_dis((gpio_num_t)gpio); /* may still be latched from deep sleep */
    gpio_set_level((gpio_num_t)gpio, on ? 0 : 1);
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << gpio,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&cfg);
    gpio_set_level((gpio_num_t)gpio, on ? 0 : 1);
}

void power_rails_set(bool epd_on, bool sd_on)
{
    rail_set(CONFIG_EREADER_EPD_PWR_EN_GPIO, epd_on);
    rail_set(CONFIG_EREADER_SD_PWR_EN_GPIO, sd_on);
}

static void rails_hold_for_sleep(void)
{
    bool epd_on = false;
#if CONFIG_EREADER_EPD_POWER_IN_SLEEP
    epd_on = true;
#endif
    power_rails_set(epd_on, false);
    if (CONFIG_EREADER_EPD_PWR_EN_GPIO >= 0) {
        gpio_hold_en((gpio_num_t)CONFIG_EREADER_EPD_PWR_EN_GPIO);
    }
    if (CONFIG_EREADER_SD_PWR_EN_GPIO >= 0) {
        gpio_hold_en((gpio_num_t)CONFIG_EREADER_SD_PWR_EN_GPIO);
    }
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
    gpio_deep_sleep_hold_en(); /* IDF 6: gpio_hold_en() alone holds in deep sleep */
#endif
}

void power_init(void)
{
    /* Panel and card are unpowered until we pull the P-MOS gates low. Do it
     * first so storage_init() / epd_init() see stable rails. */
    power_rails_set(true, true);
    esp_rom_delay_us(20 * 1000);

    if (esp_reset_reason() == ESP_RST_DEEPSLEEP) {
        uint32_t causes = esp_sleep_get_wakeup_causes();
        if (causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) {
            s_wake = POWER_WAKE_KEY;
            s_wake_mask = esp_sleep_get_ext1_wakeup_status();
        } else {
            s_wake = POWER_WAKE_OTHER;
            s_wake_mask = 0;
        }
    } else {
        s_wake = POWER_WAKE_COLD;
        s_wake_mask = 0;
        /* RTC_DATA_ATTR is zeroed on power-on, but a panic / SW reset keeps it. */
        power_rtc_clear();
    }
    /* Wake pins are still RTC IO here; input_init()'s gpio_config() hands them
     * back to the digital GPIO matrix (rtc_gpio_deinit). */

    ESP_LOGI(TAG, "wake=%s ext1_mask=0x%llx rtc=%s",
             s_wake == POWER_WAKE_KEY ? "key" : (s_wake == POWER_WAKE_OTHER ? "other" : "cold"),
             (unsigned long long)s_wake_mask,
             s_rtc.magic == POWER_RTC_MAGIC ? "yes" : "no");
}

power_wake_t power_wake_cause(void)
{
    return s_wake;
}

uint64_t power_wake_gpio_mask(void)
{
    return s_wake_mask;
}

bool power_rtc_load(void *out, size_t size)
{
    if (!out || s_wake == POWER_WAKE_COLD) {
        return false;
    }
    if (s_rtc.magic != POWER_RTC_MAGIC || s_rtc.size != size || size > POWER_RTC_PAYLOAD_MAX) {
        return false;
    }
    if (blob_crc(&s_rtc) != s_rtc.crc) {
        ESP_LOGW(TAG, "RTC snapshot CRC mismatch — ignoring");
        return false;
    }
    memcpy(out, s_rtc.data, size);
    return true;
}

esp_err_t power_rtc_save(const void *data, size_t size)
{
    if (!data || size > POWER_RTC_PAYLOAD_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(s_rtc.data, 0, sizeof(s_rtc.data));
    memcpy(s_rtc.data, data, size);
    s_rtc.size = (uint32_t)size;
    s_rtc.crc = blob_crc(&s_rtc);
    s_rtc.magic = POWER_RTC_MAGIC;
    return ESP_OK;
}

void power_rtc_clear(void)
{
    memset(&s_rtc, 0, sizeof(s_rtc));
}

uint32_t power_idle_sleep_ms(void)
{
#if CONFIG_EREADER_DEEP_SLEEP_ENABLE
    return (uint32_t)CONFIG_EREADER_DEEP_SLEEP_IDLE_MS;
#else
    return 0;
#endif
}

esp_err_t power_deep_sleep(uint64_t wake_gpio_mask, bool active_low)
{
    if (wake_gpio_mask == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    for (int gpio = 0; gpio < 64; gpio++) {
        if (!(wake_gpio_mask & (1ULL << gpio))) {
            continue;
        }
        if (!rtc_gpio_is_valid_gpio(gpio)) {
            ESP_LOGE(TAG, "GPIO%d is not an RTC GPIO — cannot ext1 wake", gpio);
            return ESP_ERR_INVALID_ARG;
        }
    }

    /* Keep RTC_PERIPH powered so the internal pull resistors hold in sleep. */
    esp_err_t err = esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "pd_config RTC_PERIPH: %s", esp_err_to_name(err));
    }

    for (int gpio = 0; gpio < 64; gpio++) {
        if (!(wake_gpio_mask & (1ULL << gpio))) {
            continue;
        }
        rtc_gpio_init(gpio);
        rtc_gpio_set_direction(gpio, RTC_GPIO_MODE_INPUT_ONLY);
        if (active_low) {
            rtc_gpio_pulldown_dis(gpio);
            rtc_gpio_pullup_en(gpio);
        } else {
            rtc_gpio_pullup_dis(gpio);
            rtc_gpio_pulldown_en(gpio);
        }
    }

    err = esp_sleep_enable_ext1_wakeup_io(
        wake_gpio_mask, active_low ? ESP_EXT1_WAKEUP_ANY_LOW : ESP_EXT1_WAKEUP_ANY_HIGH);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ext1 wakeup: %s", esp_err_to_name(err));
        return err;
    }

    rails_hold_for_sleep();

    ESP_LOGI(TAG, "deep sleep, ext1 mask=0x%llx (%s)", (unsigned long long)wake_gpio_mask,
             active_low ? "any-low" : "any-high");
    esp_deep_sleep_start();
    return ESP_OK; /* not reached */
}
