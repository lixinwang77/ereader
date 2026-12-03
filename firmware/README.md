# firmware — SoftAP 传书（M6）+ 面板驱动

ESP-IDF project for 合宙 **ESP32-S3 N16R8V** + Huawei panel `SE0398NZ07-FNG-A1` (JD79665AA).

传书按仓库 [`docs/项目文档.md`](../docs/项目文档.md) §6–8：**SoftAP + 设备网页**，不做 Flutter / 原生 App。

## Storage choice (N16R8V)

| 用途 | 介质 | 说明 |
|------|------|------|
| 传书静态页 | **LittleFS** partition `web` (1MB) | 源码 `web/`；首次启动从固件内嵌种子写入 |
| 书籍 `.ebk` | **SD / FATFS**（优先） | SDMMC 1-bit 草案脚：CLK=14 CMD=15 D0=16（避开 EPD 11/12/10/9/8/13） |
| 书籍回退 | LittleFS partition `storage` | 无卡或挂载失败时自动回退；`/api/info` 的 `storage` 字段标明 |

SPIFFS 已弃用，不采用。完整书架仍属后续里程碑；本切片只把文件落到 `books/`。

## Build & flash (Ubuntu)

```bash
source ~/.espressif/v5.x/esp-idf/export.sh   # or your IDF install
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM1 flash monitor
```

Serial is usually the QinHeng CH343/CH9102 ACM device (`/dev/serial/by-id/usb-1a86_*`).

## How to test SoftAP transfer

1. Flash and open serial monitor. Note lines like:
   - `SoftAP SSID=EReader-DBG password=33355555 URL=http://192.168.7.1/`
2. On phone/laptop: join **EReader-DBG** / **33355555** (WPA2). Keep using this Wi-Fi (do not fall back to cellular).
3. Browser: open **http://192.168.7.1/**
4. Optional curl checks (from a host on the SoftAP):

```bash
curl http://192.168.7.1/api/info
curl http://192.168.7.1/api/books

# Upload a minimal .ebk via begin/chunk/commit (see web/index.html for CRC helpers).
# Or use the page button “TXT 临时打成最小 .ebk” then upload.
```

5. Panel (if e-ink init OK): shows SSID / password / URL; after a successful commit, a short ASCII status refresh.

### API (docs §6)

| Method | Path | Purpose |
|--------|------|---------|
| GET | `/` | Static page from LittleFS |
| GET | `/api/info` | `protocol_version`, free space, storage backend |
| GET | `/api/books` | Book list |
| POST | `/api/books/{id}/begin` | JSON `{size,crc32,title}` |
| PUT | `/api/books/{id}/chunk?offset=N` | Body = chunk; `X-CRC32` or `?crc32=` |
| POST | `/api/books/{id}/commit` | Verify size+CRC, require `EBK1` magic, rename into place |
| GET | `/api/books/{id}/status` | Resume helper |
| DELETE | `/api/books/{id}` | Delete book (+ placeholder cache/progress files) |

`protocol_version` is **1**. M7 will expand `web/` with full TXT→`.ebk` conversion; M6 page already exercises the chunked API and ships a temporary minimal packer for lab tests.

## EPD defaults (Kconfig)

| Signal | GPIO |
|--------|------|
| DIN/MOSI | 11 |
| CLK/SCK  | 12 |
| CS       | 10 |
| DC       | 9 |
| RST      | 8 |
| BUSY     | 13 |

Panel variant defaults to **A1** (CS-per-byte init candidate 10).


## Bookshelf UI

Portrait **552×768** bookshelf matching the uploaded UI design (restacked on fast LUT `main`):

- Header `书架` + `共 N 本`; sticky **传书**; books with `%` / `未读`; inverted selection; footer `p / P`
- UI refreshes use **`epd_display_fast`** (short R20 LUT); privacy blank uses OTP full refresh
- SoftAP starts **only** from 传书 (SSID `EReader-DBG`). Do **not** join that SoftAP from ubuntu-for-ai host Wi-Fi
- Empty shelf seeds embedded `demo.ebk` once

### Keys (GPIO 4/5/6/7 active-low by default)

| Screen | Left (PREV) | Home (OK) | Right (NEXT) | Power |
|--------|-------------|-----------|--------------|-------|
| Bookshelf | short↑ / long prev page | open book / 传书 | short↓ / long next page | blank |
| Reading | short prev page / long → shelf | long → shelf | short/hold next page | blank |
| Transfer | any key exits | any | any | blank |
| Blank | — | — | — | wake → bookshelf |

```bash
cd firmware && idf.py -p /dev/ttyACM0 flash monitor
```
