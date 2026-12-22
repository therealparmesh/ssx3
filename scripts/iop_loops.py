#!/usr/bin/env python3
"""Translate bounded integer loops from the local explorer's IOP image.

This file runs at build time. The image suggests candidates, never executable
addresses on its own. Each entry verifies every instruction against live RAM.
"""

import argparse
import struct
from collections import defaultdict
from itertools import islice
from pathlib import Path

EE_RAM = 32 << 20
IOP_RAM = 2 << 20
MAX_LOOPS = 24


class Unsupported(Exception):
    """Use the interpreter for this candidate."""


def immediate(word):
    return ((word & 0xFFFF) ^ 0x8000) - 0x8000


def reg(index):
    return f"r[{index}]" if index else "0u"


def signed(index):
    return f"static_cast<std::int32_t>({reg(index)})"


class Accesses:
    def __init__(self):
        self.read_write = defaultdict(int)
        self.stores = defaultdict(int)
        self.modified = set()

    def plain(self, word):
        """Emit one nonbranch instruction, including possible delay slots."""
        op, rs, rt = word >> 26, (word >> 21) & 31, (word >> 16) & 31
        rd, shift, fn = (word >> 11) & 31, (word >> 6) & 31, word & 63
        x, y = reg(rs), reg(rt)
        offset = immediate(word)
        if not word:
            return ""
        if op in (0x21, 0x23, 0x24, 0x28, 0x29, 0x2B):  # LH, LW, LBU, SB, SH, SW
            # Check each base once per iteration. A base updated here may only
            # be used again after the next guard, on every possible path.
            if offset < 0 or not rs or rs in self.modified:
                raise Unsupported
            width = 4 if op in (0x23, 0x2B) else 2 if op in (0x21, 0x29) else 1
            self.read_write[rs] = max(self.read_write[rs], offset + width)
            ptr = f"g_ram + {x} + {offset}"
            if op in (0x28, 0x29, 0x2B):
                self.stores[rs] = max(self.stores[rs], offset + width)
                if width == 4:
                    return f"std::memcpy({ptr}, &r[{rt}], 4);"
                if width == 2:
                    return f"{{ const auto h = static_cast<std::uint16_t>({y}); std::memcpy({ptr}, &h, 2); }}"
                return f"g_ram[{x} + {offset}] = static_cast<std::uint8_t>({y});"
            if not rt:
                raise Unsupported
            self.modified.add(rt)
            if width == 4:
                return f"std::memcpy(&{y}, {ptr}, 4);"
            if width == 2:
                return (
                    f"{{ std::int16_t h; std::memcpy(&h, {ptr}, 2); {y} = static_cast<std::uint32_t>(h); }}"
                )
            return f"{y} = g_ram[{x} + {offset}];"
        if op == 9:  # ADDIU
            dest, value = rt, f"{x} + {offset & 0xFFFFFFFF}u"
        elif op == 10:  # SLTI
            dest, value = rt, f"{signed(rs)} < {offset}"
        elif op == 11:  # SLTIU
            dest, value = rt, f"{x} < {offset & 0xFFFFFFFF}u"
        elif op == 12:  # ANDI
            dest, value = rt, f"{x} & {word & 0xFFFF}u"
        elif op == 13:  # ORI
            dest, value = rt, f"{x} | {word & 0xFFFF}u"
        elif op == 0 and fn == 0 and not rs:
            dest, value = rd, f"{y} << {shift}"
        elif op == 0 and fn == 2 and not rs:
            dest, value = rd, f"{y} >> {shift}"
        elif op == 0 and fn == 3 and not rs:
            dest, value = rd, f"static_cast<std::uint32_t>({signed(rt)} >> {shift})"
        elif op == 0 and fn == 0x21 and not shift:
            dest, value = rd, f"{x} + {y}"
        elif op == 0 and fn == 0x23 and not shift:
            dest, value = rd, f"{x} - {y}"
        elif op == 0 and fn == 0x24 and not shift:
            dest, value = rd, f"{x} & {y}"
        elif op == 0 and fn == 0x25 and not shift:
            dest, value = rd, f"{x} | {y}"
        elif op == 0 and fn == 0x26 and not shift:
            dest, value = rd, f"{x} ^ {y}"
        elif op == 0 and fn == 0x27 and not shift:
            dest, value = rd, f"~({x} | {y})"
        elif op == 0 and fn == 0x2A and not shift:
            dest, value = rd, f"{signed(rs)} < {signed(rt)}"
        elif op == 0 and fn == 0x2B and not shift:
            dest, value = rd, f"{x} < {y}"
        else:
            raise Unsupported
        if not dest:
            raise Unsupported
        self.modified.add(dest)
        return f"{reg(dest)} = {value};"

    def guards(self, pc, end):
        for index, length in sorted(self.read_write.items()):
            base = reg(index)
            yield f"{base} <= kRamSize - {length}u"
            # Direct IOP RAM only. Preserve program order for aliased data,
            # and return to the interpreter before any self-modifying store.
            if index in self.stores:
                yield f"({base} >= {end}u || {base} + {self.stores[index]}u <= {pc}u)"


