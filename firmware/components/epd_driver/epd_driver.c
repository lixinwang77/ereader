/*
 * JD79665AA four-colour e-paper driver (ESP-IDF).
 *
 * Protocol / A1 init order derived from community bring-ups for
 * SE0398NZ07-FNG-A1 — reimplemented here (not a wholesale copy):
 *   - atunverse/moink  src/epd_drv.c  (A1 sequential 768×552 path)
 *   - Natsuki-Min/jd79665aa-driver    (A1 notes; upstream NOTICE cites
 *     krstc/openepaperlinkforCN jd79665.cpp and panyihang Unlicense/CC0)
 *   - InkSight_adapt_HUAWEI_eink     (EPD_PANEL_38_JD79665_BWRY)
 *
 * Colour codes: 0=black 1=white 2=yellow 3=red. BUSY is active-low.
 * A1 uses TRES 768×600 gates; visible glass is 768×552 sequential.
 * Full DTM must feed all TRES gates (552 visible + 48 white pad) — sending
 * only 552 then DRF'ing 600 left border SRAM undefined and caused fine
 * horizontal residue / 花屏 even on OTP blank (Natsuki docs/02 §7).
 */
#include "epd_driver.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "epd";

#define BUSY_TIMEOUT_INIT_MS     10000
#define BUSY_TIMEOUT_REFRESH_MS  45000
#define BUSY_TIMEOUT_A1_MS       180000
/* Soft-wait / wall-time pad after early BUSY release is forbidden — real OTP
 * must hold BUSY ~15 s after factory waveform reload (otp-vs-fast ~15565 ms). */

#define EPD_A1_GATES 600
#define ROW_BYTES    (EPD_VISIBLE_W / 4)

/*
 * Software init candidates (flash one at a time). Hardware assumed OK.
 * 1 = FrameFilm/Natsuki CS framing (cmd CS frame, then data CS frame) + 2 us CS setup
 * 2 = datasheet R01H 6-byte PWR (07 00 00 00 00 00) instead of community 0x3F
 * 3 = TRES 800x600 (Natsuki/FrameFilm physical) instead of 768x600
 * 4 = SPI 1 MHz + HALFDUPLEX|3WIRE device flags (FrameFilm)
 * 5 = FrameFilm RST timing (20 / ~10 / 20 ms)
 * 6 = combo of 1+3+4+5 (FrameFilm-like stack; still community R01 0x3F)
 * 7 = SPI mode 3 (CPOL=1 CPHA=1)
 * 8 = DC polarity invert (cmd=1, data=0)
 * 9 = Natsuki Pico-faithful unused stack: RST 20/2/20, CS-split + 1 us,
 *     SPI 500 kHz (E_paper A0) + HALFDUPLEX|3WIRE, TRES 800x600,
 *     no 0x83 before PON, DC idle-high after cmd (Natsuki/FrameFilm order)
 * 10 = InkSight/Natsuki CS-per-byte (each cmd/data byte its own CS frame) + 1 us
 * 11 = BLE EPD_3in98g hybrid: A1 unlock + TRES 768x552 + 0x83 before PON
 * 12 = log locked pin map; one-shot CS/DC/RST software swap matrix (6 perms)
 * 13 = GPIO bit-bang SPI (mode 0 MSB) + MoInk A1 path (framing hail-mary)
 */
/* Default: InkSight-faithful CS-per-byte (cand 10). Verified saw_active_low=1
 * after PON with ~15.5 s OTP-scale refresh on SE0398 A1 (2026-12-03). */
#ifndef EPD_INIT_CANDIDATE
#define EPD_INIT_CANDIDATE 10
#endif

static epd_config_t s_cfg;
static spi_device_handle_t s_spi;
static bool s_spi_hw; /* false when candidate 13 bit-bangs MOSI/SCK */
static bool s_ready;
/* When set, A1 refresh skips the soft 14 s false-BUSY fallback (custom LUT). */
static bool s_fast_lut_active;
static epd_info_t s_info = {
    .name = "A1",
    .width = EPD_VISIBLE_W,
    .height = EPD_VISIBLE_H,
    .frame_bytes = EPD_FRAME_BYTES,
    .variant = EPD_VARIANT_A1,
};

/*
 * Short R20 LUTs for SE0398 A1 (Natsuki jd79665aa-driver encoding).
 * Wire bytes: logical → permute+XOR (host/lut_codec.py). Table is 2048 B
 * of 0xFF (logical zero / terminate) with sparse overrides below.
 * Layout: 7 B header + H0..H5 at 7+88*H; H1=pixel00 black, H2=pixel01 white.
 */
typedef struct {
    uint16_t off;
    uint8_t val;
} epd_lut_patch_t;

#ifndef EPD_FAST_LUT_P3N3
#define EPD_FAST_LUT_P3N3 0 /* 1 = use P3/N3 instead of P12/N24 */
#endif

#if EPD_FAST_LUT_P3N3
/* P3/N3 ~25 ms @120 Hz — proof / ultra-fast; more ghosting. */
static const epd_lut_patch_t k_lut_fast[] = {
    {6, 0xEF}, {7, 0xEF}, {10, 0x6F}, {13, 0xEF},
    {95, 0xEF}, {96, 0xFB}, {98, 0x6F}, {101, 0xEF},
    {183, 0xEF}, {184, 0xDF}, {186, 0x6F}, {189, 0xEF},
    {271, 0xEF}, {272, 0xDF}, {274, 0x6F}, {277, 0xEF},
    {359, 0xEF}, {360, 0xFB}, {362, 0x6F}, {365, 0xEF},
    {447, 0xEF}, {450, 0x6F}, {453, 0xEF},
};
static const char *const k_lut_fast_name = "P3N3";
#else
/* P12/N24 ~200 ms @120 Hz — default paging-oriented DU. */
static const epd_lut_patch_t k_lut_fast[] = {
    {6, 0xEF}, {7, 0xEF}, {10, 0xFC}, {13, 0xEF},
    {95, 0xEF}, {96, 0xFB}, {98, 0xBD}, {101, 0xEF},
    {183, 0xEF}, {184, 0xDF}, {186, 0xFC}, {189, 0xEF},
    {271, 0xEF}, {272, 0xDF}, {274, 0xFC}, {277, 0xEF},
    {359, 0xEF}, {360, 0xFB}, {362, 0xBD}, {365, 0xEF},
    {447, 0xEF}, {450, 0xFC}, {453, 0xEF},
};
static const char *const k_lut_fast_name = "P12N24";
#endif

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

