# web — SoftAP 传书页

Canonical source for the device-hosted transfer UI (docs §8).

- **Served at:** `http://192.168.7.1/` over device SoftAP (`EReader-DBG` / `33355555`)
- **Deploy:** copied/seeded into LittleFS partition `web` (V1 also embeds `index.html` in firmware as seed)
- **No Flutter / native app**
- **Offline only:** no CDN

## Status

| Milestone | Scope |
|-----------|--------|
| **M6 (this tree)** | Page + JS client for `/api/info`, `/api/books`, begin/chunk/commit/status/delete; temporary minimal TXT→EBK1 packer for lab uploads |
| **Lock screen** | 「锁屏图片」 card: pick image → cover-crop 552×768 → BWRY dither (port of `tools/quantize_bwry.py`, checked by `tools/check_web_quantize.py`; 转换方式 清晰 = gamut-mapped, lightness-matched ink mix + serpentine FS (default), 细腻 = exact gamut colour with full error, 旧版 = previous quantizer, 不抖动 = flat) → `PUT /api/lockscreen`; 恢复默认海报 → `DELETE /api/lockscreen` |
| **M7** | Full TXT encoding detect / clean / chapter split → `.ebk`; multi-file; progress UX polish |

Keep `firmware/components/transfer/www/index.html` in sync with `web/index.html` until a proper LittleFS image build step lands.
