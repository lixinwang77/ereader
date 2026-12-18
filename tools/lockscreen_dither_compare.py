#!/usr/bin/env python3
"""Before/after BWRY comparison PNGs (simulated panel inks)."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import quantize_bwry as newq  # noqa: E402

INK = newq.INK_SRGB
LOCK_W, LOCK_H = newq.LOCK_W, newq.LOCK_H

# Legacy pipeline (old PR): rule classify + Floyd–Steinberg in sRGB on old preview RGB.
OLD_PALETTE = [(8, 9, 14), (240, 236, 226), (222, 182, 96), (176, 40, 36)]
OLD_PREVIEW = [(0, 0, 0), (255, 255, 255), (220, 175, 40), (200, 45, 45)]


def old_classify(r: float, g: float, b: float) -> int:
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
    for i, (pr, pg, pb) in enumerate(OLD_PALETTE):
        d = (r - pr) ** 2 + (g - pg) ** 2 + (b - pb) ** 2
        if d < best_d:
            best_d = d
            best_i = i
    return best_i


def quantize_old(im: Image.Image) -> list[int]:
    w, h = im.size
    px = im.convert("RGB").load()
    err = [[0.0, 0.0, 0.0] for _ in range(w * h)]
    codes = [0] * (w * h)
    for y in range(h):
        for x in range(w):
            i = y * w + x
            r = px[x, y][0] + err[i][0]
            g = px[x, y][1] + err[i][1]
            b = px[x, y][2] + err[i][2]
            code = old_classify(r, g, b)
            codes[i] = code
            pr, pg, pb = OLD_PREVIEW[code]
            er, eg, eb = r - pr, g - pg, b - pb

            def add(nx: int, ny: int, fr: float) -> None:
                if 0 <= nx < w and 0 <= ny < h:
                    j = ny * w + nx
                    err[j][0] += er * fr
                    err[j][1] += eg * fr
                    err[j][2] += eb * fr

            add(x + 1, y, 7 / 16)
            add(x - 1, y + 1, 3 / 16)
            add(x, y + 1, 5 / 16)
            add(x + 1, y + 1, 1 / 16)
    return codes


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


def side_by_side(left: Image.Image, right: Image.Image) -> Image.Image:
    gap = 8
    out = Image.new("RGB", (left.width + gap + right.width, max(left.height, right.height)), (32, 32, 36))
    out.paste(left, (0, 0))
    out.paste(right, (left.width + gap, 0))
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
        old_codes = quantize_old(im)
        new_codes, _ = newq.quantize(im, dither=True, boost=False)
        before = paint_codes(old_codes, LOCK_W, LOCK_H, INK)
        after = paint_codes(new_codes, LOCK_W, LOCK_H, INK)
        before.save(args.out_dir / f"{stem}-before.png")
        after.save(args.out_dir / f"{stem}-after.png")
        side_by_side(before, after).save(args.out_dir / f"{stem}-compare.png")
        print(stem, "done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())