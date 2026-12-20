#include "power.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_rom_sys.h"
#include "esp_idf_version.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_bit_defs.h"
#include "esp_system.h"
#include "esp_rom_crc.h"
#include "esp_sleep.h"
#include "esp_timer.h"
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

#define POWER_LOWBAT_MAGIC 0x4C4F5742u /* 'LOWB' */
/* Set just before a low-battery sleep; read and cleared by power_init(). */
static RTC_DATA_ATTR uint32_t s_rtc_lowbat;
static bool s_woke_lowbat;

static void battery_init(void);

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
        s_woke_lowbat = (s_rtc_lowbat == POWER_LOWBAT_MAGIC);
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
        s_woke_lowbat = false;
    }
    s_rtc_lowbat = 0;
    /* Wake pins are still RTC IO here; input_init()'s gpio_config() hands them
     * back to the digital GPIO matrix (rtc_gpio_deinit). */

    ESP_LOGI(TAG, "wake=%s ext1_mask=0x%llx rtc=%s%s",
             s_wake == POWER_WAKE_KEY ? "key" : (s_wake == POWER_WAKE_OTHER ? "other" : "cold"),
             (unsigned long long)s_wake_mask,
             s_rtc.magic == POWER_RTC_MAGIC ? "yes" : "no", s_woke_lowbat ? " (low battery)" : "");

    battery_init();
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

bool power_sleep_enabled(void)
{
#if CONFIG_EREADER_DEBUG_NO_SLEEP
    return false;
#else
    return true;
#endif
}

