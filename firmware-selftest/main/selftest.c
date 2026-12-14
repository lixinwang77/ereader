/*
 * 主板 v0.2 自检固件：不接墨水屏也能跑。
 *
 * 日志走 ESP32-S3 原生 USB（USB-C 直连电脑即可），流程：
 *   1. 芯片 / Flash / PSRAM
 *   2. 电源：VBUS_DET、充电状态、电池电压
 *   3. microSD：卡检测、Q11 供电、4-bit 挂载、读写文件
 *   4. 屏电源 Q12：打开 10 秒给万用表量 EPD_3V3，再关掉
 *   5. Wi-Fi 扫描（检查天线）
 *   6. 之后一直监视按键和电源状态；长按 OK 2 秒重新跑一遍
 *
 * 引脚与 hardware/main-board-v0.2 原理图一致。
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_psram.h"
#include "esp_mac.h"
#include "esp_log.h"

/* ---- pins (schematic v0.2) ---- */
#define PIN_VBAT_ADC   1   /* ADC1_CH0, VBAT / 2 (R17/R18 1M) */
#define PIN_CHG_STAT   2   /* TP4056 CHRG via BAT54, low = charging */
#define PIN_KEY_PREV   4
#define PIN_KEY_OK     5
#define PIN_KEY_NEXT   6
#define PIN_KEY_POWER  7
#define PIN_EPD_RST    8
#define PIN_EPD_BUSY   13
#define PIN_SD_CLK     14
#define PIN_SD_CMD     15
#define PIN_SD_D0      16
#define PIN_SD_D1      17
#define PIN_SD_D2      18
#define PIN_SD_D3      21
#define PIN_VBUS_DET   38  /* VBUS * 150k/(100k+150k) */
#define PIN_SD_PWR_EN  39  /* low = SD_3V3 on (Q11) */
#define PIN_EPD_PWR_EN 40  /* low = EPD_3V3 on (Q12) */
#define PIN_SD_CD      41  /* card detect, 1M pull-up */

#define EPD_ON_SECONDS 10

typedef enum { R_SKIP = 0, R_PASS, R_FAIL, R_WARN } result_t;
static const char *rstr(result_t r)
{
    switch (r) {
    case R_PASS: return "通过";
    case R_FAIL: return "失败";
    case R_WARN: return "注意";
    default: return "跳过";
    }
}

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static bool s_cali_ok;
static bool s_wifi_inited;

static const int k_keys[4] = {PIN_KEY_PREV, PIN_KEY_OK, PIN_KEY_NEXT, PIN_KEY_POWER};
static const char *k_key_names[4] = {"左键 PREV (SW11)", "确定 OK (SW12)", "右键 NEXT (SW13)", "电源键 POWER (J13)"};

static void line(void) { printf("------------------------------------------------------------\n"); }

static void pins_init(void)
{
    /* Power switches first, both off (high), before anything else */
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << PIN_SD_PWR_EN) | (1ULL << PIN_EPD_PWR_EN),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_set_level(PIN_SD_PWR_EN, 1);
    gpio_set_level(PIN_EPD_PWR_EN, 1);
    gpio_config(&out);

    /* EPD RST held low so a half-connected panel stays quiet */
    gpio_config_t rst = {.pin_bit_mask = 1ULL << PIN_EPD_RST, .mode = GPIO_MODE_OUTPUT};
    gpio_set_level(PIN_EPD_RST, 0);
    gpio_config(&rst);

    /* Keys, VBUS_DET, SD_CD have external pull-ups/dividers */
    gpio_config_t in = {
        .pin_bit_mask = (1ULL << PIN_KEY_PREV) | (1ULL << PIN_KEY_OK) | (1ULL << PIN_KEY_NEXT) |
                        (1ULL << PIN_KEY_POWER) | (1ULL << PIN_VBUS_DET) | (1ULL << PIN_SD_CD),
        .mode = GPIO_MODE_INPUT,
    };
    gpio_config(&in);

    /* CHG_STAT: open drain behind BAT54, needs the internal pull-up */
    gpio_config_t chg = {.pin_bit_mask = 1ULL << PIN_CHG_STAT, .mode = GPIO_MODE_INPUT,
                         .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&chg);

    /* BUSY: pulled down so "no panel" reads a stable 0 */
    gpio_config_t busy = {.pin_bit_mask = 1ULL << PIN_EPD_BUSY, .mode = GPIO_MODE_INPUT,
                          .pull_down_en = GPIO_PULLDOWN_ENABLE};
    gpio_config(&busy);
}

