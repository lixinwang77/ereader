#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 2bpp colour codes (community / MoInk measured mapping). */
#define EPD_COLOR_BLACK  0x00
#define EPD_COLOR_WHITE  0x01
#define EPD_COLOR_YELLOW 0x02
#define EPD_COLOR_RED    0x03

#define EPD_VISIBLE_W 768
#define EPD_VISIBLE_H 552
#define EPD_FRAME_BYTES ((EPD_VISIBLE_W / 4) * EPD_VISIBLE_H) /* 105984 */

typedef enum {
    EPD_VARIANT_A0 = 0,
    EPD_VARIANT_A1 = 1,
} epd_variant_t;

typedef struct {
    int mosi;
    int sck;
    int cs;
    int dc;
    int rst;
    int busy;
    int spi_hz;
    epd_variant_t variant;
} epd_config_t;

typedef struct {
    const char *name;
    uint16_t width;
    uint16_t height;
    size_t frame_bytes;
    epd_variant_t variant;
} epd_info_t;

/**
 * Fill config with Kconfig defaults (GPIO mapping from docs §3.2).
 */
void epd_config_defaults(epd_config_t *cfg);

/**
 * Init SPI + GPIOs. Pass NULL to use Kconfig defaults.
 */
esp_err_t epd_init(const epd_config_t *cfg);

const epd_info_t *epd_get_info(void);

/** Current BUSY pin level (0 = busy for active-low panels). */
int epd_busy_level(void);

/**
 * Full refresh: panel init → write 2bpp frame → DISPLAY → power off.
 * `frame` must be EPD_FRAME_BYTES of 2bpp packed pixels (MSB-first groups),
 * row-major, top-to-bottom in the caller's logical buffer (driver applies
 * the panel's 180° / mirror packing).
 *
 * On success returns ESP_OK. ESP_ERR_TIMEOUT means BUSY stuck (often NFC MCU
 * still driving the boost board).
 */
esp_err_t epd_display_full(const uint8_t *frame);

/**
 * PLL (R30) used by the next epd_display_full() calls. 0 or 0x08 = OTP
 * dynamic clock (~15 s DRF); 0x07 = 120 Hz runs the same factory four-colour
 * waveform in ~6.4 s (Natsuki docs/06 §2).
 */
void epd_set_full_pll(uint8_t pll);

/** RST low time before an OTP refresh (reloads the factory waveform). */
void epd_set_otp_reset_ms(uint32_t ms);

/**
 * Windowed (partial) refresh via R83 PMODE — for page/UI region updates.
 *
 * `x,y,w,h` are visible-glass coordinates (origin top-left of the logical
 * buffer). `w` must be a multiple of 4 (2bpp byte boundary). `data` is a
 * tightly packed `w*h/4` byte buffer (same colour codes as full); row stride
 * is `w/4`, not the full-frame stride.
 *
 * Flow mirrors full refresh (init → PON → R83+DTM → R83+DRF → POF) but only
 * transfers the window. OTP waveform still drives DRF, so BUSY time stays
 * near full-refresh scale until a short custom LUT is loaded.
 *
 * Returns ESP_ERR_INVALID_ARG for a bad window, ESP_ERR_NOT_SUPPORTED on A0,
 * ESP_ERR_TIMEOUT on BUSY stuck.
 */
esp_err_t epd_display_partial(int x, int y, int w, int h, const uint8_t *data);

/**
 * Full-screen fast refresh via a short custom R20 LUT (register waveform).
 *
 * Same frame format as epd_display_full(). Uses PSR register-LUT select
 * (4B F9), PLL 120 Hz, and a Natsuki-style P12/N24 direct-update table
 * (black→L01×12, white/yellow→L10×24). Expected DRF is hundreds of ms,
 * not OTP's ~15 s — quality/ghosting trade off vs OTP four-colour.
 *
 * Does not program MTP. After this call the COG's runtime LUT may still
 * be the custom table until the next hard reset + OTP init (see Natsuki
 * docs/06-refresh-experiments.md).
 */
esp_err_t epd_display_fast(const uint8_t *frame);

/**
 * Experimental fast-waveform controls (A1). variant: 0 legacy P12/N24 all
 * pixels; 1 differential, black Mode0 P / white Mode1 N; 2 differential with
 * Mode0 white; 3 all pixels with the variant-1 waveform. Pass -1 to keep a
 * field. Changing anything forces the next fast refresh to drive every pixel.
 */
