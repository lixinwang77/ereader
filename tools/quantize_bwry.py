#!/usr/bin/env python3
"""Quantize a portrait PNG to packed 2bpp BWRY matching firmware gfx buffer.

Palette (epd_driver.h): 0 black, 1 white, 2 yellow, 3 red
Packing: 4 pixels/byte, MSB-first (same as gfx_set_pixel).
Default size: 552×768 (GFX_W × GFX_H).

Dither: Floyd–Steinberg in sRGB with classify-style ink pick; errors target INK_SRGB at ERROR_STRENGTH.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from PIL import Image

LOCK_W, LOCK_H = 552, 768

INK_SRGB = [
    (28, 28, 32),
    (222, 222, 212),
    (224, 186, 30),
    (168, 32, 36),
]
PREVIEW_RGB = list(INK_SRGB)

CONTRAST = 1.02
SAT = 1.08
DIST_W = (1.0, 1.0, 1.0)
# Legacy classify anchors (match first shipped web quantizer); diffusion targets are INK_SRGB.
_CLASSIFY_ANCHOR = [(8, 9, 14), (240, 236, 226), (222, 182, 96), (176, 40, 36)]

_FS = ((1, 0, 7), (-1, 1, 3), (0, 1, 5), (1, 1, 1))
_KERNEL_DIV = 16.0
# Diffuse only part of each step's error — less speckle, keeps mixed 4-ink tones.
ERROR_STRENGTH = 0.62
# Anchor shadows to panel black; avoid FS lifting true blacks into gray/yellow speckle.
BLACK_ANCHOR_MAX = 50.0
BLACK_SUM_MAX = 72.0
BLACK_DIFFUSE_MAX = 55.0


def _clamp_byte(v: float) -> float:
    return 0.0 if v < 0.0 else 255.0 if v > 255.0 else v


def apply_boost(r: float, g: float, b: float) -> tuple[float, float, float]:
    r = (r - 128.0) * CONTRAST + 128.0
    g = (g - 128.0) * CONTRAST + 128.0
    b = (b - 128.0) * CONTRAST + 128.0
    lum = (r + g + b) / 3.0
    r = lum + (r - lum) * SAT
    g = lum + (g - lum) * SAT
    b = lum + (b - lum) * SAT
    return _clamp_byte(r), _clamp_byte(g), _clamp_byte(b)


def nearest_ink_srgb(r: float, g: float, b: float) -> int:
    best_i = 0
    best_d = 1e30
    wr, wg, wb = DIST_W
    for i, (ir, ig, ib) in enumerate(INK_SRGB):
        dr, dg, db = r - ir, g - ig, b - ib
        d = wr * dr * dr + wg * dg * dg + wb * db * db
        if d < best_d:
            best_d = d
            best_i = i
    return best_i


def classify_ink(r: float, g: float, b: float) -> int:
    if r + g + b < 90:
        return 0
    if r > 120 and r > g + 50 and r > b + 50 and g < 110:
        return 3
    if r > 90 and g > 70 and (g + 30) > b and r + g > 2.2 * b:
        return 2
    if r > 160 and g > 160:
        return 1
    if max(r, g, b) < 140:
        return 0
    best_i = 0
    best_d = 1e18
    for i, (pr, pg, pb) in enumerate(_CLASSIFY_ANCHOR):
        dr, dg, db = r - pr, g - pg, b - pb
        d = dr * dr + dg * dg + db * db
        if d < best_d:
            best_d = d
            best_i = i
    return best_i


def pick_ink(r: float, g: float, b: float) -> int:
    if max(r, g, b) <= BLACK_ANCHOR_MAX or (r + g + b) <= BLACK_SUM_MAX:
        return 0
    return classify_ink(r, g, b)


def quantize(im: Image.Image, dither: bool = True, boost: bool = False) -> tuple[list[int], Image.Image]:
    w, h = im.size
    src = im.convert("RGB")
    px = src.load()
    err = [[0.0, 0.0, 0.0] for _ in range(w * h)]
    codes: list[int] = [0] * (w * h)
    out = Image.new("RGB", (w, h))
    out_px = out.load()

    for y in range(h):
        for x in range(w):
            i = y * w + x
            r0, g0, b0 = px[x, y]
            if boost:
                r0, g0, b0 = apply_boost(r0, g0, b0)
            r = r0 + err[i][0]
            g = g0 + err[i][1]
            b = b0 + err[i][2]
            code = pick_ink(r, g, b)
            codes[i] = code
            ir, ig, ib = INK_SRGB[code]
            out_px[x, y] = (ir, ig, ib)
            if not dither:
                continue
            if code == 0 and max(r, g, b) <= BLACK_DIFFUSE_MAX:
                continue
            er = (r - ir) * ERROR_STRENGTH
            eg = (g - ig) * ERROR_STRENGTH
            eb = (b - ib) * ERROR_STRENGTH

            def add(nx: int, ny: int, fr: float) -> None:
                if 0 <= nx < w and 0 <= ny < h:
                    j = ny * w + nx
                    err[j][0] += er * fr
                    err[j][1] += eg * fr
                    err[j][2] += eb * fr

            add(x + 1, y, 7 / _KERNEL_DIV)
            add(x - 1, y + 1, 3 / _KERNEL_DIV)
            add(x, y + 1, 5 / _KERNEL_DIV)
            add(x + 1, y + 1, 1 / _KERNEL_DIV)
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
    ap.add_argument("--width", type=int, default=LOCK_W)
    ap.add_argument("--height", type=int, default=LOCK_H)
    ap.add_argument("--no-dither", action="store_true")
    ap.add_argument("--boost", action="store_true", help="mild contrast/saturation before quantize")
    ap.add_argument("--preview", type=Path, default=None, help="write RGB preview PNG")
    args = ap.parse_args()

    im = Image.open(args.src)
    if im.size != (args.width, args.height):
        im = im.resize((args.width, args.height), Image.Resampling.LANCZOS)
        print(f"resized → {args.width}x{args.height}", file=sys.stderr)

    codes, preview = quantize(im, dither=not args.no_dither, boost=args.boost)
    blob = pack_2bpp(codes, args.width, args.height)
    args.dst.parent.mkdir(parents=True, exist_ok=True)
    args.dst.write_bytes(blob)
    print(f"wrote {args.dst} ({len(blob)} bytes)")

    if args.preview:
        args.preview.parent.mkdir(parents=True, exist_ok=True)
        preview.save(args.preview)
        print(f"preview {args.preview}")

    expected = (args.width // 4) * args.height
    if len(blob) != expected:
        print(f"ERROR size {len(blob)} != {expected}", file=sys.stderr)
        return 1
    hist = [0, 0, 0, 0]
    for c in codes:
        hist[c] += 1
    names = ("black", "white", "yellow", "red")
    for n, v in zip(names, hist):
        print(f"  {n}: {v} ({100.0 * v / len(codes):.1f}%)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())