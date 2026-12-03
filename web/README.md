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
| **M7** | Full TXT encoding detect / clean / chapter split → `.ebk`; multi-file; progress UX polish |

Keep `firmware/components/transfer/www/index.html` in sync with `web/index.html` until a proper LittleFS image build step lands.