void epd_fast_set_wave(int variant, int black_scans, int white_scans, int vsn1);
void epd_fast_get_wave(int *variant, int *black_scans, int *white_scans, int *vsn1);
/** Touch-ups: a freshly whitened pixel gets `count` (0–3) extra Mode1 N pulses
 *  of `scans` scans on the following fast refreshes. -1 keeps a field. */
void epd_fast_set_touch(int count, int scans);
void epd_fast_get_touch(int *count, int *scans);
/** Forget the previous frame: the next fast refresh drives every pixel. */
void epd_fast_invalidate(void);

/**
 * Windowed partial refresh with the same short custom R20 LUT as
 * epd_display_fast() — for page/UI region updates at paging-viable speed.
 *
 * Window / buffer rules match epd_display_partial(). Combines R83 PMODE
 * with PSR register-LUT (4B F9), PLL 120 Hz, and P12/N24 DU over R20.
 * Expected DRF is hundreds of ms (not OTP ~15 s); SPI cost scales with
 * the window instead of the full frame.
 *
 * Returns ESP_ERR_INVALID_ARG for a bad window, ESP_ERR_NOT_SUPPORTED on A0,
 * ESP_ERR_TIMEOUT on BUSY stuck.
 */
esp_err_t epd_display_partial_fast(int x, int y, int w, int h, const uint8_t *data);


/*
 * Fast-refresh warm path. After one full fast init (hardware reset +
 * registers), later fast refreshes skip only the reset and its delays; every
 * register and the R20 waveform are still written, then PON. Any OTP refresh,
 * partial refresh, waveform rail change or error goes back to a full init.
 */
/*
 * Refresh schemes for comparing on the device (reading menu 刷新方案).
 * User tests (12-19): the per-page hardware reset is what fades text (and
 * with it the ghosts); BUSY interrupt / frame DMA / early PON, VCOM to GND
 * and a short reset changed nothing. So B–D skip the reset and differ only
 * in the waveform:
 *   A NORMAL       full reset every page (as before PR #60), P16, VSN_1 0x3A
 *   B FAST         no reset, P16, VSN_1 0x3A
 *   C STRONG_WHITE no reset, white erase rail VSN_1 0x3A → 0x44
 *   D LIGHT_BLACK  no reset, black drive P16 → P12 (text easier to erase)
 * B–D use the BUSY interrupt, pipelined frame write and PON while rendering.
 */
typedef enum {
    EPD_FAST_SCHEME_NORMAL = 0,
    EPD_FAST_SCHEME_FAST,
    EPD_FAST_SCHEME_STRONG_WHITE,
    EPD_FAST_SCHEME_LIGHT_BLACK,
    EPD_FAST_SCHEME_COUNT,
} epd_fast_scheme_t;
void epd_fast_set_scheme(int scheme);
int epd_fast_get_scheme(void);

/** Enable / disable the warm path (Kconfig EPD_FAST_KEEP_INIT is the default). */
void epd_fast_set_keep_init(bool on);
bool epd_fast_get_keep_init(void);
/**
 * Write the fast registers and power the panel on now for the fast refresh
 * that follows (the caller then renders the page while the pumps start). No-op unless the warm path
 * is ready. The next epd_display_fast() must follow; otherwise call
 * epd_fast_cancel_warmup() to power off again.
 */
void epd_fast_warmup(void);
/** BUSY interrupt + pipelined frame DMA (on by default); off = old polling and
 *  one SPI transaction per row, for comparison (bench `fastio 0|1`). */
void epd_set_fast_io(bool on);
bool epd_get_fast_io(void);
void epd_fast_cancel_warmup(void);

/*
 * Per-refresh timing ("pagetime"): one log line per fast refresh with the
 * render, rotate, encode, power-on, init, R20, frame write, refresh and
 * power-off times. Off by default (Kconfig EPD_PERF_LOG / bench `pagetime`).
 */
typedef enum {
    EPD_PERF_RENDER = 0,
    EPD_PERF_ROTATE,
    EPD_PERF_STAGE_COUNT,
} epd_perf_stage_t;

void epd_perf_set_enabled(bool on);
bool epd_perf_enabled(void);
/**
 * Start of a screen update (key handled); "total" in the log counts from
 * here. Returns false (and changes nothing) if one is already open; only the
 * caller that got true calls epd_perf_end().
 */
bool epd_perf_begin(void);
void epd_perf_end(void);
/** Key → end of refresh of the last fast refresh inside a begin/end window, ms (0 = none yet). */
int epd_perf_last_ms(void);
/** Add `us` microseconds to a caller-side stage of the current update. */
void epd_perf_note(epd_perf_stage_t stage, int64_t us);

#ifdef __cplusplus
}
#endif