void epd_config_defaults(epd_config_t *cfg)
{
    cfg->mosi = CONFIG_EPD_PIN_MOSI;
    cfg->sck = CONFIG_EPD_PIN_SCK;
    cfg->cs = CONFIG_EPD_PIN_CS;
    cfg->dc = CONFIG_EPD_PIN_DC;
    cfg->rst = CONFIG_EPD_PIN_RST;
    cfg->busy = CONFIG_EPD_PIN_BUSY;
    cfg->spi_hz = CONFIG_EPD_SPI_HZ;
#if CONFIG_EPD_PANEL_A0
    cfg->variant = EPD_VARIANT_A0;
#else
    cfg->variant = EPD_VARIANT_A1;
#endif
}

int epd_busy_level(void)
{
    return gpio_get_level(s_cfg.busy);
}

const epd_info_t *epd_get_info(void)
{
    return &s_info;
}

#if EPD_INIT_CANDIDATE == 13
/* Mode-0 MSB-first bit-bang (~100 kHz). Used by candidate 13. */
static esp_err_t spi_tx_bitbang(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uint8_t b = data[i];
        for (int bit = 7; bit >= 0; bit--) {
            gpio_set_level(s_cfg.mosi, (b >> bit) & 1);
            esp_rom_delay_us(2);
            gpio_set_level(s_cfg.sck, 1);
            esp_rom_delay_us(2);
            gpio_set_level(s_cfg.sck, 0);
            esp_rom_delay_us(2);
        }
    }
    return ESP_OK;
}
#endif

static esp_err_t spi_tx(const uint8_t *data, size_t len)
{
#if EPD_INIT_CANDIDATE == 13
    return spi_tx_bitbang(data, len);
#else
    if (!s_spi_hw) {
        return ESP_ERR_INVALID_STATE;
    }
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
    };
    return spi_device_polling_transmit(s_spi, &t);
#endif
}

static void cs_setup_delay(void)
{
#if (EPD_INIT_CANDIDATE == 9) || (EPD_INIT_CANDIDATE == 10)
    esp_rom_delay_us(1); /* Natsuki / InkSight sleep_us(1) around CS */
#elif (EPD_INIT_CANDIDATE == 1) || (EPD_INIT_CANDIDATE == 6)
    esp_rom_delay_us(2);
#endif
}

static esp_err_t epd_cmd(uint8_t cmd, const uint8_t *data, size_t len)
{
    esp_err_t err;
    if (cmd == 0x04 || cmd == 0x12 || cmd == 0x02 || cmd == 0x01) {
        ESP_LOGI(TAG, "SPI cmd=0x%02X len=%u BUSY_before=%d cand=%d",
                 cmd, (unsigned)len, gpio_get_level(s_cfg.busy), EPD_INIT_CANDIDATE);
    }

#if EPD_INIT_CANDIDATE == 8
    const int dc_cmd = 1;
    const int dc_data = 0;
#else
    const int dc_cmd = 0;
    const int dc_data = 1;
#endif

#if EPD_INIT_CANDIDATE == 10
    /* InkSight / Natsuki EPD_CS_PER_BYTE: each byte gets its own CS frame. */
    gpio_set_level(s_cfg.dc, dc_cmd);
    gpio_set_level(s_cfg.cs, 0);
    cs_setup_delay();
    err = spi_tx(&cmd, 1);
    gpio_set_level(s_cfg.cs, 1);
    cs_setup_delay();
    if (err == ESP_OK && len > 0 && data) {
        gpio_set_level(s_cfg.dc, dc_data);
        for (size_t i = 0; i < len && err == ESP_OK; i++) {
            gpio_set_level(s_cfg.cs, 0);
            cs_setup_delay();
            err = spi_tx(&data[i], 1);
            gpio_set_level(s_cfg.cs, 1);
            cs_setup_delay();
        }
    }
    gpio_set_level(s_cfg.dc, 1);
#elif (EPD_INIT_CANDIDATE == 1) || (EPD_INIT_CANDIDATE == 6) || (EPD_INIT_CANDIDATE == 9)
    /* FrameFilm/Natsuki: separate CS frames for command and data. */
    gpio_set_level(s_cfg.dc, dc_cmd);
    gpio_set_level(s_cfg.cs, 0);
    cs_setup_delay();
    err = spi_tx(&cmd, 1);
    gpio_set_level(s_cfg.cs, 1);
    cs_setup_delay();
    if (err == ESP_OK && len > 0 && data) {
        gpio_set_level(s_cfg.dc, dc_data);
        gpio_set_level(s_cfg.cs, 0);
        cs_setup_delay();
        err = spi_tx(data, len);
        gpio_set_level(s_cfg.cs, 1);
        cs_setup_delay();
    }
#if EPD_INIT_CANDIDATE == 9
    /* Natsuki leaves DC high after every command frame. */
    gpio_set_level(s_cfg.dc, 1);
#endif
#else
    /* MoInk style: one CS envelope for cmd (+ optional data). */
    gpio_set_level(s_cfg.dc, dc_cmd);
    gpio_set_level(s_cfg.cs, 0);
    err = spi_tx(&cmd, 1);
    if (err == ESP_OK && len > 0 && data) {
        gpio_set_level(s_cfg.dc, dc_data);
        err = spi_tx(data, len);
    }
    gpio_set_level(s_cfg.cs, 1);
#endif
    return err;
}

