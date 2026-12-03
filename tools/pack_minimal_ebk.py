#!/usr/bin/env python3
"""Minimal EBK1 packer — matches SoftAP web/index.html packMinimalEbk (M6 lab).

Usage:
  python3 tools/pack_minimal_ebk.py --title '西游记' --author '吴承恩' \\
      tools/sample_books/xiyouji.txt -o tools/sample_books/xiyouji.ebk
"""

from __future__ import annotations

import argparse
import struct
import zlib
from pathlib import Path


def pack_minimal_ebk(title: str, text: str, author: str = "") -> bytes:
    """Build EBK1 bytes: one TOC entry at text_pos=0 titled with the book title."""
    title_b = title.encode("utf-8")
    author_b = author.encode("utf-8")
    # SoftAP packer expects LF-only body; drop CR and BOM.
    body = text.replace("\r\n", "\n").replace("\r", "\n")
    if body.startswith("\ufeff"):
        body = body[1:]
    text_b = body.encode("utf-8")
    text_crc = zlib.crc32(text_b) & 0xFFFFFFFF

    # headerFixed = magic+ver+flags + title_len+title + author_len+author
    #             + chapter_cnt + toc_offset + text_offset + text_len + text_crc32
    header_fixed = 4 + 2 + 2 + 2 + len(title_b) + 2 + len(author_b) + 4 + 4 + 4 + 4 + 4
    toc_offset = header_fixed
    chap_title = title_b
    toc = struct.pack("<IH", 0, len(chap_title)) + chap_title
    text_offset = toc_offset + len(toc)

    header = (
        b"EBK1"
        + struct.pack("<HH", 1, 0)
        + struct.pack("<H", len(title_b))
        + title_b
        + struct.pack("<H", len(author_b))
        + author_b
        + struct.pack("<I", 1)
        + struct.pack("<I", toc_offset)
        + struct.pack("<I", text_offset)
        + struct.pack("<I", len(text_b))
        + struct.pack("<I", text_crc)
    )
    return header + toc + text_b


def main() -> None:
    ap = argparse.ArgumentParser(description="Pack UTF-8 TXT into minimal EBK1")
    ap.add_argument("txt", type=Path, help="UTF-8 text file (no BOM preferred)")
    ap.add_argument("-o", "--output", type=Path, required=True)
    ap.add_argument("--title", required=True)
    ap.add_argument("--author", default="")
    args = ap.parse_args()

    text = args.txt.read_text(encoding="utf-8")
    out = pack_minimal_ebk(args.title, text, args.author)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(out)
    print(f"wrote {args.output} ({len(out)} bytes)")


if __name__ == "__main__":
    main()
