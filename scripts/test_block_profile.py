#!/usr/bin/env python3
"""Check exploration counts and the placement of inline memory helpers."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

binary, instrumented, generator = sys.argv[1:]
with tempfile.TemporaryDirectory() as directory:
    profile = Path(directory) / "blocks.txt"
    subprocess.run([binary], env=dict(os.environ, PS2_BLOCK_PROFILE=str(profile)), check=True)
    hits = {int(pc, 16): int(n) for pc, n in map(str.split, profile.read_text().splitlines())}
    assert hits[0x100000] == 100000
    assert hits[0x100540] == hits[0x100560] == 3
    assert 0x100548 not in hits
    subprocess.run([generator, directory, "trampoline"], check=True)
    unit = (Path(directory) / "unit_0005.cpp").read_text()
    assert "block_counts" not in (Path(directory) / "table.cpp").read_text()

assert "inline_mem::" not in (Path(instrumented) / "unit_0005.cpp").read_text()
assert "block_counts" not in unit
hot, cold = unit.split("L_00100540:")[1].split("L_00100560:")
for helper in ["ld32(", "st32("]:
    assert "inline_mem::" + helper in hot
    assert helper in cold and "inline_mem::" not in cold
print("PASS: exploration counts, selective inlining and uninstrumented browser output")
