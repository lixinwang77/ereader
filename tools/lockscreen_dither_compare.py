#!/usr/bin/env python3
"""Before/after BWRY comparison PNGs (simulated panel inks).

  python3 tools/lockscreen_dither_compare.py photo.jpg [...] -o out/

Writes <stem>-before.png (classic quantizer), <stem>-after.png (clean quantizer) and
<stem>-compare.png (source | classic | clean), all cover-fit to 552×768 like the 传书 page.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import quantize_bwry as newq  # noqa: E402

INK = newq.INK_SRGB
LOCK_W, LOCK_H = newq.LOCK_W, newq.LOCK_H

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
        old_codes, _ = newq.quantize(im, dither=True, mode="classic")
        new_codes, _ = newq.quantize(im, dither=True, mode="clean")
        before = paint_codes(old_codes, LOCK_W, LOCK_H, INK)
        after = paint_codes(new_codes, LOCK_W, LOCK_H, INK)
        before.save(args.out_dir / f"{stem}-before.png")
        after.save(args.out_dir / f"{stem}-after.png")
        side_by_side(im, before, after).save(args.out_dir / f"{stem}-compare.png")
        print(stem, "done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())