# firmware — M1 e-ink bring-up

ESP-IDF project for 合宙 **ESP32-S3 N16R8V** + Huawei panel `SE0398NZ07-FNG-A1` (JD79665AA).

## Build & flash (Ubuntu)

```bash
source ~/.espressif/v6.1/esp-idf/export.sh   # or your IDF install
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM1 flash monitor
```

Serial port on this machine is usually the QinHeng CH343/CH9102 ACM device (`/dev/serial/by-id/usb-1a86_*`), not the Samsung phone ACM.

## Defaults (Kconfig)

| Signal | GPIO |
|--------|------|
| DIN/MOSI | 11 |
| CLK/SCK  | 12 |
| CS       | 10 |
| DC       | 9 |
| RST      | 8 |
| BUSY     | 13 |

Panel variant defaults to **A1**. Change under `Component config → eReader EPD driver`.

## M1 test

On boot the firmware draws four colour blocks (black / white / yellow / red) and prints full-refresh time in ms on the UART.
