#!/usr/bin/env python3
"""gzip SRC to DST, byte-for-byte reproducible (no mtime, no file name in the header).

Used by firmware/components/transfer/CMakeLists.txt to embed web/index.html as
index.html.gz, so the build needs only Python, not a gzip binary.

  python3 tools/gzip_file.py web/index.html build/index.html.gz
"""

import gzip
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    src, dst = Path(sys.argv[1]), Path(sys.argv[2])
    data = src.read_bytes()
    out = gzip.compress(data, compresslevel=9, mtime=0)
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".tmp")
    tmp.write_bytes(out)
    tmp.replace(dst)
    print(f"{src.name}: {len(data)} -> {len(out)} bytes gzip")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
