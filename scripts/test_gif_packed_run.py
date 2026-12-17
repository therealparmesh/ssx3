#!/usr/bin/env python3
"""Verify production GIF parsing and A/D suspension with the actual Wasm SDK."""

import argparse
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--emxx", default=str(root / "tools/emsdk/upstream/emscripten/em++"))
parser.add_argument("--gif-source", type=Path, default=root / "runtime/src/gs/gif.cpp")
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix="ps2-gif-packed-") as directory:
    output = Path(directory)
    for developer in (False, True):
        target = output / ("developer.cjs" if developer else "production.cjs")
        command = [
            args.emxx,
            str(root / "tests/gif_packed_run.cpp"),
            str(root / "runtime/src/gs/queue.cpp"),
            '-DPS2_TEST_GIF_SOURCE="' + str(args.gif_source.resolve()) + '"',
            "-I" + str(root / "runtime/include"),
            "-I" + str(root / "runtime/src/gs"),
            "-std=c++20",
            "-O3",
            "-msimd128",
            "-pthread",
            "-fexceptions",
            "-sDISABLE_EXCEPTION_CATCHING=0",
            "-sASYNCIFY",
            "-sASYNCIFY_STACK_SIZE=1048576",
            "-sSTACK_SIZE=1048576",
            "-sENVIRONMENT=node",
            "-sEXIT_RUNTIME=1",
            "-o",
            str(target),
        ]
        if developer:
            command.append("-DPS2_DEVELOPER_TOOLS")
        subprocess.run(command, check=True)
        result = subprocess.run(["node", str(target)], capture_output=True, text=True, timeout=30)
        assert result.returncode == 0 and "PASS: 384 packet/fragment cases" in result.stdout, (
            result.stdout + result.stderr
        )
        print(("developer: " if developer else "production: ") + result.stdout.strip())
