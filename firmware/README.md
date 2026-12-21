# firmware — ESP-IDF 固件

ESP-IDF project for the ESP32-S3 (合宙 **ESP32-S3 N16R8V** dev board, or main board v0.2 with ESP32-S3-WROOM-1-N16R8) + Huawei panel `SE0398NZ07-FNG-A1` (JD79665AA): bookshelf, reader, SoftAP 传书 page, deep sleep.

传书按仓库 [`docs/项目文档.md`](../docs/项目文档.md) §6–8：**SoftAP + 设备网页**，不做 Flutter / 原生 App。

## Storage choice (N16R8V)

| 用途 | 介质 | 说明 |
|------|------|------|
| 传书静态页 | 嵌在 app 固件里 | 源码 `web/index.html`，构建时 gzip 嵌入（`components/transfer/CMakeLists.txt`）；`web` LittleFS 分区（1MB）仍挂载，但现在不放东西 |
| 原生字库 | LittleFS partition `storage` → `/storage/fonts` | **始终挂载**（有 SD 时书在卡上，字库仍在 Flash）；从传书网页「字库」上传安装，见 docs/字体.md §5。也认 SD 卡上的 `/sdcard/fonts`（`storage` 里没有该字号时），拔插卡后重新查找 |
| 阅读设置 | `storage` → `/storage/read_settings.bin` | 总在内部存储，拔卡不变（见下文 Progress） |
| 书籍 `.ebk` | **SD / FATFS**（优先） | SDMMC 4-bit，回退 1-bit：CLK=14 CMD=15 D0=16 D1/D2/D3=17/18/21，卡检测 GPIO41（避开 EPD 11/12/10/9/8/13）；书、进度、书签、页缓存都在 `/sdcard/books`。单本书最多 16 MB |
| 书籍回退 | 同上 `storage` → `/storage/books` | 无卡或挂载失败时；`/api/info` 的 `storage` 字段标明 |

SPIFFS 已弃用，不采用。

## Main board v0.2

- Console / `idf.py monitor` is on the **native USB-C** (USB-Serial-JTAG, `/dev/cu.usbmodem*` on macOS); the board has no USB-UART chip. UART0 is still on TP10 (TX) / TP11 (RX).
- Panel power: **GPIO40** low turns on EPD_3V3 (Q12). microSD power: **GPIO39** low turns on SD_3V3 (Q11). `power_init()` turns both on at boot; deep sleep turns SD off and keeps the panel powered (`menuconfig → eReader power → Keep EPD powered during deep sleep`).
- microSD runs 4-bit (D1/D2/D3 = GPIO17/18/21), falling back to 1-bit.
- microSD hot-plug: the card-detect switch (SD_CD, **GPIO41**, 1 MΩ pull-up) is watched from the UI loop (`storage_sd_poll()`, logic in `components/storage/sd_hotplug.c`, host tests in `components/storage/test_host`). Pulling the card unmounts it and the shelf falls back to LittleFS books, as after a boot without a card, with the hint 未检测到存储卡; putting it back remounts it and reloads the shelf, and if a book was open when the card came out, reopens it at the page it was on. While mounted the card is also asked for its status every 2 s, so removal is noticed even without a working CD pin; with CD set to -1 (`menuconfig → eReader storage`), remounting is retried with backoff up to once a minute. Not checked in 传书 (the web server uses the books dir) or 息屏 (the wake remounts anyway). Log lines: `SD card gone`, `SD card inserted, mounted in N ms`, `SD mount attempt: … in N ms`.
- Battery: VBAT/2 on **GPIO1** (R17/R18), TP4056 CHRG on **GPIO2** (low = charging), USB 5 V on **GPIO38**. The reading footer and bookshelf header show the level; a low battery saves progress, shows a low-battery screen and deep sleeps (`menuconfig → eReader power → Battery monitor`; serial `bat` / `lowbat`). Set `EREADER_BAT_ADC_GPIO=-1` on boards without the divider.
- Bring-up without the panel: see [`../firmware-selftest/`](../firmware-selftest/).

## Build & flash (Ubuntu)

```bash
source ~/esp/esp-idf/export.sh   # ESP-IDF v6.1 (CI builds with espressif/idf:v6.1.1)
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM1 flash monitor
```

On the 合宙 dev board the serial port is the QinHeng CH343/CH9102 ACM device (`/dev/serial/by-id/usb-1a86_*`); main board v0.2 uses the native USB-C port (see above).

## How to test SoftAP transfer

1. Flash and open serial monitor. Note lines like:
   - `SoftAP SSID=EReader-DBG password=33355555 URL=http://192.168.7.1/`
2. On phone/laptop: join **EReader-DBG** / **33355555** (WPA2). Keep using this Wi-Fi (do not fall back to cellular).
3. Browser: open **http://192.168.7.1/**. Phones usually pop up their captive-portal window on their own (see "Captive portal" below); Windows opens the 传书 page in the browser.
4. Optional curl checks (from a host on the SoftAP):

