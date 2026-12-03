#!/usr/bin/env python3
"""Quantize a portrait PNG to packed 2bpp BWRY matching firmware gfx buffer.

Palette (epd_driver.h):
  0 black, 1 white, 2 yellow, 3 red

Packing: 4 pixels/byte, MSB-first (same as gfx_set_pixel).
Default size: 552×768 (GFX_W × GFX_H).

Example:
  python3 tools/quantize_bwry.py tools/lockscreen-dbg.png \\
      firmware/components/ui/assets/lockscreen_dbg.bin \\
      --preview /tmp/lockscreen-bwry.png
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from PIL import Image

# Target RGB for preview + distance (sampled from lockscreen-dbg.png).
# Codes match epd_driver.h: black=0 white=1 yellow=2 red=3.
PALETTE = [
    (8, 9, 14),  # black (navy poster bg)
    (240, 236, 226),  # white / cream
    (222, 182, 96),  # yellow / gold
    (176, 40, 36),  # red
]
CODE = [0, 1, 2, 3]
PREVIEW_RGB = [
    (0, 0, 0),
    (255, 255, 255),
    (220, 175, 40),
    (200, 45, 45),
]


def classify(r: float, g: float, b: float) -> int:
    """Map RGB → BWRY with rules that keep gold as yellow (not red)."""
    # Dark poster background → black
    if r + g + b < 90:
        return 0
    # Red accent (high R, low G/B)
    if r > 120 and r > g + 50 and r > b + 50 and g < 110:
        return 3
    # Gold / yellow (warm, G stays up with R, B lower)
    if r > 90 and g > 70 and (g + 30) > b and r + g > 2.2 * b:
        return 2
    # Light text → white
    if r > 160 and g > 160:
        return 1
    # Mid greys on dark poster → black (cleaner than speckled white)
    if max(r, g, b) < 140:
        return 0
    # Fallback: nearest palette entry
    best_i = 0
    best_d = 1e18
    for i, (pr, pg, pb) in enumerate(PALETTE):
        dr, dg, db = r - pr, g - pg, b - pb
        d = dr * dr + dg * dg + db * db
        if d < best_d:
            best_d = d
            best_i = i
    return CODE[best_i]


def nearest(r: float, g: float, b: float) -> tuple[int, tuple[int, int, int]]:
    code = classify(r, g, b)
    return code, PREVIEW_RGB[code]


def quantize(im: Image.Image, dither: bool) -> tuple[list[int], Image.Image]:
    w, h = im.size
    src = im.convert("RGB")
    px = src.load()
    # error buffers (float RGB)
    err = [[0.0, 0.0, 0.0] for _ in range(w * h)]
    codes: list[int] = [0] * (w * h)
    out = Image.new("RGB", (w, h))
    out_px = out.load()

    for y in range(h):
        for x in range(w):
            i = y * w + x
            r0, g0, b0 = px[x, y]
            r = r0 + err[i][0]
            g = g0 + err[i][1]
            b = b0 + err[i][2]
            code, (pr, pg, pb) = nearest(r, g, b)
            codes[i] = code
            out_px[x, y] = (pr, pg, pb)
            if not dither:
                continue
            er, eg, eb = r - pr, g - pg, b - pb

            def add(nx: int, ny: int, fr: float) -> None:
                if 0 <= nx < w and 0 <= ny < h:
                    j = ny * w + nx
                    err[j][0] += er * fr
                    err[j][1] += eg * fr
                    err[j][2] += eb * fr

            # Floyd–Steinberg
            add(x + 1, y, 7 / 16)
            add(x - 1, y + 1, 3 / 16)
            add(x, y + 1, 5 / 16)
            add(x + 1, y + 1, 1 / 16)
    return codes, out


def pack_2bpp(codes: list[int], w: int, h: int) -> bytes:
    if w % 4 != 0:
        raise ValueError(f"width {w} must be multiple of 4")
    row_bytes = w // 4
    out = bytearray(row_bytes * h)
    for y in range(h):
        for bx in range(row_bytes):
            i = y * w + bx * 4
            b = (
                ((codes[i] & 3) << 6)
                | ((codes[i + 1] & 3) << 4)
                | ((codes[i + 2] & 3) << 2)
                | (codes[i + 3] & 3)
            )
            out[y * row_bytes + bx] = b
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("src", type=Path, help="source PNG/JPEG")
    ap.add_argument("dst", type=Path, help="output .bin (packed 2bpp)")
    ap.add_argument("--width", type=int, default=552)
    ap.add_argument("--height", type=int, default=768)
    ap.add_argument("--no-dither", action="store_true")
    ap.add_argument("--preview", type=Path, default=None, help="write RGB preview PNG")
    args = ap.parse_args()

    im = Image.open(args.src)
    if im.size != (args.width, args.height):
        im = im.resize((args.width, args.height), Image.Resampling.LANCZOS)
        print(f"resized → {args.width}x{args.height}", file=sys.stderr)

    codes, preview = quantize(im, dither=not args.no_dither)
    blob = pack_2bpp(codes, args.width, args.height)
    args.dst.parent.mkdir(parents=True, exist_ok=True)
    args.dst.write_bytes(blob)
    print(f"wrote {args.dst} ({len(blob)} bytes)")

    if args.preview:
        args.preview.parent.mkdir(parents=True, exist_ok=True)
        preview.save(args.preview)
        print(f"preview {args.preview}")

    # sanity: header magic optional — just size check
    expected = (args.width // 4) * args.height
    if len(blob) != expected:
        print(f"ERROR size {len(blob)} != {expected}", file=sys.stderr)
        return 1
    # colour histogram
    hist = [0, 0, 0, 0]
    for c in codes:
        hist[c] += 1
    names = ("black", "white", "yellow", "red")
    for n, v in zip(names, hist):
        print(f"  {n}: {v} ({100.0 * v / len(codes):.1f}%)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