uint32_t power_idle_sleep_ms(void)
{
#if CONFIG_EREADER_IDLE_SLEEP_ENABLE && !CONFIG_EREADER_DEBUG_NO_SLEEP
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

esp_err_t power_low_battery_sleep(uint64_t wake_gpio_mask, bool active_low)
{
    s_rtc_lowbat = POWER_LOWBAT_MAGIC;
    esp_err_t err = power_deep_sleep(wake_gpio_mask, active_low);
    s_rtc_lowbat = 0; /* only reached on failure */
    return err;
}

bool power_woke_from_low_battery(void)
{
    return s_woke_lowbat;
}

/* ---- Battery monitor ---- */

#define BAT_SAMPLE_MS     2000 /* main-loop sampling period */
#define BAT_READS         16   /* ADC reads averaged per sample */
#define BAT_FILT_SHIFT    2    /* EMA weight 1/4: ~8 s to settle at 2 s samples */
#define BAT_LOW_SAMPLES   3    /* consecutive low samples before acting (~6 s) */
#define BAT_VALID_MIN_MV  2500 /* below: divider not fitted / pin floating */
#define BAT_VALID_MAX_MV  4500
#define BAT_PCT_RISE_STEP 5    /* on battery, the shown % only rises by this much */

#if CONFIG_EREADER_BAT_ADC_GPIO >= 0
static adc_oneshot_unit_handle_t s_adc;
static adc_channel_t s_adc_chan;
static adc_cali_handle_t s_cali;
static bool s_adc_ok;
#endif
static int s_bat_filt_x16; /* smoothed battery mV × 16; 0 = no valid sample yet */
static int s_bat_pct = -1; /* shown percentage, -1 = none yet */
static int s_low_count;
static int64_t s_last_sample_us;
static int s_last_raw = -1;
static int s_last_adc_mv = -1;

/* Resting Li-ion (LiCoO2 / NMC) voltage → charge, rough. 0 % at the default
 * low-battery threshold. */
static const struct {
    int mv;
    int pct;
} k_bat_curve[] = {
    {4180, 100}, {4100, 92}, {4000, 82}, {3900, 68}, {3800, 52}, {3750, 40},
    {3700, 27},  {3650, 15}, {3600, 8},  {3500, 3},  {3450, 0},
};

static int bat_pct_from_mv(int mv)
{
    const size_t n = sizeof(k_bat_curve) / sizeof(k_bat_curve[0]);
    if (mv >= k_bat_curve[0].mv) {
        return 100;
    }
    for (size_t i = 1; i < n; i++) {
        if (mv >= k_bat_curve[i].mv) {
            int hi_mv = k_bat_curve[i - 1].mv, lo_mv = k_bat_curve[i].mv;
            int hi_p = k_bat_curve[i - 1].pct, lo_p = k_bat_curve[i].pct;
            return lo_p + (mv - lo_mv) * (hi_p - lo_p) / (hi_mv - lo_mv);
        }
    }
    return 0;
}

static bool pin_level(int gpio, int *level)
{
    if (gpio < 0) {
        return false;
    }
    *level = gpio_get_level((gpio_num_t)gpio);
    return true;
}

static bool usb_present(void)
{
    int lv;
    return pin_level(CONFIG_EREADER_USB_DET_GPIO, &lv) && lv;
}

static bool chrg_active(void)
{
    /* Without 5 V the TP4056 is unpowered and CHRG means nothing (it can read
     * low through the red LED to a dead VBUS), so only trust it on USB. */
    int lv;
    return usb_present() && pin_level(CONFIG_EREADER_BAT_CHRG_GPIO, &lv) && lv == 0;
}

/* One averaged reading in battery mV, or -1. */
static int bat_read_mv(void)
{
#if CONFIG_EREADER_BAT_ADC_GPIO >= 0
    if (!s_adc_ok) {
        return -1;
    }
    int sum = 0, lo = 4096, hi = -1, got = 0;
    for (int i = 0; i < BAT_READS; i++) {
        int raw;
        if (adc_oneshot_read(s_adc, s_adc_chan, &raw) != ESP_OK) {
            continue;
        }
        sum += raw;
        lo = raw < lo ? raw : lo;
        hi = raw > hi ? raw : hi;
        got++;
    }
    if (got < 3) {
        return -1;
    }
    int raw = (sum - lo - hi + (got - 2) / 2) / (got - 2); /* drop the extremes */
    int adc_mv = 0;
    if (!s_cali || adc_cali_raw_to_voltage(s_cali, raw, &adc_mv) != ESP_OK) {
        adc_mv = raw * 3100 / 4095; /* uncalibrated chip: nominal 12 dB span */
    }
    s_last_raw = raw;
    s_last_adc_mv = adc_mv;
    int64_t mv = (int64_t)adc_mv *
                 (CONFIG_EREADER_BAT_DIV_TOP_KOHM + CONFIG_EREADER_BAT_DIV_BOTTOM_KOHM) /
                 CONFIG_EREADER_BAT_DIV_BOTTOM_KOHM;
    return (int)(mv * CONFIG_EREADER_BAT_CAL_PERMILLE / 1000);
#else
    return -1;
#endif
}

static void bat_sample(void)
{
    s_last_sample_us = esp_timer_get_time();
    int mv = bat_read_mv();
    bool usb = usb_present();
    if (mv < BAT_VALID_MIN_MV || mv > BAT_VALID_MAX_MV) {
        s_bat_filt_x16 = 0;
        s_bat_pct = -1;
        s_low_count = 0;
        return;
    }
    if (s_bat_filt_x16 == 0) {
        s_bat_filt_x16 = mv * 16;
    } else {
        s_bat_filt_x16 += (mv * 16 - s_bat_filt_x16) >> BAT_FILT_SHIFT;
    }
    int filt = s_bat_filt_x16 / 16;

    /* On battery the voltage recovers after a refresh or rest; don't let the
     * number climb back up unless it really did (charged off-device, new cell). */
    int pct = bat_pct_from_mv(filt);
    if (usb || s_bat_pct < 0 || pct < s_bat_pct || pct >= s_bat_pct + BAT_PCT_RISE_STEP) {
        s_bat_pct = pct;
    }

#if CONFIG_EREADER_BAT_LOW_PROTECT
    if (!usb && filt < CONFIG_EREADER_BAT_LOW_MV) {
        if (s_low_count < BAT_LOW_SAMPLES) {
            s_low_count++;
        }
    } else {
        s_low_count = 0;
    }
#endif
}

static void battery_init(void)
{
    if (CONFIG_EREADER_BAT_CHRG_GPIO >= 0) {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << CONFIG_EREADER_BAT_CHRG_GPIO,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&cfg);
    }
    if (CONFIG_EREADER_USB_DET_GPIO >= 0) {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << CONFIG_EREADER_USB_DET_GPIO,
            .mode = GPIO_MODE_INPUT, /* R20 pulls it down without USB */
        };
        gpio_config(&cfg);
    }

