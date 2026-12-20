"""Generate a synthetic branch-and-store loop for the native IOP test."""

import struct
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import iop_loops as loops


def instruction(op, rs, rt, value):
    return (op << 26) | (rs << 21) | (rt << 16) | (value & 0xFFFF)


def main(output):
    pc = 0x200
    words = [
        instruction(0x23, 4, 2, 0),  # lw
        instruction(0x21, 5, 3, 0),  # lh
        (2 << 21) | (3 << 16) | (2 << 11) | 0x21,  # addu
        instruction(10, 2, 8, 0),  # slti
        instruction(4, 8, 0, 3),  # beq to positive path
        instruction(9, 8, 8, 1),  # change the condition in the delay slot
        (2 << 26) | (pc // 4 + 9),  # j
        (2 << 16) | (2 << 11) | (2 << 6) | 3,  # sra
        (2 << 16) | (2 << 11) | (1 << 6),  # sll
        instruction(0x29, 5, 2, 2),  # sh
        instruction(0x2B, 6, 2, 0),  # sw
        instruction(9, 4, 4, 4),
        instruction(9, 5, 5, 4),
        instruction(9, 6, 6, 4),
        instruction(9, 7, 7, -3),
    ] + [0] * 9
    words.extend([instruction(5, 7, 0, -len(words) - 1), instruction(9, 7, 7, 2)])
    for word in (instruction(4, 8, 0, 2), instruction(9, 6, 6, 4), 0xC, instruction(5, 8, 0, -3)):
        # No jumps to delay slots, changed memory bases, syscalls or nested loops.
        try:
            loops.compile_loop(pc, words[:4] + [word] + words[5:])
        except loops.Unsupported:
            continue
        raise AssertionError(hex(word))

    output.mkdir(exist_ok=True, parents=True)
    header = output / "iop_loops.inc"
    with TemporaryDirectory() as directory:
        snapshot = Path(directory) / "ram"
        snapshot.write_bytes(b"short")
        loops.generate(snapshot, header)
        assert not header.exists()
        with snapshot.open("wb") as f:
            f.seek(loops.EE_RAM + pc)
            f.write(struct.pack(f"<{len(words)}I", *words))
            f.truncate(loops.EE_RAM + loops.IOP_RAM)
        loops.generate(snapshot, header)
    assert header.exists()
    data = ", ".join(hex(word) + "u" for word in words)
    (output / "program.inc").write_text(
        f"constexpr unsigned start = {pc};\nconstexpr std::uint32_t program[] = {{{data}}};\n"
    )


if __name__ == "__main__":
    main(Path(sys.argv[1]))
