#!/usr/bin/env python3
"""Add files to a LittleFS image of the `storage` partition (needs littlefs-python).

  python3 tools/lfs_put.py IN.bin OUT.bin /fonts f32.bin f36.bin f40.bin

IN.bin is the partition read off the board (esptool read-flash 0x410000 0xBF0000,
in 1 MB pieces on CH343 — long reads drop bytes); existing books and progress
are kept. Write OUT.bin back with esptool write-flash 0x410000 OUT.bin.
Geometry matches esp_littlefs defaults (4 KB blocks, 128 B read/prog).
"""
import os
import sys

import littlefs

src, dst, dstdir = sys.argv[1], sys.argv[2], sys.argv[3]
data = bytearray(open(src, "rb").read())
bs = 4096
fs = littlefs.LittleFS(block_size=bs, block_count=len(data) // bs, read_size=128,
                       prog_size=128, lookahead_size=128, cache_size=512,
                       name_max=255, attr_max=1022, disk_version=0x00020001, mount=False)
fs.context.buffer = data
fs.mount()
try:
    fs.mkdir(dstdir)
except Exception:
    pass
for a in sys.argv[4:]:
    with fs.open(dstdir + "/" + os.path.basename(a), "wb") as f:
        f.write(open(a, "rb").read())
for root, _dirs, files in fs.walk("/"):
    for f in files:
        p = root.rstrip("/") + "/" + f
        print(p, fs.stat(p).size)
print("used blocks", fs.used_block_count, "of", len(data) // bs)
fs.unmount()
open(dst, "wb").write(bytes(fs.context.buffer))
