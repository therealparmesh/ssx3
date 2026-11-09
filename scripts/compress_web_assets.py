#!/usr/bin/env python3
"""Keep unchanged web encodings stable; rebuild missing or stale gzip files."""
import argparse
import gzip
import os
from pathlib import Path
import zlib

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('build', type=Path)
parser.add_argument('files', nargs='+')
args = parser.parse_args()
changed = 0
for name in args.files:
    if Path(name).name != name:
        parser.error('Asset names must not contain directories')
    source = args.build / name
    target = source.with_name(name + '.gz')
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
print(f'Compressed {changed}; reused {len(args.files) - changed} gzip assets')