static void epd_reset(void)
{
    /* CS idle-high during RST — avoid glitching the COG command interface. */
    gpio_set_level(s_cfg.cs, 1);
#if EPD_INIT_CANDIDATE == 9
    /* Natsuki Pico: high 20 ms, low 2 ms, high 20 ms. */
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(s_cfg.rst, 0);
    vTaskDelay(pdMS_TO_TICKS(2));
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
#elif (EPD_INIT_CANDIDATE == 5) || (EPD_INIT_CANDIDATE == 6)
    /* FrameFilm: high 20 ms, low >=2 ms, high 20 ms. */
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(s_cfg.rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
#else
    /* Drive RST high first — floating-low leaves COG half-reset. */
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(s_cfg.rst, 0);
    vTaskDelay(pdMS_TO_TICKS(40));
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
#endif
}

/*
 * Natsuki docs/06 §1: after R20, PSR→OTP / POF/PON do NOT reload factory LUT.
 * Only reset + normal init + PON restores ~15 s. Use Natsuki RST pulse (20/2/20)
 * repeated with settle — stronger than a single cand10 20/40/50 pulse.
 */
static void epd_reset_factory_reload(void)
{
    gpio_set_level(s_cfg.cs, 1);
    /*
     * Long RST low — short blips left R20 in SRAM (BUSY ~0.5–1 s). 2 s cold
     * assert + Natsuki 20/2/20; settle before unlock so MTP→SRAM can complete.
     */
    gpio_set_level(s_cfg.rst, 0);
    vTaskDelay(pdMS_TO_TICKS(2000));
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(200));
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(s_cfg.rst, 0);
    vTaskDelay(pdMS_TO_TICKS(2));
    gpio_set_level(s_cfg.rst, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
}

/* Wait until BUSY pin goes high (idle). Active-low busy.
 * Also records whether BUSY was ever sampled low (active). */
static int s_busy_saw_low;

static esp_err_t epd_wait_busy(uint32_t timeout_ms)
{
    int64_t t0 = now_ms();
    int level = gpio_get_level(s_cfg.busy);
    if (level == 0) {
        s_busy_saw_low = 1;
    }
    while (level == 0) {
        vTaskDelay(pdMS_TO_TICKS(10));
        level = gpio_get_level(s_cfg.busy);
        if (level == 0) {
            s_busy_saw_low = 1;
        }
        if (now_ms() - t0 > (int64_t)timeout_ms) {
            ESP_LOGE(TAG, "BUSY timeout (%lu ms), level=%d — NFC MCU on boost board?",
                     (unsigned long)timeout_ms, level);
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

/* Datasheet: PON/POF/DRF only active when BUSY_N == 1 (idle). */
static esp_err_t epd_cmd_when_idle(uint8_t cmd, const uint8_t *data, size_t len)
{
    int busy = gpio_get_level(s_cfg.busy);
    if (busy == 0) {
        ESP_LOGW(TAG, "BUSY_N=0 before cmd 0x%02X — waiting for idle (PON inactive while busy)",
                 cmd);
        esp_err_t w = epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS);
        if (w != ESP_OK) {
            return w;
        }
    }
    return epd_cmd(cmd, data, len);
}

/* Poll BUSY for window_ms; returns 1 if any sample was active-low. */
static int epd_busy_poll_low(uint32_t window_ms)
{
    int64_t t0 = now_ms();
    int saw = 0;
    while (now_ms() - t0 < (int64_t)window_ms) {
        if (gpio_get_level(s_cfg.busy) == 0) {
            saw = 1;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (saw) {
        s_busy_saw_low = 1;
    }
    return saw;
}

/* R83 partial-window register: xs..xe, ys..ye inclusive, PMODE=1. */
static void epd_set_rect(int xs, int xe, int ys, int ye)
{
    uint8_t d[9] = {
        (uint8_t)((xs >> 8) & 0xFF), (uint8_t)(xs & 0xFF),
        (uint8_t)((xe >> 8) & 0xFF), (uint8_t)(xe & 0xFF),
        (uint8_t)((ys >> 8) & 0xFF), (uint8_t)(ys & 0xFF),
        (uint8_t)((ye >> 8) & 0xFF), (uint8_t)(ye & 0xFF),
        0x01,
    };
    epd_cmd(0x83, d, sizeof(d));
}

static void epd_set_window(int width, int ys, int ye)
{
    epd_set_rect(0, width - 1, ys, ye);
}

#define C1(c, a) do { uint8_t _d[1] = {(a)}; epd_cmd((c), _d, 1); } while (0)
#define C2(c, a, b) do { uint8_t _d[2] = {(a), (b)}; epd_cmd((c), _d, 2); } while (0)
#define C4(c, a, b, e, f) do { uint8_t _d[4] = {(a), (b), (e), (f)}; epd_cmd((c), _d, 4); } while (0)
#define C6(c, a, b, e, f, g, i) do { uint8_t _d[6] = {(a),(b),(e),(f),(g),(i)}; epd_cmd((c), _d, 6); } while (0)

#if EPD_INIT_CANDIDATE == 12
/* Reconfigure CS/DC/RST as outputs after a software pin remap (cand 12). */
static void epd_reconfig_ctrl_gpios(void)
{
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << s_cfg.cs) | (1ULL << s_cfg.dc) | (1ULL << s_cfg.rst),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&out);
    gpio_set_level(s_cfg.rst, 1);
    gpio_set_level(s_cfg.cs, 1);
    gpio_set_level(s_cfg.dc, 0);
}

/*
 * Candidate 12: try all 6 permutations of {CS,DC,RST} among the locked GPIO
 * numbers. MOSI/SCK/BUSY stay fixed. Logs each saw_active_low after minimal
 * A1 → 0x04. Restores locked map afterward (or keeps a PASS map if any).
 * This is a software-only miswire check — not a solder ask.
 */
static void epd_probe_cs_dc_rst_swaps(void)
{
    const int locked_cs = CONFIG_EPD_PIN_CS;
    const int locked_dc = CONFIG_EPD_PIN_DC;
    const int locked_rst = CONFIG_EPD_PIN_RST;
    const int pool[3] = {locked_cs, locked_dc, locked_rst};
    /* role assignment: [cs_idx, dc_idx, rst_idx] into pool[] */
    static const int perms[6][3] = {
        {0, 1, 2}, /* locked: CS, DC, RST */
        {0, 2, 1}, /* CS, RST, DC */
        {1, 0, 2}, /* DC, CS, RST */
        {1, 2, 0}, /* DC, RST, CS */
        {2, 0, 1}, /* RST, CS, DC */
        {2, 1, 0}, /* RST, DC, CS */
    };

    ESP_LOGW(TAG,
             "PINMAP locked MOSI=%d SCK=%d CS=%d DC=%d RST=%d BUSY=%d (cand=12 swap matrix)",
             CONFIG_EPD_PIN_MOSI, CONFIG_EPD_PIN_SCK, locked_cs, locked_dc, locked_rst,
             CONFIG_EPD_PIN_BUSY);

    int best = -1;
    for (int i = 0; i < 6; i++) {
        s_cfg.cs = pool[perms[i][0]];
        s_cfg.dc = pool[perms[i][1]];
        s_cfg.rst = pool[perms[i][2]];
        epd_reconfig_ctrl_gpios();

        epd_reset();
        (void)epd_wait_busy(BUSY_TIMEOUT_INIT_MS);
        vTaskDelay(pdMS_TO_TICKS(30));

        /* Minimal A1 that still ends in PON — enough to see BUSY if COG hears us. */
        C6(0xAA, 0x49, 0x55, 0x20, 0x08, 0x09, 0x18);
        C1(0x01, 0x3F);
        C2(0x00, 0x4B, 0x69);
        {
            uint8_t tres[4] = {
                (uint8_t)(EPD_VISIBLE_W >> 8), (uint8_t)(EPD_VISIBLE_W & 0xFF),
                (uint8_t)(EPD_A1_GATES >> 8), (uint8_t)(EPD_A1_GATES & 0xFF),
            };
            epd_cmd(0x61, tres, 4);
        }
        epd_set_window(EPD_VISIBLE_W, 0, EPD_A1_GATES - 1);
        (void)epd_cmd_when_idle(0x04, NULL, 0);
        int saw = epd_busy_poll_low(1000);
        ESP_LOGW(TAG,
                 "PINSWAP i=%d CS=%d DC=%d RST=%d BUSY=%d saw_active_low=%d%s",
                 i, s_cfg.cs, s_cfg.dc, s_cfg.rst, gpio_get_level(s_cfg.busy), saw,
                 (i == 0) ? " (locked map)" : "");
        if (saw && best < 0) {
            best = i;
        }
        /* Hold RST low briefly so next perm starts from a clean COG. */
        gpio_set_level(s_cfg.rst, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level(s_cfg.rst, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    if (best >= 0) {
        s_cfg.cs = pool[perms[best][0]];
        s_cfg.dc = pool[perms[best][1]];
        s_cfg.rst = pool[perms[best][2]];
        ESP_LOGW(TAG, "PINSWAP PASS best=i=%d CS=%d DC=%d RST=%d — keeping for rest of boot",
                 best, s_cfg.cs, s_cfg.dc, s_cfg.rst);
    } else {
        s_cfg.cs = locked_cs;
        s_cfg.dc = locked_dc;
        s_cfg.rst = locked_rst;
        ESP_LOGW(TAG, "PINSWAP all FAIL; restoring locked CS=%d DC=%d RST=%d",
                 locked_cs, locked_dc, locked_rst);
    }
    epd_reconfig_ctrl_gpios();
}
#endif /* EPD_INIT_CANDIDATE == 12 */

/* Write a full 2048 B R20 image (caller provides buffer). */
static esp_err_t epd_write_r20_raw(const uint8_t *lut, size_t len)
{
    if (!lut || len != 2048) {
        return ESP_ERR_INVALID_ARG;
    }
#if EPD_INIT_CANDIDATE == 8
    const int dc_cmd = 1;
    const int dc_data = 0;
#else
    const int dc_cmd = 0;
    const int dc_data = 1;
#endif
    const uint8_t cmd = 0x20;
    esp_err_t err;

    gpio_set_level(s_cfg.dc, dc_cmd);
    gpio_set_level(s_cfg.cs, 0);
    cs_setup_delay();
    err = spi_tx(&cmd, 1);
    gpio_set_level(s_cfg.cs, 1);
    cs_setup_delay();
    if (err != ESP_OK) {
        return err;
    }

    gpio_set_level(s_cfg.dc, dc_data);
    gpio_set_level(s_cfg.cs, 0);
    cs_setup_delay();
    for (size_t off = 0; off < 2048 && err == ESP_OK; off += 256) {
        err = spi_tx(lut + off, 256);
    }
    gpio_set_level(s_cfg.cs, 1);
    cs_setup_delay();
#if (EPD_INIT_CANDIDATE == 9) || (EPD_INIT_CANDIDATE == 10)
    gpio_set_level(s_cfg.dc, 1);
#endif
    return err;
}

/*
 * Build a 2048 B R20 payload (FF base + sparse patches) and write it with a
 * single CS envelope for the data phase — CS-per-byte would be needlessly slow.
 */
static esp_err_t epd_write_r20(const epd_lut_patch_t *patches, size_t npatches)
{
    static uint8_t lut[2048];
    memset(lut, 0xFF, sizeof(lut));
    for (size_t i = 0; i < npatches; i++) {
        if (patches[i].off < sizeof(lut)) {
            lut[patches[i].off] = patches[i].val;
        }
    }
    esp_err_t err = epd_write_r20_raw(lut, sizeof(lut));
    ESP_LOGI(TAG, "R20 wrote 2048 B patches=%u err=%s",
             (unsigned)npatches, esp_err_to_name(err));
    return err;
}

/*
 * fast_lut: PSR 4B F9 + PLL 07 + R01 6-byte (Natsuki short-waveform stack).
 * !fast_lut: OTP PSR 4B 69 + cold RST reload (Natsuki docs/06 §1).
 */
static esp_err_t panel_init_a1(bool fast_lut)
{
    ESP_LOGW(TAG, "=== INIT CANDIDATE %d fast_lut=%d ===",
             EPD_INIT_CANDIDATE, (int)fast_lut);
#if EPD_INIT_CANDIDATE == 12
    epd_probe_cs_dc_rst_swaps();
#endif
    /*
     * After R20 custom LUT, PSR→OTP alone does NOT restore factory waveform
     * (Natsuki docs/06 §1). Cold RST + normal init + PON reloads OTP timing.
     */
    if (!fast_lut) {
        /* Release RST first — never wait_busy while COG is held in reset. */
        epd_reset_factory_reload();
        ESP_LOGI(TAG, "OTP path: cold RST 2000 ms + Natsuki 20/2/20");
        ESP_RETURN_ON_ERROR(epd_wait_busy(BUSY_TIMEOUT_A1_MS), TAG, "reset busy");
        {
            uint8_t z = 0x00;
            (void)epd_cmd(0x02, &z, 1);
            (void)epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS);
        }
    } else {
        epd_reset();
        ESP_RETURN_ON_ERROR(epd_wait_busy(BUSY_TIMEOUT_A1_MS), TAG, "reset busy");
    }
    vTaskDelay(pdMS_TO_TICKS(!fast_lut ? 100 : 30));

    /* Unlock + PSR / power / TCON / PLL / VCOM / TRES / cascade — A1 order. */
    C6(0xAA, 0x49, 0x55, 0x20, 0x08, 0x09, 0x18);
#if EPD_INIT_CANDIDATE == 2
    /* Datasheet R01H: 6 parameters, defaults enable internal DCDC (VDG/VDS/VSC). */
    {
        uint8_t pwr[6] = {0x07, 0x00, 0x00, 0x00, 0x00, 0x00};
        epd_cmd(0x01, pwr, sizeof(pwr));
    }
#else
    if (fast_lut) {
        /* Natsuki short-wave R01: Mode0/Mode1 rails for custom DU. */
        uint8_t pwr[6] = {0x3F, 0x00, 0x14, 0x00, 0x50, 0x14};
        epd_cmd(0x01, pwr, sizeof(pwr));
    } else {
        C1(0x01, 0x3F); /* community MoInk/FrameFilm/Natsuki OTP path */
    }
#endif
    if (fast_lut) {
        /* Register LUT + VCMZ (docs/04-lut.md / 06-refresh-experiments.md). */
        C2(0x00, 0x4B, 0xF9);
    } else {
        C2(0x00, 0x4B, 0x69);
    }
    C4(0x05, 0x40, 0x1F, 0x1F, 0x2C);
    C4(0x08, 0x6F, 0x1F, 0x1F, 0x22);
    C4(0x06, 0x6F, 0x1F, 0x14, 0x14);
    C4(0x03, 0x00, 0x54, 0x00, 0x44);
    C2(0x60, 0x02, 0x00);
    if (fast_lut) {
        C1(0x30, 0x07); /* PLL nominal 120 Hz for short custom LUT */
    } else {
        C1(0x30, 0x08); /* PLL dynamic (OTP) — matches otp-vs-fast init */
    }
    C1(0x50, 0x3F);

#if (EPD_INIT_CANDIDATE == 3) || (EPD_INIT_CANDIDATE == 6) || (EPD_INIT_CANDIDATE == 9)
    /* Physical 800x600 like FrameFilm/Natsuki (visible 768x552 inset). */
    uint8_t tres[4] = {0x03, 0x20, 0x02, 0x58}; /* 800 x 600 */
    int win_w = 800;
    int win_ye = 599;
#elif EPD_INIT_CANDIDATE == 11
    /* BLE EPD_3in98g: A1 unlock + TRES = visible glass 768x552. */
    uint8_t tres[4] = {0x03, 0x00, 0x02, 0x28}; /* 768 x 552 */
    int win_w = EPD_VISIBLE_W;
    int win_ye = EPD_VISIBLE_H - 1;
#else
    uint8_t tres[4] = {
        (uint8_t)(EPD_VISIBLE_W >> 8), (uint8_t)(EPD_VISIBLE_W & 0xFF),
        (uint8_t)(EPD_A1_GATES >> 8), (uint8_t)(EPD_A1_GATES & 0xFF),
    };
    int win_w = EPD_VISIBLE_W;
    int win_ye = EPD_A1_GATES - 1;
#endif
    epd_cmd(0x61, tres, 4);

    C4(0x65, 0x10, 0x00, 0x20, 0x00);
    C1(0xE3, 0x2F);
    C1(0x84, 0x01);
#if EPD_INIT_CANDIDATE == 9
    /* Natsuki/FrameFilm/openepaper: registers → (settle) → PON; R83 only later. */
    vTaskDelay(pdMS_TO_TICKS(10));
#else
    /* MoInk / EPD_3in98g autoSequence: window before PON. */
    epd_set_window(win_w, 0, win_ye);
#endif
    ESP_LOGI(TAG, "A1 Power On 0x04; BUSY=%d cand=%d win_before_pon=%d tres=%02X%02X%02X%02X",
             gpio_get_level(s_cfg.busy), EPD_INIT_CANDIDATE,
             EPD_INIT_CANDIDATE == 9 ? 0 : 1,
             tres[0], tres[1], tres[2], tres[3]);
    ESP_RETURN_ON_ERROR(epd_cmd_when_idle(0x04, NULL, 0), TAG, "pon");
    int saw = epd_busy_poll_low(1000);
    ESP_LOGW(TAG, "CANDIDATE %d PON result: BUSY=%d saw_active_low=%d",
             EPD_INIT_CANDIDATE, gpio_get_level(s_cfg.busy), saw);
    ESP_RETURN_ON_ERROR(epd_wait_busy(BUSY_TIMEOUT_A1_MS), TAG, "pwr on busy");
#if EPD_INIT_CANDIDATE == 9
    (void)win_w;
    (void)win_ye;
#endif
    return ESP_OK;
}

static esp_err_t panel_init_a0(void)
{
    uint8_t psr = 0x0B;
    uint8_t tres[4] = {
        (uint8_t)(EPD_VISIBLE_W >> 8), (uint8_t)(EPD_VISIBLE_W & 0xFF),
        (uint8_t)(EPD_VISIBLE_H >> 8), (uint8_t)(EPD_VISIBLE_H & 0xFF),
    };

    epd_reset();
    ESP_RETURN_ON_ERROR(epd_wait_busy(BUSY_TIMEOUT_INIT_MS), TAG, "reset busy");
    vTaskDelay(pdMS_TO_TICKS(30));
    epd_cmd(0x00, &psr, 1);
    epd_cmd(0x61, tres, 4);
    epd_cmd(0x04, NULL, 0);
    return epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS);
}

/* Mirror row for 180° panel orientation (byte reverse + 2bit nibble reverse). */
static void row_pack_mirrored_n(uint8_t *dst, const uint8_t *src, int nbytes)
{
    for (int i = 0; i < nbytes; i++) {
        uint8_t s = src[nbytes - 1 - i];
        dst[i] = (uint8_t)(((s & 0x03) << 6) | ((s & 0x0C) << 2) |
                           ((s & 0x30) >> 2) | ((s & 0xC0) >> 6));
    }
}

static void row_pack_mirrored(uint8_t *dst, const uint8_t *src)
{
    row_pack_mirrored_n(dst, src, ROW_BYTES);
}

/*
 * Map a logical visible window to R83 panel coords under the same 180° /
 * mirror convention used by write_frame_a1 (row flip + byte reverse).
 */
static void logical_window_to_panel(int x, int y, int w, int h,
                                   int *xs, int *xe, int *ys, int *ye)
{
    *xs = EPD_VISIBLE_W - (x + w);
    *xe = EPD_VISIBLE_W - 1 - x;
    *ys = EPD_VISIBLE_H - (y + h);
    *ye = EPD_VISIBLE_H - 1 - y;
}

static esp_err_t write_frame_a1(const uint8_t *buf)
{
    static uint8_t row[ROW_BYTES];
    uint8_t z = 0x00;

    ESP_LOGI(TAG, "A1 write_frame Power On 0x04; BUSY=%d", gpio_get_level(s_cfg.busy));
    ESP_RETURN_ON_ERROR(epd_cmd_when_idle(0x04, &z, 0), TAG, "pon frame");
    int saw = epd_busy_poll_low(200);
    ESP_LOGI(TAG, "A1 write_frame after 0x04: BUSY=%d saw_active_low=%d",
             gpio_get_level(s_cfg.busy), saw);
    ESP_RETURN_ON_ERROR(epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS), TAG, "pwr");

    /*
     * TRES is 768×600. Open full gate window and send 600 rows: visible
     * 768×552 (180° mirrored) then white pad for gates 552..599 so DRF does
     * not scan undefined border SRAM (H-stripe / 花屏 on OTP+fast).
     */
    epd_set_window(EPD_VISIBLE_W, 0, EPD_A1_GATES - 1);
    epd_cmd(0x10, NULL, 0);

    gpio_set_level(s_cfg.dc, 1);
    gpio_set_level(s_cfg.cs, 0);
    esp_err_t err = ESP_OK;
    for (int j = 0; j < EPD_VISIBLE_H && err == ESP_OK; j++) {
        /* Logical top row → panel bottom (180° buffer convention). */
        row_pack_mirrored(row, buf + (size_t)(EPD_VISIBLE_H - 1 - j) * ROW_BYTES);
        err = spi_tx(row, ROW_BYTES);
    }
    if (err == ESP_OK) {
        memset(row, 0x55, ROW_BYTES); /* EPD_COLOR_WHITE packed */
        for (int j = EPD_VISIBLE_H; j < EPD_A1_GATES && err == ESP_OK; j++) {
            err = spi_tx(row, ROW_BYTES);
        }
    }
    gpio_set_level(s_cfg.cs, 1);
    return err;
}

static esp_err_t write_frame_a0(const uint8_t *buf)
{
    static uint8_t row[ROW_BYTES];
    const int H = EPD_VISIBLE_H;
    const int8_t lower_y_base = -1;
    uint8_t z = 0x00;

    epd_cmd(0x04, &z, 0);
    ESP_RETURN_ON_ERROR(epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS), TAG, "pwr");

    for (int j = 0; j < H; j++) {
        int flipped_y = H - 1 - j;
        const uint8_t *src = buf + (size_t)flipped_y * ROW_BYTES;
        int ys = (j < H / 2) ? (j * 2) : (2 * (H - j) + lower_y_base);
        if (ys < 0) {
            ys = 0;
        }
        if (ys > H - 1) {
            ys = H - 1;
        }

        epd_set_window(EPD_VISIBLE_W, ys, ys);
        epd_cmd(0x10, &z, 0);
        row_pack_mirrored(row, src);
        gpio_set_level(s_cfg.dc, 1);
        gpio_set_level(s_cfg.cs, 0);
        esp_err_t err = spi_tx(row, ROW_BYTES);
        gpio_set_level(s_cfg.cs, 1);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}

static esp_err_t epd_refresh(void)
{
    uint8_t z = 0x00;
    ESP_LOGI(TAG, "DISPLAY 0x12; BUSY=%d fast_lut=%d (GDR is COG pin P1.2, not MCU GPIO — cannot log directly)",
             gpio_get_level(s_cfg.busy), (int)s_fast_lut_active);
    epd_cmd(0x12, &z, 1);

    if (s_cfg.variant == EPD_VARIANT_A1) {
        int64_t t0 = now_ms();
        /* Catch a short active-low pulse right after DISPLAY. */
        int early_low = epd_busy_poll_low(50);
        esp_err_t err = epd_wait_busy(BUSY_TIMEOUT_A1_MS);
        int64_t elapsed = now_ms() - t0;
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "A1 refresh BUSY timeout after %lld ms", (long long)elapsed);
            return err;
        }
        if (s_fast_lut_active) {
            ESP_LOGI(TAG, "A1 fast LUT BUSY done in %lld ms early_low=%d",
                     (long long)elapsed, early_low);
        } else {
            /* OTP: report real BUSY only — no soft-wait pad. */
            ESP_LOGI(TAG, "A1 OTP BUSY done in %lld ms early_low=%d",
                     (long long)elapsed, early_low);
        }
        ESP_LOGI(TAG, "A1 refresh done; BUSY_ever_active_low=%d BUSY_now=%d",
                 s_busy_saw_low, gpio_get_level(s_cfg.busy));
        return ESP_OK;
    }

    return epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS);
}

