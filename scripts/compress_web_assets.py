#!/usr/bin/env python3
"""Keep unchanged web encodings stable; rebuild missing or stale gzip files."""

import argparse
import gzip
import os
import zlib
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("build", type=Path)
parser.add_argument("files", nargs="+")
parser.add_argument("--brotli", action="store_true", help="Also prepare Brotli variants for hosted delivery")
args = parser.parse_args()
if args.brotli:
    try:
        import brotli
    except ImportError:
        parser.error("--brotli requires the Python brotli module")
changed = 0
brotli_changed = 0
for name in args.files:
    if Path(name).name != name:
        parser.error("Asset names must not contain directories")
    source = args.build / name
    target = source.with_name(name + ".gz")
    payload = source.read_bytes()
    try:
        current = gzip.decompress(target.read_bytes())
    except (OSError, EOFError, zlib.error):
        current = None
    if current != payload:
        target.write_bytes(gzip.compress(payload, compresslevel=9, mtime=0))
        changed += 1
    # The local server checks freshness by mtime; encoded identity is unchanged.
    os.utime(target, None)
    if args.brotli:
        encoded = source.with_name(name + ".br")
        try:
            current = brotli.decompress(encoded.read_bytes())
        except (OSError, brotli.error):
            current = None
        if current != payload:
            encoded.write_bytes(brotli.compress(payload, quality=11, lgwin=22))
            brotli_changed += 1
print(f"Compressed {changed}; reused {len(args.files) - changed} gzip assets")
if args.brotli:
    print(f"Compressed {brotli_changed}; reused {len(args.files) - brotli_changed} Brotli assets")
