#!/usr/bin/env python3
"""Quantize a portrait PNG to packed 2bpp BWRY matching firmware gfx buffer.

Palette (epd_driver.h): 0 black, 1 white, 2 yellow, 3 red
Packing: 4 pixels/byte, MSB-first (same as gfx_set_pixel).
Default size: 552×768 (GFX_W × GFX_H).

Dither: linear-light serpentine Stucki; nearest-ink with √linear weighted distance.
"""

from __future__ import annotations

import argparse
import math
import struct
import sys
from pathlib import Path

from PIL import Image

LOCK_W, LOCK_H = 552, 768

# Measured / estimated panel inks (sRGB).
INK_SRGB = [
    (28, 28, 32),
    (222, 222, 212),
    (224, 186, 30),
    (168, 32, 36),
]
PREVIEW_RGB = list(INK_SRGB)

CONTRAST = 1.08
SAT = 1.25
DIST_W = (2.0, 4.0, 3.0)

_STUCKI = (
    (1, 0, 8),
    (2, 0, 4),
    (-2, 1, 2),
    (-1, 1, 4),
    (0, 1, 8),
    (1, 1, 4),
    (2, 1, 2),
    (-2, 2, 4),
    (-1, 2, 8),
    (0, 2, 4),
    (1, 2, 2),
)
_STUCKI_DIV = 50.0  # sum of BWRY_STUCKI numerators

_INK_LIN: list[tuple[float, float, float]] = []
_INK_SQRT: list[tuple[float, float, float]] = []


def _srgb_byte_to_linear(c: float) -> float:
    x = c / 255.0
    if x <= 0.04045:
        return x / 12.92
    return ((x + 0.055) / 1.055) ** 2.4


def _init_ink() -> None:
    if _INK_LIN:
        return
    for r, g, b in INK_SRGB:
        lr = _srgb_byte_to_linear(r)
        lg = _srgb_byte_to_linear(g)
        lb = _srgb_byte_to_linear(b)
        _INK_LIN.append((lr, lg, lb))
        _INK_SQRT.append((math.sqrt(lr), math.sqrt(lg), math.sqrt(lb)))


def _clamp_byte(v: float) -> float:
    return 0.0 if v < 0.0 else 255.0 if v > 255.0 else v


def _f32(x: float) -> float:
    return struct.unpack("f", struct.pack("f", float(x)))[0]


def apply_boost(r: float, g: float, b: float) -> tuple[float, float, float]:
    r = (r - 128.0) * CONTRAST + 128.0
    g = (g - 128.0) * CONTRAST + 128.0
    b = (b - 128.0) * CONTRAST + 128.0
    lum = (r + g + b) / 3.0
    r = lum + (r - lum) * SAT
    g = lum + (g - lum) * SAT
    b = lum + (b - lum) * SAT
    return _clamp_byte(r), _clamp_byte(g), _clamp_byte(b)


def nearest_ink(lr: float, lg: float, lb: float) -> int:
    _init_ink()
    sr = math.sqrt(max(0.0, lr))
    sg = math.sqrt(max(0.0, lg))
    sb = math.sqrt(max(0.0, lb))
    best_i = 0
    best_d = 1e30
    wr, wg, wb = DIST_W
    for i, (ir, ig, ib) in enumerate(_INK_SQRT):
        dr, dg, db = sr - ir, sg - ig, sb - ib
        d = wr * dr * dr + wg * dg * dg + wb * db * db
        if d < best_d:
            best_d = d
            best_i = i
    return best_i


def quantize(im: Image.Image, dither: bool = True, boost: bool = True) -> tuple[list[int], Image.Image]:
    _init_ink()
    w, h = im.size
    src = im.convert("RGB")
    px = src.load()
    err = [[0.0, 0.0, 0.0] for _ in range(w * h)]
    codes: list[int] = [0] * (w * h)
    out = Image.new("RGB", (w, h))
    out_px = out.load()

    for y in range(h):
        rtl = (y & 1) == 1
        xs = range(w - 1, -1, -1) if rtl else range(w)
        for x in xs:
            i = y * w + x
            r0, g0, b0 = px[x, y]
            if boost:
                r0, g0, b0 = apply_boost(r0, g0, b0)
            lr = _f32(_srgb_byte_to_linear(r0) + err[i][0])
            lg = _f32(_srgb_byte_to_linear(g0) + err[i][1])
            lb = _f32(_srgb_byte_to_linear(b0) + err[i][2])
            code = nearest_ink(lr, lg, lb)
            codes[i] = code
            out_px[x, y] = PREVIEW_RGB[code]
            if not dither:
                continue
            ir, ig, ib = _INK_LIN[code]
            er, eg, eb = lr - ir, lg - ig, lb - ib

            def add(dx: int, dy: int, num: int) -> None:
                nx = x + (dx if not rtl else -dx)
                ny = y + dy
                if 0 <= nx < w and 0 <= ny < h:
                    j = ny * w + nx
                    f = num / _STUCKI_DIV
                    err[j][0] = _f32(err[j][0] + _f32(er * f))
                    err[j][1] = _f32(err[j][1] + _f32(eg * f))
                    err[j][2] = _f32(err[j][2] + _f32(eb * f))

            for dx, dy, num in _STUCKI:
                add(dx, dy, num)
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
    ap.add_argument("--no-boost", action="store_true")
    ap.add_argument("--preview", type=Path, default=None, help="write RGB preview PNG")
    args = ap.parse_args()

    im = Image.open(args.src)
    if im.size != (args.width, args.height):
        im = im.resize((args.width, args.height), Image.Resampling.LANCZOS)
        print(f"resized → {args.width}x{args.height}", file=sys.stderr)

    codes, preview = quantize(im, dither=not args.no_dither, boost=not args.no_boost)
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