static esp_err_t epd_power_off(void)
{
    uint8_t z = 0x00;
    epd_cmd(0x02, &z, 1);
    return epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS);
}

esp_err_t epd_init(const epd_config_t *cfg)
{
    if (cfg) {
        s_cfg = *cfg;
    } else {
        epd_config_defaults(&s_cfg);
    }

    s_info.variant = s_cfg.variant;
    s_info.name = (s_cfg.variant == EPD_VARIANT_A1) ? "A1" : "A0";
    s_info.width = EPD_VISIBLE_W;
    s_info.height = EPD_VISIBLE_H;
    s_info.frame_bytes = EPD_FRAME_BYTES;

#if EPD_INIT_CANDIDATE == 13
    /* Bit-bang: MOSI/SCK are GPIOs too (no SPI peripheral). */
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << s_cfg.cs) | (1ULL << s_cfg.dc) | (1ULL << s_cfg.rst) |
                        (1ULL << s_cfg.mosi) | (1ULL << s_cfg.sck),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
#else
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << s_cfg.cs) | (1ULL << s_cfg.dc) | (1ULL << s_cfg.rst),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
#endif
    ESP_RETURN_ON_ERROR(gpio_config(&out), TAG, "gpio out");
    /*
     * Hold RST low through the rest of boot (storage/UI). otp-vs-fast ready
     * often saw BUSY=0 here; releasing only at first panel_init gives the COG
     * a multi-second cold boot so MTP→SRAM can finish before OTP DRF.
     */
    gpio_set_level(s_cfg.rst, 0);
    gpio_set_level(s_cfg.cs, 1);
    gpio_set_level(s_cfg.dc, 0);
