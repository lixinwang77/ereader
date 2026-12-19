# web — SoftAP 传书页

Canonical source for the device-hosted transfer UI (docs §8).

- **Served at:** `http://192.168.7.1/` over device SoftAP (`EReader-DBG` / `33355555`)
- **Deploy:** the firmware build gzips this file (`tools/gzip_file.py`) and embeds it; the device serves it with `Content-Encoding: gzip` (~73 KB → ~20 KB) and an ETag, so a reload costs a 304
- **No Flutter / native app**
- **Offline only:** no CDN

## Status

| Milestone | Scope |
|-----------|--------|
| **M6 (this tree)** | Page + JS client for `/api/info`, `/api/books`, begin/chunk/commit/status/delete; temporary minimal TXT→EBK1 packer for lab uploads |
| **Lock screen** | 「锁屏图片」 card: pick image → cover-crop 552×768 → BWRY dither (port of `tools/quantize_bwry.py`, checked by `tools/check_web_quantize.py`; one mode: gamut-mapped, lightness-matched ink mix + serpentine FS, green shown as dark yellow and blue as dark) → `PUT /api/lockscreen`; 恢复默认海报 → `DELETE /api/lockscreen` |
| **M7** | Full TXT encoding detect / clean / chapter split → `.ebk`; multi-file; progress UX polish |
| **EPUB** | `.epub` → same `.ebk` as TXT, all in the page: ZIP read with the browser's `DecompressionStream("deflate-raw")` (iOS/Safari 16.4+, Chrome 103+, Firefox 113+; older browsers get a clear message), OPF spine + EPUB 3 nav / EPUB 2 NCX for chapters (falls back to per-file headings, then the TXT chapter regex), XHTML → paragraphs (footnotes moved after their page, ruby / page numbers / images dropped), GBK / UTF-16 content, DRM refused with a message. Checked by `tools/make_test_epubs.py` + `tools/test_epub_import.mjs` |

This is the only copy: edit it here and rebuild the firmware (`idf.py build`) to ship it. CI (`.github/workflows/ci.yml`) builds the firmware and runs `tools/check_web_quantize.py`, `tools/test_lock_preview_scroll.mjs` and `tools/test_epub_import.mjs` against it.