def compile_loop(pc, code):
    """One back edge and only forward edges inside the loop."""
    end = pc + len(code) * 4
    memory = Accesses()
    slots, labels = set(), set()
    body, edges = {}, {}
    for i, word in enumerate(code):
        if i in slots:
            continue
        op = word >> 26
        if op not in (2, 4, 5):  # J, BEQ, BNE
            body[i] = f"--left; {memory.plain(word)}"
            edges[i] = (1, i + 1)
            continue
        slots.add(i + 1)
        delay = memory.plain(code[i + 1])
        target = (word & 0x03FFFFFF) - pc // 4 if op == 2 else i + 1 + immediate(word)
        rs, rt = (word >> 21) & 31, (word >> 16) & 31
        # Compare the original values even if the delay slot changes them.
        cond = f"{reg(rs)} {'==' if op == 4 else '!='} {reg(rt)}"
        if i == len(code) - 2:
            if op != 5 or target:
                raise Unsupported
            body[i] = f"left -= 2; {{ const bool again = {cond}; {delay} if (!again) return {end}u; }}"
            edges[i] = (2,)
        else:
            if not i + 1 < target < len(code):
                raise Unsupported
            labels.add(target)
            if op == 2:
                body[i] = f"left -= 2; {delay} goto L{target};"
                edges[i] = (2, target)
            else:
                body[i] = f"left -= 2; {{ const bool take = {cond}; {delay} if (take) goto L{target}; }}"
                edges[i] = (2, target, i + 2)
    if labels & slots or len(code) - 2 not in edges or not memory.stores:
        raise Unsupported
    # Charge the instructions actually executed, reserving enough for the
    # longest path. A partial last iteration must keep its branch-delay state.
    costs = {}
    for i, (cost, *paths) in reversed(edges.items()):
        costs[i] = cost + max((costs[j] for j in paths), default=0)
    guard = f"left >= {costs[0]}"
    conditions = " &&\n           ".join([guard, *memory.guards(pc, end)])
    lines = "\n".join((f"    L{i}:" if i in labels else "") + "        " + line for i, line in body.items())
    words = ", ".join(f"0x{word:08X}u" for word in code)
    return f"""static unsigned loop_{pc:x}(std::uint32_t *__restrict r, std::int64_t &left) {{
    static constexpr std::uint32_t code[] = {{{words}}};
    if (r[0] || left < {costs[0]} || std::memcmp(g_ram + {pc}u, code, sizeof(code))) return {pc}u;
    while ({conditions}) {{
{lines}
    }}
    return {pc}u;
}}
"""


def candidates(image):
    words = struct.unpack(f"<{IOP_RAM // 4}I", image)
    for i, word in enumerate(words[:-1]):
        if word >> 26 != 5 or not -128 <= immediate(word) <= -24:
            continue
        start = i + 1 + immediate(word)
        if start < 0 or words[start] >> 26 != 0x23:
            continue
        pc = start * 4
        try:
            yield pc, compile_loop(pc, words[start : i + 2])
        except Unsupported:
            continue


def generate(snapshot, output):
    if not snapshot.is_file():
        output.unlink(missing_ok=True)
        return
    with snapshot.open("rb") as source:
        source.seek(EE_RAM)
        image = source.read(IOP_RAM)
    loops = dict(islice(candidates(image), MAX_LOOPS)) if len(image) == IOP_RAM else {}
    if not loops:
        output.unlink(missing_ok=True)
        return
    cases = "\n".join(f"    case {pc}u: return loop_{pc:x}(r, left);" for pc in loops)
    output.write_text(
        "\n".join(loops.values())
        + f"""
static unsigned run_load_loop(std::uint32_t pc, std::uint32_t *r, std::int64_t &left) {{
    switch (pc) {{
{cases}
    default: return pc;
    }}
}}
"""
    )
    print(f"Prepared {len(loops)} guarded IOP loops")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.snapshot, args.output)
