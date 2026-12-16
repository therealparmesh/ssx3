#!/usr/bin/env python3
"""Build a compact SSX 3 asset pack with stable logical data addresses.

The input ISO stays local. Zero blocks, dedicated padding and opening movies
are absent from the pack. Other blocks are deduplicated without changing their
contents. Gameplay/cutscene/music assets are preserved. The address map is for
the private player, not an independently playable disc image.
"""

import argparse
import hashlib
import json
import os
import struct
import tempfile
from pathlib import Path

from disc import SECTOR, Image

CHUNK = 256 << 10  # Match the runtime's cache/read unit.
HEADER = struct.pack("<8sII", b"SSX3PACK", 1, CHUNK)
BOOT_SHA1 = "77114dfd1205eaccf1ccc18c5f9650097fa78bd8"
REMOVE = frozenset(
    {
        "PAD0.000",
        "PAD1.000",
        "DATA/MOVIES/EABIG.MPC",
        "DATA/MOVIES/THX.MPC",
        "DATA/MOVIES/INTRO.MPC",
        "DATA/MOVIES/INTRO_DJ.MPC",
    }
)


def pack_chunks(stream, size, removed_ranges, output, chunk_size=CHUNK):
    """Stream bounded blocks; return the logical-to-packed block map."""
    spans = sorted(removed_ranges)
    for start, end in spans:
        if not 0 <= start < end <= size:
            raise ValueError("Removal span is outside input")
    if any(left[1] > right[0] for left, right in zip(spans, spans[1:])):
        raise ValueError("Removal spans overlap")
    zero = bytes(chunk_size)
    seen, mapping = {}, []
    first = 0
    for offset in range(0, size, chunk_size):
        length = min(chunk_size, size - offset)
        end = offset + length
        while first < len(spans) and spans[first][1] <= offset:
            first += 1
        if first < len(spans) and spans[first][0] <= offset and spans[first][1] >= end:
            block = zero
        else:
            stream.seek(offset)
            original = stream.read(length)
            if len(original) != length:
                raise ValueError("Truncated input")
            block = bytearray(original)
            at = first
            while at < len(spans) and spans[at][0] < end:
                start, stop = max(offset, spans[at][0]), min(end, spans[at][1])
                block[start - offset : stop - offset] = bytes(stop - start)
                at += 1
            block.extend(bytes(chunk_size - length))
            block = bytes(block)
        if block == zero:
            mapping.append(-1)
            continue
        digest = hashlib.sha256(block).digest()
        index = seen.get(digest)
        if index is None:
            index = len(seen)
            output.write(block)
            seen[digest] = index
        mapping.append(index)
    return mapping, len(seen)


def build(source, output):
    if output.suffix != ".pack" or source.resolve() in {
        output.resolve(),
        output.with_suffix(".json").resolve(),
    }:
        raise ValueError("Use a separate .pack output; the input is never overwritten")
    image = Image(source)
    try:
        entries = list(image.files())
        files = {name: (sector * SECTOR, size) for name, _, sector, size in entries}
        if "SLUS_207.72" not in files or not REMOVE <= files.keys():
            raise ValueError("Expected the supported SSX 3 USA disc layout")
        offset, length = files["SLUS_207.72"]
        image.file.seek(offset)
        if hashlib.sha1(image.file.read(length)).hexdigest() != BOOT_SHA1:
            raise ValueError("Unsupported game executable")
        for offset, length in files.values():
            if offset < 0 or length < 0 or offset + length > image.size:
                raise ValueError("File extent is outside input")
        spans = [(files[name][0], sum(files[name])) for name in sorted(REMOVE)]
        # Never erase another file sharing an excluded extent.
        for name, (start, length) in files.items():
            if name not in REMOVE and any(start < end and begin < start + length for begin, end in spans):
                raise ValueError("Removed asset overlaps a retained file: " + name)
        output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=output.parent, prefix=".asset-pack-") as directory:
            packed = Path(directory) / "assets.pack"
            with packed.open("wb") as stream:
                stream.write(HEADER)
                mapping, unique = pack_chunks(image.file, image.size, spans, stream)
            with packed.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            manifest = dict(
                format="ssx3-asset-pack-v1",
                chunkBytes=CHUNK,
                headerBytes=len(HEADER),
                logicalBytes=image.size,
                packedBytes=packed.stat().st_size,
                sha256=digest,
                executableSha1=BOOT_SHA1,
                chunks=mapping,
                removedFiles=[dict(path=name, bytes=files[name][1]) for name in sorted(REMOVE)],
                retainedFiles=len(files) - len(REMOVE),
                uniqueChunks=unique,
            )
            metadata = Path(directory) / "assets.json"
            metadata.write_text(json.dumps(manifest, separators=(",", ":")) + "\n")
            os.replace(packed, output)
            os.replace(metadata, output.with_suffix(".json"))
            return manifest
    finally:
        image.file.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = build(args.source, args.output)
    print(
        json.dumps(
            {
                key: result[key]
                for key in [
                    "logicalBytes",
                    "packedBytes",
                    "retainedFiles",
                    "uniqueChunks",
                    "removedFiles",
                    "sha256",
                ]
            },
            indent=2,
        )
    )