```bash
curl http://192.168.7.1/api/info
curl http://192.168.7.1/api/books

curl http://192.168.7.1/api/fonts

# Upload a .ebk via begin/chunk/commit (see web/index.html for the CRC helpers),
# or pick a .txt / .epub on the page: it converts in the browser and uploads.
```

5. Panel (if e-ink init OK): **传书** screen in two steps: ① Wi-Fi name and password, ② page address with its QR code (no Wi-Fi join QR), status badge in the header (`等待连接` black frame, `已连接` white on black; black and white only, the fast refresh shows no yellow; a status change redraws the whole screen with the fast refresh), “此网络无法上网” tip (layout in `components/ui/ui_transfer.c`; host test `make -C firmware/components/ui/test_host` checks every line stays inside the margins, with and without font files); any key exits; 5 min idle (no keys / SoftAP / HTTP) auto-closes SoftAP.

### Captive portal (docs §6)

While 传书 runs, a DNS task (`dns_task` in `components/transfer/transfer.c`, UDP :53) answers every A query with `192.168.7.1` (AAAA and other types: no answer; logic in `components/transfer/captive.c`, host tests `make -C firmware/components/transfer/test_host`). DHCP hands out the reader as DNS. The phones' connectivity probes therefore reach the web server with a foreign `Host`:

| Probe | Before「去浏览器传书」 | After (this phone released) |
|-------|------------------------|-----------------------------|
| Apple: `captive.apple.com`, `*.apple.com`, … | 302 → `/portal` | 200 `Success` page |
| Android / Chinese ROMs: `/generate_204`, `/gen_204` on any host | 302 → `/portal` | 204 |
| Windows (`msftconnecttest.com`, `msftncsi.com`), Firefox (`detectportal.firefox.com`), any other name | 302 → `/` | same |

`/portal` says the pop-up window cannot pick files and shows the address; its button opens `/portal/done`, which releases the phone (by IPv4, until every phone has left the AP or 传书 ends). Released probes read "online", so iOS shows 完成 and keeps the Wi-Fi, and Android closes its sign-in window. Probe requests and DNS queries do not count as activity for the 5-minute auto-close. Serial: `DNS :53 answers every name …`, `captive: <host><path> -> /portal`, `captive: released a.b.c.d`, `DNS stopped after N answers`.

Quick check from a laptop on the AP: `dig @192.168.7.1 example.com` → `192.168.7.1`; `curl -i -H 'Host: captive.apple.com' http://192.168.7.1/hotspot-detect.html` → `302` to `/portal`.

### API (docs §6)

| Method | Path | Purpose |
|--------|------|---------|
| GET | `/` | 传书 page embedded in the app image (`web/index.html`, gzipped, ETag). Other paths are looked up in the `web` LittleFS partition, which is empty now |
| GET | `/portal`, `/portal/done` | Captive-portal pages (above): how to go on in the browser / release this phone |
| GET | `/api/info` | `protocol_version`, free space, storage backend |
| GET | `/api/books` | Book list: `id`, `title`, `size`, `progress` (%), `progress_offset` |
| POST | `/api/books/{id}/begin` | JSON `{size,crc32,title}`. 409 `id_exists` if `{id}.ebk` is already there (a book is never overwritten), 413 `too_large` over 16 MB, 507 `insufficient_space` |
| PUT | `/api/books/{id}/chunk?offset=N` | Body = chunk; `X-CRC32` or `?crc32=` |
| POST | `/api/books/{id}/commit` | Verify size+CRC, require `EBK1` magic, rename into place (409 `id_exists` if a book with that id appeared meanwhile) |
| GET | `/api/books/{id}/status` | Resume helper |
| DELETE | `/api/books/{id}` | Delete book (+ placeholder cache/progress files) |
| GET | `/api/books/{id}/meta` | Chapter offsets + saved progress (the page moves progress onto a replaced book) |
| POST | `/api/books/{id}/progress` | JSON `{offset}` → `{id}.progress`; 404 `not_found` when the book is not there (no orphan progress file) |
| GET | `/api/lockscreen` | `{custom, bytes, width, height}` — is a user lock image set |
| PUT | `/api/lockscreen` | Body = packed 2bpp BWRY 552×768 (exactly 105984 bytes) → `/storage/lockscreen.bin` (temp file + rename) |
| DELETE | `/api/lockscreen` | Remove it → default poster |
| GET | `/api/fonts` | `{fonts:[{px,glyphs,size,pending}], free_bytes, total_bytes}` — font files in `/storage/fonts` and free space of the `storage` partition |
| POST / PUT / POST / GET | `/api/fonts/{px}/begin`, `/chunk?offset=N`, `/commit`, `/status` | Upload `f{px}.bin` (8–64 px) like a book. Commit checks size, CRC and the `EFN1` header (`not_font` if wrong) and leaves `f{px}.new`; the UI task closes the open fonts and moves it over `f{px}.bin` (`components/storage/font_file.c`, host tests in `components/storage/test_host`). Books and progress are untouched |