#if EPD_INIT_CANDIDATE == 13
    gpio_set_level(s_cfg.mosi, 0);
    gpio_set_level(s_cfg.sck, 0);
#endif

    /* BUSY_N is open-drain on JD79665; board has no discrete pull-up on EPD_BUSY. */
    gpio_config_t in = {
        .pin_bit_mask = (1ULL << s_cfg.busy),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&in), TAG, "gpio busy");

    int spi_hz = s_cfg.spi_hz;
    uint32_t spi_flags = 0;
    s_spi_hw = false;
#if EPD_INIT_CANDIDATE == 13
    spi_hz = 100000; /* nominal bit-bang rate */
    ESP_LOGW(TAG, "cand=13 GPIO bit-bang SPI mode0 MSB (no HW SPI)");
#else
    spi_bus_config_t bus = {
        .mosi_io_num = s_cfg.mosi,
        .miso_io_num = -1,
        .sclk_io_num = s_cfg.sck,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");

#if EPD_INIT_CANDIDATE == 9
    spi_hz = 500000; /* E_paper_3.98 A0 measured bring-up clock */
    spi_flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_3WIRE;
#elif (EPD_INIT_CANDIDATE == 4) || (EPD_INIT_CANDIDATE == 6)
    spi_hz = 1000000; /* FrameFilm recommendation */
    spi_flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_3WIRE;
#endif
    int spi_mode = 0; /* CPOL=0 CPHA=0; MSB first is ESP-IDF default */
#if EPD_INIT_CANDIDATE == 7
    spi_mode = 3; /* CPOL=1 CPHA=1 */
#endif
    spi_device_interface_config_t dev = {
        .clock_speed_hz = spi_hz,
        .mode = spi_mode,
        .spics_io_num = -1, /* CS driven manually */
        .queue_size = 1,
        .flags = spi_flags,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(SPI2_HOST, &dev, &s_spi), TAG, "spi dev");
    s_spi_hw = true;
#endif

#if (EPD_INIT_CANDIDATE == 9) || (EPD_INIT_CANDIDATE == 10)
    /* FrameFilm/Natsuki/InkSight: idle DC high after GPIO bring-up. */
    gpio_set_level(s_cfg.dc, 1);
#endif

    s_ready = true;
    ESP_LOGI(TAG,
             "ready variant=%s SPI=%dHz flags=0x%lx cand=%d MOSI=%d SCK=%d CS=%d DC=%d RST=%d BUSY=%d (level=%d) locked_map=MOSI11/SCK12/CS10/DC9/RST8/BUSY13",
             s_info.name, spi_hz, (unsigned long)spi_flags, EPD_INIT_CANDIDATE,
             s_cfg.mosi, s_cfg.sck, s_cfg.cs, s_cfg.dc, s_cfg.rst, s_cfg.busy,
             gpio_get_level(s_cfg.busy));
    return ESP_OK;
}