static void adc_init(void)
{
    adc_oneshot_unit_init_cfg_t ucfg = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&ucfg, &s_adc));
    adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, ADC_CHANNEL_0, &ccfg));
    adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_0, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    s_cali_ok = adc_cali_create_scheme_curve_fitting(&cal, &s_cali) == ESP_OK;
}

/* Battery voltage in mV (divider x2), averaged */
static int vbat_mv(void)
{
    int sum = 0, n = 0;
    for (int i = 0; i < 16; i++) {
        int raw = 0, mv = 0;
        if (adc_oneshot_read(s_adc, ADC_CHANNEL_0, &raw) != ESP_OK) continue;
        if (s_cali_ok) adc_cali_raw_to_voltage(s_cali, raw, &mv);
        else mv = raw * 3100 / 4095;
        sum += mv;
        n++;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return n ? sum * 2 / n : -1;
}

static void test_chip(result_t *r)
{
    line();
    printf("[1] 芯片 / Flash / PSRAM\n");
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    uint32_t flash = 0;
    esp_flash_get_physical_size(NULL, &flash);
    size_t psram = esp_psram_is_initialized() ? esp_psram_get_size() : 0;
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    printf("    芯片 ESP32-S3 rev %d.%d, %d 核\n", ci.revision / 100, ci.revision % 100, ci.cores);
    printf("    MAC %02X:%02X:%02X:%02X:%02X:%02X\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    printf("    Flash %lu MB（应为 16）\n", (unsigned long)(flash >> 20));
    printf("    PSRAM %u MB（应为 8）\n", (unsigned)(psram >> 20));
    *r = (flash >= (16u << 20) && psram >= (8u << 20)) ? R_PASS : R_FAIL;
    printf("    => %s\n", rstr(*r));
}

static void test_power(result_t *r_vbus, result_t *r_bat)
{
    line();
    printf("[2] 电源\n");
    int vbus = gpio_get_level(PIN_VBUS_DET);
    int chg = gpio_get_level(PIN_CHG_STAT);
    int vb = vbat_mv();
    printf("    VBUS_DET (GPIO38) = %d  %s\n", vbus, vbus ? "检测到 USB 5V" : "没检测到 USB（电池供电？）");
    printf("    CHG_STAT (GPIO2)  = %d  %s\n", chg, chg ? "不在充电（无电池 / 已充满 / 无 USB）" : "正在充电（红灯应亮）");
    printf("    VBAT (GPIO1 x2)   = %d.%02d V\n", vb / 1000, (vb % 1000) / 10);
    *r_vbus = vbus ? R_PASS : R_WARN;
    if (vb < 500) {
        printf("    电池端几乎 0V：没接电池，或者 J11 / R17 / R18 有问题\n");
        *r_bat = R_WARN;
    } else if (vb > 4350) {
        printf("    电池端 > 4.35V：偏高，检查 R17/R18 是否焊反成别的阻值\n");
        *r_bat = R_FAIL;
    } else if (vb < 3000) {
        printf("    电池端 < 3.0V：没接电池时 TP4056 的输出会来回跳，正常；接了电池就偏低\n");
        *r_bat = R_WARN;
    } else {
        *r_bat = R_PASS;
    }
    printf("    => USB 检测 %s，电池电压 %s\n", rstr(*r_vbus), rstr(*r_bat));
}

static result_t test_sd(void)
{
    line();
    printf("[3] microSD\n");
    int cd = gpio_get_level(PIN_SD_CD);
    printf("    卡检测 SD_CD (GPIO41) = %d（插卡、拔卡各看一次，两种状态应该不同）\n", cd);

    gpio_set_level(PIN_SD_PWR_EN, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    printf("    已打开 SD 电源（GPIO39 = 0，Q11 导通）\n");

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    esp_vfs_fat_sdmmc_mount_config_t mcfg = {.format_if_mount_failed = false, .max_files = 4,
                                             .allocation_unit_size = 16 * 1024};
    sdmmc_card_t *card = NULL;
    esp_err_t err = ESP_FAIL;
    const char *mode = "";

    for (int width = 4; width >= 1; width -= 3) {
        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
        slot.width = width;
        slot.clk = PIN_SD_CLK;
        slot.cmd = PIN_SD_CMD;
        slot.d0 = PIN_SD_D0;
        if (width == 4) {
            slot.d1 = PIN_SD_D1;
            slot.d2 = PIN_SD_D2;
            slot.d3 = PIN_SD_D3;
        }
        err = esp_vfs_fat_sdmmc_mount("/sd", &host, &slot, &mcfg, &card);
        if (err == ESP_OK) {
            mode = width == 4 ? "4-bit" : "1-bit";
            break;
        }
        printf("    %d-bit 挂载失败：%s\n", width, esp_err_to_name(err));
    }

    result_t r = R_FAIL;
    if (err == ESP_OK) {
        printf("    挂载成功（%s）：%s, %llu MB\n", mode, card->cid.name,
               ((unsigned long long)card->csd.capacity) * card->csd.sector_size / (1024 * 1024));
        const char *path = "/sd/selftest.txt";
        const char *msg = "ereader v0.2 selftest ok\n";
        FILE *f = fopen(path, "w");
        bool ok = false;
        if (f) {
            fputs(msg, f);
            fclose(f);
            char buf[64] = {0};
            f = fopen(path, "r");
            if (f) {
                fgets(buf, sizeof(buf), f);
                fclose(f);
                ok = strcmp(buf, msg) == 0;
            }
            remove(path);
        }
        printf("    写入 / 读回测试文件：%s\n", ok ? "一致" : "失败");
        r = ok ? (strcmp(mode, "4-bit") == 0 ? R_PASS : R_WARN) : R_FAIL;
        if (r == R_WARN) printf("    只有 1-bit 能用：查 SD_D1/D2/D3（GPIO17/18/21）和 R34–R36\n");
        esp_vfs_fat_sdcard_unmount("/sd", card);
    } else {
        printf("    没挂上：卡是否插好、是否 FAT32；量 SD_3V3（C33）是否 3.3V\n");
    }
    gpio_set_level(PIN_SD_PWR_EN, 1);
    printf("    已关闭 SD 电源\n");
    printf("    => %s\n", rstr(r));
    return r;
}

static void test_epd_power(void)
{
    line();
    printf("[4] 屏电源开关 Q12（没接屏，只能用万用表量）\n");
    printf("    现在 GPIO40 = 1（关）：EPD_3V3（C1 / C2 / L1 左端）应接近 0V\n");
    vTaskDelay(pdMS_TO_TICKS(3000));
    gpio_set_level(PIN_EPD_PWR_EN, 0);
    printf("    GPIO40 = 0（开）%d 秒：EPD_3V3 应约 3.3V，倒计时：", EPD_ON_SECONDS);
    fflush(stdout);
    for (int i = EPD_ON_SECONDS; i > 0; i--) {
        printf("%d ", i);
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    printf("\n    BUSY (GPIO13) = %d（没接屏时为 0）\n", gpio_get_level(PIN_EPD_BUSY));
    gpio_set_level(PIN_EPD_PWR_EN, 1);
    printf("    已关闭屏电源。结果以万用表读数为准\n");
}

static result_t test_wifi(void)
{
    line();
    printf("[5] Wi-Fi 扫描（检查天线）\n");
    if (!s_wifi_inited) {
        esp_err_t e = nvs_flash_init();
        if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            nvs_flash_erase();
            nvs_flash_init();
        }
        esp_netif_init();
        esp_event_loop_create_default();
        esp_netif_create_default_wifi_sta();
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&cfg) != ESP_OK) {
            printf("    Wi-Fi 初始化失败\n    => %s\n", rstr(R_FAIL));
            return R_FAIL;
        }
        esp_wifi_set_mode(WIFI_MODE_STA);
        s_wifi_inited = true;
    }
    esp_wifi_start();
    esp_err_t err = esp_wifi_scan_start(NULL, true);
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    wifi_ap_record_t recs[10];
    uint16_t m = n > 10 ? 10 : n;
    esp_wifi_scan_get_ap_records(&m, recs);
    esp_wifi_stop();
    if (err != ESP_OK) {
        printf("    扫描失败：%s\n    => %s\n", esp_err_to_name(err), rstr(R_FAIL));
        return R_FAIL;
    }
    printf("    找到 %u 个网络，最强的 %u 个：\n", n, m);
    int best = -127;
    for (int i = 0; i < m; i++) {
        printf("      %4d dBm  ch%-2d  %s\n", recs[i].rssi, recs[i].primary, (char *)recs[i].ssid);
        if (recs[i].rssi > best) best = recs[i].rssi;
    }
    result_t r = n == 0 ? R_FAIL : (best < -75 ? R_WARN : R_PASS);
    if (r == R_WARN) printf("    信号都偏弱：靠近路由器再试；手机在同一位置一般比这里强 10–20 dB 算正常\n");
    printf("    => %s\n", rstr(r));
    return r;
}

static void run_all(void)
{
    result_t chip, vbus, bat, sd, wifi;
    printf("\n\n============================================================\n");
    printf(" 阅读器主板 v0.2 自检\n");
    printf("============================================================\n");
    test_chip(&chip);
    test_power(&vbus, &bat);
    sd = test_sd();
    test_epd_power();
    wifi = test_wifi();
    line();
    printf("汇总\n");
    printf("    芯片/Flash/PSRAM  %s\n", rstr(chip));
    printf("    USB 检测          %s\n", rstr(vbus));
    printf("    电池电压          %s\n", rstr(bat));
    printf("    microSD           %s\n", rstr(sd));
    printf("    屏电源 Q12        看万用表\n");
    printf("    Wi-Fi             %s\n", rstr(wifi));
    line();
    printf("现在进入监视模式：逐个按下四个键，每个键应出现“按下 / 松开”。\n");
    printf("插拔 USB、电池、TF 卡时会打印状态变化。长按 OK 2 秒重新自检。\n");
    line();
}

void app_main(void)
{
    pins_init();
    adc_init();

    /* USB-Serial-JTAG drops output until the host opens the port */
    for (int i = 5; i > 0; i--) {
        printf("自检将在 %d 秒后开始…\n", i);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    run_all();

    int last_key[4];
    for (int i = 0; i < 4; i++) last_key[i] = gpio_get_level(k_keys[i]);
    int last_vbus = gpio_get_level(PIN_VBUS_DET);
    int last_chg = gpio_get_level(PIN_CHG_STAT);
    int last_cd = gpio_get_level(PIN_SD_CD);
    TickType_t ok_down = 0, last_status = xTaskGetTickCount();
    bool seen[4] = {false};

    while (true) {
        for (int i = 0; i < 4; i++) {
            int v = gpio_get_level(k_keys[i]);
            if (v != last_key[i]) {
                last_key[i] = v;
                printf("  %s %s（GPIO%d = %d）\n", k_key_names[i], v ? "松开" : "按下", k_keys[i], v);
                if (!v && !seen[i]) {
                    seen[i] = true;
                    if (seen[0] && seen[1] && seen[2] && seen[3]) printf("  四个键都按过了 => 按键 通过\n");
                }
                if (i == 1) ok_down = v ? 0 : xTaskGetTickCount();
            }
        }
        if (ok_down && xTaskGetTickCount() - ok_down > pdMS_TO_TICKS(2000)) {
            ok_down = 0;
            run_all();
        }
        int vbus = gpio_get_level(PIN_VBUS_DET), chg = gpio_get_level(PIN_CHG_STAT), cd = gpio_get_level(PIN_SD_CD);
        if (vbus != last_vbus || chg != last_chg || cd != last_cd ||
            xTaskGetTickCount() - last_status > pdMS_TO_TICKS(10000)) {
            int vb = vbat_mv();
            printf("  [状态] USB %s | %s | 电池 %d.%02d V | TF 检测脚 %d\n", vbus ? "有" : "无",
                   chg ? "未充电" : "充电中", vb / 1000, (vb % 1000) / 10, cd);
            last_vbus = vbus;
            last_chg = chg;
            last_cd = cd;
            last_status = xTaskGetTickCount();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