`protocol_version` is **1**. Errors are `{"error": "<code>", "message": "..."}`. The page converts TXT (encoding detection, clean-up, chapters) and EPUB to `.ebk` in the browser, gives each book a random id (`<ascii part of the title>-<8 hex>`, never one already on the reader) and refuses empty books and books over 16 MB before uploading; see docs §6–8.

## EPD defaults (Kconfig)

| Signal | GPIO |
|--------|------|
| DIN/MOSI | 11 |
| CLK/SCK  | 12 |
| CS       | 10 |
| DC       | 9 |
| RST      | 8 |
| BUSY     | 13 |

Panel variant defaults to **A1** (CS-per-byte init).


## Bookshelf UI

Portrait **552×768** bookshelf:

- Header `书架` + `共 N 本` + battery; sticky **传书**; books with `%` / `未读`; inverted selection; footer `p / P`. Titles longer than 127 bytes are cut at a whole character (shelf, reading footer, `/meta`)
- A book that cannot be opened shows the reason on the shelf, e.g. 这本书是空的 for an empty body
- SoftAP starts **only** from 传书 (SSID `EReader-DBG`). Do **not** join that SoftAP from ubuntu-for-ai host Wi-Fi
- No built-in book: with no microSD card the shelf lists books uploaded to the internal `storage` partition (empty until you upload one) and shows 「未检测到存储卡，插入后自动刷新」. A `demo.ebk` (演示小说) left by older firmware is deleted at boot or when its card is inserted
- Power blank/lock shows `/storage/lockscreen.bin` (user image uploaded from the 传书 page, 「锁屏图片」) when present with the right size, else the embedded DBG poster (`assets/lockscreen_dbg.bin`, portrait 552×768 BWRY; regen via `tools/quantize_bwry.py`). The page converts in the browser with a port of the same quantizer; `tools/check_web_quantize.py` checks both match byte for byte

### Refresh policy

| Action | Path |
|--------|------|
| Bookshelf / TOC / bookmarks / jump / transfer | `epd_display_fast` (full, short R20) |
| Reading page turns (body) | `epd_display_fast` (full, short R20 P12/N24) |
| Reading-menu panel (字号/行距/清屏 changes) | `epd_display_fast` over the whole frame (differential, only changed pixels move; the old windowed partial refresh left the menu text behind) |
| Open book / chapter·bookmark·% jump | fast wash: black → white → page (`FLUSH_CLEAN_FAST`) |
| Blank (息屏 poster) | OTP `epd_display_full` (four colours); OTP fail → fast |
| Wake from the poster / first screen after a cold boot | OTP refresh at a faster PLL (bench `wakepll`), then the page with the fast LUT |

Reading draw: **white paper** (`EPD_COLOR_WHITE`=0x01) + **black glyphs** (`EPD_COLOR_BLACK`=0x00); packing codes not swapped. Selection rows stay inverted (white-on-black).

Full-frame DTM (OTP + fast): TRES / write / DRF = visible **768×552** (no 600-gate pad).

Tradeoff: page turns stay ~1 s (fast LUT). Every N page turns (reading menu 清屏, default 30, off allowed; bench `cleanevery N`) the turn is a fast black → white → page wash (~0.6 s extra) that clears the faint gray character boxes differential turns leave behind; see docs/刷新波形.md §2.4.

Progress: `{id}.progress` byte offset (uint32), then a uint32 read sequence that goes up each time a book is opened; the bookshelf lists books by it (most recent first, books with only an old 4-byte progress file next, never-read books last) and has no book limit. Older firmware reads just the offset, and old 4-byte files still load. Bookmarks: `{id}.bm` (≤16). Reading settings: `/storage/read_settings.bin`, always in internal storage so taking the card out does not change them (a copy next to the books from older firmware is moved there on first read) (font scale 1–3 or native px 32/36/40, line extra 0/8/16/24, then the wash interval in page turns, 0 = off; 2-byte files from older firmware load with the default interval 30). Progress, bookmarks and `last_book.txt` prefer SD; LittleFS fallback OK. The page caches (`{id}.pages`) also check the body CRC from the .ebk header, so a different book under the same id never reuses them. Progress, bookmarks, typography and `last_book.txt` are saved crash-safe: the new copy goes to `{name}.tmp` and is synced, then renamed over the old one (on SD/FAT, where rename cannot replace a file, the old copy is kept as `{name}.bak` for the moment in between). A power cut mid-save keeps the previous value instead of leaving an empty file; reads reject a file of the wrong length and fall back to the surviving copy.

