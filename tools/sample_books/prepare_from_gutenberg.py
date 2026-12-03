#!/usr/bin/env python3
"""Strip Project Gutenberg boilerplate → clean UTF-8 LF body for SoftAP / pack_minimal_ebk."""

from __future__ import annotations

import re
import sys
from pathlib import Path

START_RE = re.compile(r"\*\*\*\s*START OF (?:THIS|THE) PROJECT GUTENBERG EBOOK.*?\*\*\*", re.I)
END_RE = re.compile(r"\*\*\*\s*END OF (?:THIS|THE) PROJECT GUTENBERG EBOOK.*?\*\*\*", re.I)
PRODUCED_RE = re.compile(r"^Produced by[^\n]*\n+", re.I | re.M)


def clean_gutenberg(raw: str) -> str:
    m = START_RE.search(raw)
    body = raw[m.end() :] if m else raw
    m = END_RE.search(body)
    if m:
        body = body[: m.start()]
    body = body.replace("\r\n", "\n").replace("\r", "\n")
    if body.startswith("\ufeff"):
        body = body[1:]
    # Drop PG Language: line that sometimes sits after START (ebook 23962).
    body = re.sub(r"^Language:\s*\w+\s*\n+", "", body, count=1, flags=re.I)
    body = PRODUCED_RE.sub("", body, count=1)
    body = body.strip("\n") + "\n"
    # Collapse 3+ blank lines → 2 (SoftAP cleaner will refine further).
    body = re.sub(r"\n{3,}", "\n\n", body)
    return body


def main() -> None:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} raw.txt cleaned.txt", file=sys.stderr)
        sys.exit(2)
    src, dst = Path(sys.argv[1]), Path(sys.argv[2])
    cleaned = clean_gutenberg(src.read_text(encoding="utf-8"))
    dst.write_text(cleaned, encoding="utf-8", newline="\n")
    print(f"{src.name} → {dst} ({len(cleaned.encode('utf-8'))} bytes)")


if __name__ == "__main__":
    main()
