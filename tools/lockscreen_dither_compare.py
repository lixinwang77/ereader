#!/usr/bin/env python3
"""Before/after BWRY comparison PNGs (simulated panel inks).

  python3 tools/lockscreen_dither_compare.py photo.jpg [...] -o out/

Writes <stem>-before.png (the previous quantizer, kept below only as a reference),
<stem>-after.png (tools/quantize_bwry.py) and <stem>-compare.png (source | before | after),
all cover-fit to 552×768 like the 传书 page.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import quantize_bwry as newq  # noqa: E402

INK = newq.INK_SRGB
INK_SRGB = newq.INK_SRGB
LOCK_W, LOCK_H = newq.LOCK_W, newq.LOCK_H

# ---------------------------------------------------------------------------
# Previous quantizer (before this pipeline): rule classify + 62% Floyd–Steinberg toward
# INK_SRGB. Reference for comparisons only; the device and the 传书 page no longer use it.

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


def quantize_classic(im: Image.Image, dither: bool = True, boost: bool = False) -> tuple[list[int], Image.Image]:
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


def paint_codes(codes: list[int], w: int, h: int, table: list[tuple[int, int, int]]) -> Image.Image:
    out = Image.new("RGB", (w, h))
    px = out.load()
    for y in range(h):
        for x in range(w):
            px[x, y] = table[codes[y * w + x]]
    return out


def cover_fit_portrait(im: Image.Image) -> Image.Image:
    """Centre crop + scale to LOCK_W×LOCK_H (same geometry as web coverFit)."""
    iw, ih = im.size
    scale = max(LOCK_W / iw, LOCK_H / ih)
    sw, sh = LOCK_W / scale, LOCK_H / scale
    sx = (iw - sw) / 2
    sy = (ih - sh) / 2
    cropped = im.crop((int(sx), int(sy), int(sx + sw), int(sy + sh)))
    return cropped.resize((LOCK_W, LOCK_H), Image.Resampling.LANCZOS)


def side_by_side(*panels: Image.Image) -> Image.Image:
    gap = 8
    width = sum(p.width for p in panels) + gap * (len(panels) - 1)
    out = Image.new("RGB", (width, max(p.height for p in panels)), (32, 32, 36))
    x = 0
    for p in panels:
        out.paste(p, (x, 0))
        x += p.width + gap
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("images", nargs="+", type=Path)
    ap.add_argument("-o", "--out-dir", type=Path, required=True)
    args = ap.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for src in args.images:
        im = cover_fit_portrait(Image.open(src).convert("RGB"))
        stem = src.stem
        old_codes, _ = quantize_classic(im)
        new_codes, _ = newq.quantize(im)
        before = paint_codes(old_codes, LOCK_W, LOCK_H, INK)
        after = paint_codes(new_codes, LOCK_W, LOCK_H, INK)
        before.save(args.out_dir / f"{stem}-before.png")
        after.save(args.out_dir / f"{stem}-after.png")
        side_by_side(im, before, after).save(args.out_dir / f"{stem}-compare.png")
        print(stem, "done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())