TOC: EBK chapter table when `chapter_cnt ≥ 2`; else heuristic lines matching `第…回/章/节/卷`. It opens on the chapter being read.

### Typesetting (`components/reader/reader_layout.c`)

Pagination and drawing share `reader_layout_line()`, so pages break the same way in both. CJK breaks between characters; Latin words are not split (except after a hyphen, or when a word is wider than the line); closing punctuation never starts a line and opening quotes/brackets never end one (the character before moves down with it), and `——` / `……` stay together; one closing mark may hang past the right margin. UTF-8 is decoded up to 4 bytes (CJK Extension B+, emoji; glyphs missing from the font show as a hollow box), bad bytes show one replacement mark each, and zero-width characters, variation selectors and BOM take no space. Hard-wrapped TXT (lines cut at a fixed width) is rejoined into paragraphs only when the first 96 KB show that pattern; a book with one paragraph per line is never joined. When almost no paragraph is indented (e.g. EPUB imports), each paragraph gets a two-character indent (`reader_para_indent()`), headings excepted. Rules and tests: docs/字体.md §6, `components/reader/test_host`.

### Keys (GPIO 4/5/6/7 active-low by default)

| Screen | Left (PREV) | Home (OK) | Right (NEXT) | Power |
|--------|-------------|-----------|--------------|-------|
| Bookshelf | short↑ / long prev page | open book / 传书 | short↓ / long next page | blank |
| Reading | short prev page / long → shelf | short → reading menu / long → shelf | short/hold next page | blank |
| Reading menu (目录 / 书签 / 跳转 / 字号 / 行距 / 清屏 / 返回阅读) | short↑ / long → reading | open item; on 字号/行距/清屏 cycle value; long → shelf | short or long ↓ | blank |
| TOC / bookmarks | short↑ / long → menu | jump / add bookmark; long → shelf | short↓ / long: TOC next page; on a bookmark the first long press asks (再长按右键删除) and a second one deletes it, any other key cancels; with 16 bookmarks the add row reads 书签已满 and adds nothing | blank |
| Jump % | short −1% / long −10% | confirm jump / long → shelf | short +1% / long +10% | blank |
| Transfer | any key exits to the shelf | any | any | closes SoftAP and blanks (wakes to the shelf) |
| Blank (DBG poster) | — | — | — | wake → screen & page shown before 息屏 |

## Power: deep sleep + resume (`components/power`)

| Event | Behaviour |
|-------|-----------|
| Cold boot (USB plug / reset) | Reopens the last-read book (`last_book.txt` in the books dir) at its saved `{id}.progress` offset; bookshelf if none / missing |
| POWER (息屏) | Flush dirty progress (and close SoftAP if in 传书) → lock poster (OTP full) → snapshot screen / book id / offset / cursors to RTC slow memory → deep sleep with **only POWER** as ext1 source (internal pull-up held). Always sleeps, whatever the idle setting |
| Idle `CONFIG_EREADER_DEEP_SLEEP_IDLE_MS` (default 1 min) | Same as pressing POWER: lock poster → deep sleep, only POWER wakes |
| Wake (POWER) | Rebuild UI from RTC **without** redrawing, then replay POWER as a press, which brings back the screen and page shown before 息屏 |
| Battery low, no USB | Save progress → low-battery screen → deep sleep, only POWER wakes (once charged or on USB); see the battery note above |

The idle timeout does not run while in 传书 (SoftAP; it closes itself after 5 min idle), while a coalesced redraw is pending, or while a key is held.
Page turns keep the offset in RAM/RTC and write `{id}.progress` once before sleep / on leaving the book (docs §5 + risk table: merge writes).
Deep sleep drops the native USB serial port. `menuconfig → eReader power`:
- `Go to sleep by itself when idle` (`EREADER_IDLE_SLEEP_ENABLE`, default on) turns only the idle timeout off; POWER still sleeps.
- `Debug: never deep sleep` (`EREADER_DEBUG_NO_SLEEP`, default off) keeps the chip awake on POWER and idle too, for serial debugging; POWER then only shows the poster. Low-battery sleep is unaffected.
- Bench console `sleep 0` does the same as the debug option until the next boot.

An old local `sdkconfig` from before this option was renamed (it had `EREADER_DEEP_SLEEP_ENABLE`) picks up the new defaults by itself; set the debug option again if you relied on staying awake.

字号 labels: 小 32 / 中 36 / 大 40 (native fonts in `/storage/fonts`, see docs/字体.md); without font files 小/中/大 = built-in 16 px × 1/2/3. 行距: 紧/标准/宽/更宽. 清屏: 关/每5/10/20/30/50/100页.

```bash
cd firmware && idf.py -p /dev/ttyACM0 flash monitor
```
