#!/usr/bin/env python3
"""Generate native-size 1bpp reading fonts as binary files for LittleFS.

The built-in 16 px font (gen_font.py) lives in the app image; scaling it ×2
for the reading body gives jagged strokes. These files hold the same charset
(plus common Traditional characters) rendered natively at larger sizes, and
the firmware reads glyphs from /storage/fonts/fNN.bin on demand.

Usage:
  python3 tools/gen_font_bin.py FONT.ttc[:INDEX] OUT_DIR [PX ...]
  e.g. tools/gen_font_bin.py NotoSansCJK-Regular.ttc:2 out 32 36 40

File layout (little-endian), see firmware/components/font/font.c:
  0   char[4]  magic "EFN1"
  4   u16      px          (cell is px × px)
  6   u16      row_bytes   ((px + 7) / 8)
  8   u32      count
  12  u32      reserved (0)
  16  u32[count]           codepoints, ascending
  ..  u8[count][row_bytes * px]  glyph bitmaps, MSB = leftmost pixel

Glyphs sit on a shared baseline (ideographic em box: 0.88 em above the
baseline), so punctuation like ，。 sits low as in print. ASCII is centred in
a cell of px * 5 / 8, the advance the firmware uses for cp < 0x80.
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_font  # noqa: E402  (charset helpers)

# Ink threshold on the anti-aliased render (0–255). A bit below 50 % keeps
# thin strokes from breaking up at 1 bpp.
THRESHOLD = 100


def big5_level1_codepoints() -> list[int]:
    """Big5 frequently-used hanzi (0xA440–0xC67E): common Traditional set."""
    out: list[int] = []
    for hi in range(0xA4, 0xC7):
        for lo in list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF)):
            try:
                ch = bytes([hi, lo]).decode("big5")
            except Exception:
                continue
            if len(ch) == 1:
                out.append(ord(ch))
    return out


def charset() -> list[int]:
    cps: set[int] = set(range(0x20, 0x7F))
    cps.update(ord(c) for c in gen_font.PUNCTUATION)
    for s in gen_font.UI_STRINGS:
        cps.update(ord(ch) for ch in s)
    cps.update(gen_font.gb2312_codepoints())
    cps.update(big5_level1_codepoints())
    cps.update(gen_font.sample_book_codepoints())
    return sorted(cps)


def render(font: ImageFont.FreeTypeFont, px: int, cp: int) -> bytes | None:
    ch = chr(cp)
    row_bytes = (px + 7) // 8
    img = Image.new("L", (px, px), 0)
    draw = ImageDraw.Draw(img)
    cell_w = px * 5 // 8 if cp < 0x80 else px
    adv = font.getlength(ch)
    x = (cell_w - adv) / 2.0
    baseline = round(px * 0.88)
    draw.text((x, baseline), ch, font=font, fill=255, anchor="ls")
    bits = bytearray(row_bytes * px)
    data = img.tobytes()
    for row in range(px):
        for col in range(px):
            if data[row * px + col] >= THRESHOLD:
                bits[row * row_bytes + (col >> 3)] |= 0x80 >> (col & 7)
    if cp not in (0x20, 0x3000) and not any(bits):
        return None
    return bytes(bits)


def main() -> None:
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    spec, out_dir = sys.argv[1], Path(sys.argv[2])
    sizes = [int(a) for a in sys.argv[3:]] or [32, 36, 40]
    path, _, idx = spec.partition(":")
    index = int(idx) if idx else 0
    cps = charset()
    out_dir.mkdir(parents=True, exist_ok=True)
    for px in sizes:
        font = ImageFont.truetype(path, px, index=index)
        glyphs = []
        missing = 0
        notdef = render(font, px, 0x10FFFD)  # not in any font: .notdef box
        for cp in cps:
            bm = render(font, px, cp)
            if bm is None or (bm == notdef and cp != 0x10FFFD):
                missing += 1
                continue
            glyphs.append((cp, bm))
        row_bytes = (px + 7) // 8
        out = out_dir / f"f{px}.bin"
        with out.open("wb") as f:
            f.write(b"EFN1")
            f.write(struct.pack("<HHII", px, row_bytes, len(glyphs), 0))
            for cp, _ in glyphs:
                f.write(struct.pack("<I", cp))
            for _, bm in glyphs:
                f.write(bm)
        print(f"{out}: {font.getname()} px={px} glyphs={len(glyphs)} "
              f"empty={missing} bytes={out.stat().st_size}")


if __name__ == "__main__":
    main()
