#!/usr/bin/env python3
"""Check that the web page's BWRY quantizer (web/index.html, BWRY-BEGIN..END) matches
tools/quantize_bwry.py byte for byte. Needs node and Pillow.

  python3 tools/check_web_quantize.py IMAGE [IMAGE ...] [--mode clean|classic|all] [--no-dither] [--boost]

Each image is resized to 552×768 with Pillow first, so both sides see identical pixels
(the page's canvas crop/scale is not under test here).
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import quantize_bwry  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
W, H = 552, 768

NODE_MAIN = """
const fs = require("fs");
const [src, dst, dither, boost, mode] = process.argv.slice(2);
const rgb = fs.readFileSync(src);
const rgba = new Uint8Array(W * H * 4);
for (let i = 0; i < W * H; i++) {
  rgba[i * 4] = rgb[i * 3]; rgba[i * 4 + 1] = rgb[i * 3 + 1]; rgba[i * 4 + 2] = rgb[i * 3 + 2];
  rgba[i * 4 + 3] = 255;
}
const codes = bwryQuantize(rgba, W, H, dither === "1", boost === "1", mode);
fs.writeFileSync(dst, bwryPack(codes, W, H));
"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("images", nargs="+", type=Path)
    ap.add_argument("--no-dither", action="store_true")
    ap.add_argument("--boost", action="store_true", help="classic mode only")
    ap.add_argument("--mode", choices=(*quantize_bwry.MODES, "all"), default="all")
    args = ap.parse_args()

    html = (ROOT / "web" / "index.html").read_text(encoding="utf-8")
    m = re.search(r"/\* BWRY-BEGIN.*?\*/(.*?)/\* BWRY-END \*/", html, re.S)
    if not m:
        print("BWRY-BEGIN/END block not found in web/index.html", file=sys.stderr)
        return 2
    js = m.group(1).replace("const LOCK_W = 552;", "").replace("const LOCK_H = 768;", "")
    js = f"const W = {W}, H = {H}, LOCK_W = W, LOCK_H = H;\n" + js + NODE_MAIN

    dither = not args.no_dither
    boost = args.boost
    modes = quantize_bwry.MODES if args.mode == "all" else (args.mode,)
    failed = 0
    with tempfile.TemporaryDirectory() as td:
        script = Path(td) / "q.js"
        script.write_text(js, encoding="utf-8")
        for path in args.images:
            im = Image.open(path).convert("RGB")
            if im.size != (W, H):
                im = im.resize((W, H), Image.Resampling.LANCZOS)
            raw = Path(td) / "in.rgb"
            out = Path(td) / "out.bin"
            raw.write_bytes(im.tobytes())
            for mode in modes:
                codes, _ = quantize_bwry.quantize(im, dither=dither, boost=boost, mode=mode)
                want = quantize_bwry.pack_2bpp(codes, W, H)
                subprocess.run(
                    ["node", str(script), str(raw), str(out),
                     "1" if dither else "0", "1" if boost else "0", mode],
                    check=True,
                )
                got = out.read_bytes()
                diff = sum(1 for a, b in zip(got, want) if a != b) + abs(len(got) - len(want))
                print(f"{path} [{mode}]: {'OK' if diff == 0 else f'{diff} bytes differ'} ({len(got)} bytes)")
                failed += diff != 0
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