esp_err_t epd_display_full(const uint8_t *frame)
{
    if (!s_ready || !frame) {
        return ESP_ERR_INVALID_STATE;
    }

    for (int attempt = 0; attempt < 3; attempt++) {
        s_busy_saw_low = 0;
        s_fast_lut_active = false;
        ESP_LOGI(TAG, "display attempt %d/3 BUSY=%d", attempt + 1,
                 gpio_get_level(s_cfg.busy));

        esp_err_t err;
        if (s_cfg.variant == EPD_VARIANT_A1) {
            err = panel_init_a1(false);
        } else {
            err = panel_init_a0();
        }
        if (err != ESP_OK) {
            continue;
        }

        int64_t t0 = now_ms();
        err = (s_cfg.variant == EPD_VARIANT_A1) ? write_frame_a1(frame) : write_frame_a0(frame);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "frame write: %s", esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "frame written in %lld ms", (long long)(now_ms() - t0));

        if (s_cfg.variant == EPD_VARIANT_A1) {
            epd_set_window(EPD_VISIBLE_W, 0, EPD_A1_GATES - 1);
        } else {
            epd_set_window(EPD_VISIBLE_W, 0, EPD_VISIBLE_H - 1);
        }

        t0 = now_ms();
        err = epd_refresh();
        if (err != ESP_OK) {
            continue;
        }
        int64_t phase = now_ms() - t0;
        ESP_LOGI(TAG, "panel refresh phase %lld ms", (long long)phase);

        /*
         * After R20, soft-wait was faking ~14 s while real BUSY was ~1 s.
         * Cold RST reloads factory LUT: otp-vs-fast profile-0 scale ~15565 ms;
         * this glass often loads profile-1 scale ~7930 ms (Natsuki MTP 742 vs
         * 1399 scans). Gate ≥7 s = real factory DRF, not soft-wait.
         */
        if (s_cfg.variant == EPD_VARIANT_A1 && phase < 7000) {
            ESP_LOGW(TAG, "OTP BUSY short (%lld ms) attempt %d/3",
                     (long long)phase, attempt + 1);
            (void)epd_power_off();
            if (attempt < 2) {
                continue;
            }
            ESP_LOGE(TAG, "OTP factory waveform not restored (BUSY %lld ms < 7 s)",
                     (long long)phase);
            return ESP_ERR_INVALID_RESPONSE;
        }

        if (s_cfg.variant == EPD_VARIANT_A1 && phase < 12000) {
            ESP_LOGI(TAG, "OTP factory DRF %lld ms (profile-1 scale; otp-vs-fast was ~15565)",
                     (long long)phase);
        }

        (void)epd_power_off();
        return ESP_OK;
    }

    return ESP_ERR_TIMEOUT;
}

