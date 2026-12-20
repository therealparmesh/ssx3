#!/usr/bin/env python3
"""Round-trip the native code-write fixture through both vector recorders."""

import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def check(fixture, compiler, root):
    vu0, vu1, output = root / "vu0", root / "vu1", root / "generated"
    env = dict(os.environ, PS2_VU0_RECORD=str(vu0), PS2_VU_RECORD=str(vu1))
    subprocess.run([fixture], env=env, check=True, timeout=30)
    programs = sorted(vu0.glob("*.bin"))
    assert programs and all(p.stat().st_size == 4096 for p in programs)
    assert {p.stem.split("_")[1] for p in vu1.glob("*.bin")} == {"0000", "3FF0"}
    assert all(p.stat().st_size == 16384 for p in vu1.glob("*.bin"))
    # The first flags test adds a consumer outside the reachable program.
    # Keep the original image even when a later call has the same key.
    assert any(p.read_bytes()[32:36] == bytes.fromhex("3c030080") for p in programs)
    command = [compiler, vu1, output, "--vu0-straightline", vu0]
    subprocess.run(command, check=True)
    generated = {p.name: p.read_bytes() for p in output.glob("*.cpp")}
    assert b"vu0_code_matches" in generated["vu0_table.cpp"]
    assert "vu1_000.cpp" in generated
    for directory in [vu0, vu1]:
        image = next(directory.glob("*.bin"))
        data = image.read_bytes()
        (directory / (image.stem.swapcase() + ".bin")).write_bytes(data)
        (directory / ("0" + image.name)).write_bytes(data[:-1])
    subprocess.run(command, check=True)
    assert {p.name: p.read_bytes() for p in output.glob("*.cpp")} == generated


def check_uploads(compiler, root):
    # Two independent, E-terminated programs. The second spans two uploads.
    programs, source, out = root / "empty", root / "uploads", root / "inline"
    programs.mkdir()
    pair = struct.pack("<II", 0x8000033C, 0x2FF)
    end = struct.pack("<II", 0x8000033C, 0x400002FF)
    code = pair * 126 + end + pair + pair * 142 + end + pair
    block = struct.pack("<II", 0, 0x4A000000) + code[:2048]
    tail = struct.pack("<II", 0, 0x4A100100) + code[2048:]
    image = block + tail
    command = [compiler, programs, out, "--vu1-uploads", source, "--vu0-straightline", root / "vu0"]

    def generate(data):
        source.write_bytes(data)
        subprocess.run(command, check=True, timeout=30)
        assert (out / "vu0_table.cpp").is_file()
        return (out / "vu1_table.cpp").read_text()

    table = generate(b"padding!" + image)
    assert table.count("void vu1_") == 2
    assert generate(image + image) == table
    # Never compile a prefix if its trailing program is open, nor spill into
    # zero-filled micro memory when a packet is truncated or its address skips.
    gap = block + tail[:4] + b"\x01" + tail[5:]
    irq = block + tail[:7] + b"\xca" + tail[8:]
    wrap = b"".join(struct.pack("<II", 0, 0x4A000000 | i * 256) + block[8:] for i in range(8))
    wrap += struct.pack("<II", 0, 0x4A100800) + tail[8:]
    for data in (block, image[:-1], image[:-16] + pair * 2, gap, irq, wrap, b"!" + image):
        assert "void vu1_" not in generate(data)
        assert not (out / "vu1_000.cpp").exists()
    assert generate(image) == table

    # A recorded entry can cover just the start of an upload. Its IADDIU
    # is data, so it must not create a speculative third function.
    known = next((root / "vu1").glob("*_0000.bin"))
    (programs / known.name).write_bytes(known.read_bytes())
    mixed = image[:8] + known.read_bytes()[:16] + pair * 126 + image[8 + 128 * 8 :]
    assert generate(b"").count("void vu1_") == 1
    assert generate(mixed).count("void vu1_") == 2
    assert generate(image).count("void vu1_") == 3
    (programs / known.name).unlink()
    assert generate(image) == table
    source.unlink()
    missing = subprocess.run(command, capture_output=True, timeout=30)
    assert missing.returncode != 0 and b"cannot read VU1 uploads" in missing.stderr
    assert (out / "vu1_table.cpp").read_text() == table


with tempfile.TemporaryDirectory() as directory:
    check(*sys.argv[1:], Path(directory))
    check_uploads(sys.argv[2], Path(directory))
print("PASS: native VU0 and VU1 discovery round trip with intact code images")
