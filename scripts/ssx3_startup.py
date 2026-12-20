#!/usr/bin/env python3
"""Add optional SSX 3 USA startup skips to an original, verified translation.

Advance the legal screen through its own expiry handler, and clear only the
front-end movie queue before it allocates a player. No simulated button presses,
profile selection, memory-card writes, or generic movie-decoder bypasses.
Performance mode also takes the game's own NISSkip branch when offered.
"""

import argparse
import re
from pathlib import Path

# Return from the controller action 0x6f (NISSkip) query. The game has
# already checked that the cinematic can be skipped. Preserve its delay slot.
SKIP = "0027883C"
HOOKS = {
    SKIP: (
        "    c.budget -= 2;\n"
        "    { const bool t = c.r[2].d[0] != 0ull; set32(c.r[17], c.r[17].w[0] + 1u);  if (t) { goto L_002788C0; } }",
        "    if (!ps2::full_visual_effects()) set32(c.r[2], 1u);\n",
    ),
    "00187CCC": (
        "    set32(c.r[2], ld32((c.r[16].w[0] + 72u)));",
        "    if (ps2::fast_boot() && ld32(c.r[16].w[0] + 72u) < 239u) st32(c.r[16].w[0] + 72u, 239u);\n",
    ),
    "001A27A0": (
        "    set32(c.r[29], c.r[29].w[0] - 144u);",
        "    if (ps2::fast_boot()) st32(c.r[28].w[0] - 5924u, 0u);\n",
    ),
}


def apply(directory):
    changed = {}
    for address, (expected, hook) in HOOKS.items():
        label = f"L_{address}:\n"
        matches = [p for p in directory.glob("unit_*.cpp") if label in p.read_text()]
        if len(matches) != 1:
            raise ValueError("Expected one SSX 3 USA startup entry: " + address)
        path = matches[0]
        source = changed.get(path, path.read_text())
        if source.count(label) != 1:
            raise ValueError("Ambiguous SSX 3 entry: " + address)
        if address == SKIP:
            call = source.split(label, 1)[0].rstrip().rpartition("\n")[2]
            if not all(
                token in call for token in ("0x0027883Cu", "set32(c.r[5], 0u + 111u)", "c.pc = 0x00320C48u")
            ):
                raise ValueError("Unexpected SSX 3 cinematic input query")
        # The optional native counter precedes the original instruction.
        # The guided browser build can expand the same checked load in place.
        body = source.split(label, 1)[1]
        if counter := re.match(r"    \+\+block_counts\[\d+\];\n", body):
            label += counter.group()
            body = body[counter.end() :]
        instructions = body.removeprefix(hook)
        if not instructions.startswith((expected, expected.replace("ld32(", "inline_mem::ld32("))):
            raise ValueError("Unexpected SSX 3 startup instructions: " + address)
        if body.startswith(hook):
            continue
        source = source.replace(label, label + hook, 1)
        include = '#include "ps2/visuals.hpp"\n' if address == SKIP else '#include "ps2/startup.hpp"\n'
        if include not in source:
            source = include + source
        changed[path] = source
    for path, source in changed.items():
        path.write_text(source)
    return len(changed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    print("Updated", apply(args.directory), "translation units with optional SSX 3 startup skips")