static esp_err_t write_partial_a1(int x, int y, int w, int h, const uint8_t *data)
{
    static uint8_t row[ROW_BYTES];
    const int row_bytes = w / 4;
    int xs, xe, ys, ye;
    uint8_t z = 0x00;

    logical_window_to_panel(x, y, w, h, &xs, &xe, &ys, &ye);

    ESP_LOGI(TAG, "A1 partial PON; logical=%d,%d %dx%d panel=%d..%d,%d..%d BUSY=%d",
             x, y, w, h, xs, xe, ys, ye, gpio_get_level(s_cfg.busy));
    ESP_RETURN_ON_ERROR(epd_cmd_when_idle(0x04, &z, 0), TAG, "pon partial");
    (void)epd_busy_poll_low(200);
    ESP_RETURN_ON_ERROR(epd_wait_busy(BUSY_TIMEOUT_REFRESH_MS), TAG, "pwr partial");

    epd_set_rect(xs, xe, ys, ye);
    epd_cmd(0x10, NULL, 0);

    gpio_set_level(s_cfg.dc, 1);
    gpio_set_level(s_cfg.cs, 0);
    esp_err_t err = ESP_OK;
    for (int j = 0; j < h && err == ESP_OK; j++) {
        /* Logical top of window → panel bottom of window (180°). */
        const uint8_t *src = data + (size_t)(h - 1 - j) * (size_t)row_bytes;
        row_pack_mirrored_n(row, src, row_bytes);
        err = spi_tx(row, (size_t)row_bytes);
    }
    gpio_set_level(s_cfg.cs, 1);
    return err;
}