#if CONFIG_EREADER_BAT_ADC_GPIO >= 0
    adc_unit_t unit;
    esp_err_t err = adc_oneshot_io_to_channel(CONFIG_EREADER_BAT_ADC_GPIO, &unit, &s_adc_chan);
    if (err != ESP_OK || unit != ADC_UNIT_1) {
        /* ADC2 is shared with Wi-Fi (传书), so only ADC1 pins are accepted. */
        ESP_LOGE(TAG, "battery: GPIO%d is not an ADC1 pin", CONFIG_EREADER_BAT_ADC_GPIO);
        return;
    }
    adc_oneshot_unit_init_cfg_t ucfg = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    err = adc_oneshot_new_unit(&ucfg, &s_adc);
    if (err == ESP_OK) {
        /* VBAT / 2 ≤ 2.1 V: 12 dB attenuation (up to ~3.1 V). */
        adc_oneshot_chan_cfg_t ccfg = {
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
        };
        err = adc_oneshot_config_channel(s_adc, s_adc_chan, &ccfg);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "battery ADC: %s", esp_err_to_name(err));
        return;
    }
    adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1,
        .chan = s_adc_chan,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_cali_create_scheme_curve_fitting(&cal, &s_cali) != ESP_OK) {
        s_cali = NULL;
        ESP_LOGW(TAG, "battery ADC: no eFuse calibration, using nominal scale");
    }
    s_adc_ok = true;
#endif

    bat_sample();
    /* The first reading is taken at rest with nothing drawing much current, so
     * it is trusted on its own: a flat cell at boot sleeps straight away. */
#if CONFIG_EREADER_BAT_LOW_PROTECT
    if (s_low_count > 0) {
        s_low_count = BAT_LOW_SAMPLES;
    }
#endif
    power_battery_log();
}

void power_battery_poll(void)
{
    if (esp_timer_get_time() - s_last_sample_us >= (int64_t)BAT_SAMPLE_MS * 1000) {
        bat_sample();
    }
}

void power_battery_get(power_battery_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->valid = s_bat_filt_x16 > 0;
    out->mv = s_bat_filt_x16 / 16;
    out->percent = s_bat_pct < 0 ? 0 : s_bat_pct;
    out->usb = usb_present();
    out->charging = chrg_active();
}

bool power_battery_low(void)
{
#if CONFIG_EREADER_BAT_LOW_PROTECT
    return s_bat_filt_x16 > 0 && s_low_count >= BAT_LOW_SAMPLES && !usb_present();
#else
    return false;
#endif
}

bool power_battery_can_resume(void)
{
#if CONFIG_EREADER_BAT_LOW_PROTECT
    if (usb_present() || s_bat_filt_x16 == 0) {
        return true;
    }
    return s_bat_filt_x16 / 16 >= CONFIG_EREADER_BAT_RESUME_MV;
#else
    return true;
#endif
}

void power_battery_log(void)
{
    power_battery_t b;
    power_battery_get(&b);
    int chrg = -1, usb = -1;
    (void)pin_level(CONFIG_EREADER_BAT_CHRG_GPIO, &chrg);
    (void)pin_level(CONFIG_EREADER_USB_DET_GPIO, &usb);
    ESP_LOGI(TAG, "battery: raw=%d adc=%d mV → %s%d mV %d%% | CHRG pin=%d USB pin=%d → %s",
             s_last_raw, s_last_adc_mv, b.valid ? "" : "(invalid) ", b.mv, b.percent, chrg, usb,
             b.charging ? "charging" : (b.usb ? "USB, not charging" : "on battery"));
}