esp_err_t epd_display_partial(int x, int y, int w, int h, const uint8_t *data)
{
    if (!s_ready || !data) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_cfg.variant != EPD_VARIANT_A1) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (w <= 0 || h <= 0 || (w & 3) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (x < 0 || y < 0 || x > EPD_VISIBLE_W - w || y > EPD_VISIBLE_H - h) {
        return ESP_ERR_INVALID_ARG;
    }

    int xs, xe, ys, ye;
    logical_window_to_panel(x, y, w, h, &xs, &xe, &ys, &ye);

    for (int attempt = 0; attempt < 3; attempt++) {
        s_busy_saw_low = 0;
        ESP_LOGI(TAG, "partial attempt %d/3 win=%d,%d %dx%d BUSY=%d",
                 attempt + 1, x, y, w, h, gpio_get_level(s_cfg.busy));

        s_fast_lut_active = false;
        esp_err_t err = panel_init_a1(false);
        if (err != ESP_OK) {
            continue;
        }

        int64_t t0 = now_ms();
        err = write_partial_a1(x, y, w, h, data);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "partial write: %s", esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "partial written in %lld ms", (long long)(now_ms() - t0));

        /* Re-arm the same window for DRF (OTP waveform; PMODE already 1). */
        epd_set_rect(xs, xe, ys, ye);

        t0 = now_ms();
        err = epd_refresh();
        if (err != ESP_OK) {
            continue;
        }
        ESP_LOGI(TAG, "panel refresh phase %lld ms", (long long)(now_ms() - t0));

        (void)epd_power_off();
        return ESP_OK;
    }

    return ESP_ERR_TIMEOUT;
}

esp_err_t epd_display_fast(const uint8_t *frame)
{
    if (!s_ready || !frame) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_cfg.variant != EPD_VARIANT_A1) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    const epd_lut_patch_t *patches = k_lut_fast;
    const size_t npatches = sizeof(k_lut_fast) / sizeof(k_lut_fast[0]);

    for (int attempt = 0; attempt < 3; attempt++) {
        s_busy_saw_low = 0;
        s_fast_lut_active = true;
        ESP_LOGI(TAG, "fast display attempt %d/3 lut=%s BUSY=%d",
                 attempt + 1, k_lut_fast_name, gpio_get_level(s_cfg.busy));

        esp_err_t err = panel_init_a1(true);
        if (err != ESP_OK) {
            continue;
        }

        int64_t t0 = now_ms();
        err = epd_write_r20(patches, npatches);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "R20: %s", esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "R20 loaded in %lld ms", (long long)(now_ms() - t0));

        t0 = now_ms();
        err = write_frame_a1(frame);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "fast frame write: %s", esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "fast frame written in %lld ms", (long long)(now_ms() - t0));

        epd_set_window(EPD_VISIBLE_W, 0, EPD_A1_GATES - 1);

        t0 = now_ms();
        err = epd_refresh();
        if (err != ESP_OK) {
            continue;
        }
        ESP_LOGI(TAG, "panel refresh phase %lld ms", (long long)(now_ms() - t0));

        (void)epd_power_off();
        return ESP_OK;
    }

    s_fast_lut_active = false;
    return ESP_ERR_TIMEOUT;
}

esp_err_t epd_display_partial_fast(int x, int y, int w, int h, const uint8_t *data)
{
    if (!s_ready || !data) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_cfg.variant != EPD_VARIANT_A1) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (w <= 0 || h <= 0 || (w & 3) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (x < 0 || y < 0 || x > EPD_VISIBLE_W - w || y > EPD_VISIBLE_H - h) {
        return ESP_ERR_INVALID_ARG;
    }

    int xs, xe, ys, ye;
    logical_window_to_panel(x, y, w, h, &xs, &xe, &ys, &ye);

    const epd_lut_patch_t *patches = k_lut_fast;
    const size_t npatches = sizeof(k_lut_fast) / sizeof(k_lut_fast[0]);

    for (int attempt = 0; attempt < 3; attempt++) {
        s_busy_saw_low = 0;
        s_fast_lut_active = true;
        ESP_LOGI(TAG, "partial_fast attempt %d/3 lut=%s win=%d,%d %dx%d BUSY=%d",
                 attempt + 1, k_lut_fast_name, x, y, w, h, gpio_get_level(s_cfg.busy));

        esp_err_t err = panel_init_a1(true);
        if (err != ESP_OK) {
            continue;
        }

        int64_t t0 = now_ms();
        err = epd_write_r20(patches, npatches);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "R20: %s", esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "R20 loaded in %lld ms", (long long)(now_ms() - t0));

        t0 = now_ms();
        err = write_partial_a1(x, y, w, h, data);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "partial_fast write: %s", esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "partial_fast written in %lld ms", (long long)(now_ms() - t0));

        /* Re-arm the same window for DRF (custom LUT; PMODE already 1). */
        epd_set_rect(xs, xe, ys, ye);

        t0 = now_ms();
        err = epd_refresh();
        if (err != ESP_OK) {
            continue;
        }
        ESP_LOGI(TAG, "panel refresh phase %lld ms", (long long)(now_ms() - t0));

        (void)epd_power_off();
        return ESP_OK;
    }

    s_fast_lut_active = false;
    return ESP_ERR_TIMEOUT;
}
