"""Read compact game assets by their original logical addresses."""

import hashlib
import json
import os
import re
import struct
from pathlib import Path

CHUNK = 256 << 10
HEADER = struct.pack("<8sII", b"SSX3PACK", 1, CHUNK)


class AssetPack:
    def __init__(self, path):
        self.fd = None
        path = Path(path)
        metadata = path.with_suffix(".json")
        if metadata.stat().st_size > 4 << 20:
            raise ValueError("Asset map is too large")
        manifest = json.loads(metadata.read_text())
        if not isinstance(manifest, dict):
            raise ValueError("Invalid asset map")
        if (
            manifest.get("format") != "ssx3-asset-pack-v1"
            or manifest.get("chunkBytes") != CHUNK
            or manifest.get("headerBytes") != len(HEADER)
        ):
            raise ValueError("Unsupported asset pack format")
        size = manifest.get("logicalBytes")
        packed_size = manifest.get("packedBytes")
        count = manifest.get("uniqueChunks")
        mapping = manifest.get("chunks")
        digest = manifest.get("sha256")
        if type(size) is not int or size <= 0 or size % 2048:
            raise ValueError("Invalid logical asset size")
        if (
            type(count) is not int
            or count < 0
            or type(packed_size) is not int
            or packed_size != len(HEADER) + count * CHUNK
        ):
            raise ValueError("Invalid physical asset size")
        if not isinstance(mapping, list) or len(mapping) != (size + CHUNK - 1) // CHUNK:
            raise ValueError("Invalid asset map length")
        if any(type(index) is not int or not -1 <= index < count for index in mapping):
            raise ValueError("Invalid physical block index")
        if not isinstance(digest, str) or not re.fullmatch("[0-9a-f]{64}", digest):
            raise ValueError("Invalid asset checksum")
        fd = os.open(path, os.O_RDONLY)
        try:
            if os.fstat(fd).st_size != packed_size or os.pread(fd, len(HEADER), 0) != HEADER:
                raise ValueError("Asset payload size/header mismatch")
            with os.fdopen(os.dup(fd), "rb") as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
                    raise ValueError("Asset payload checksum mismatch")
        except BaseException:
            os.close(fd)
            raise
        self.fd = fd
        self.size = size
        self.mapping = mapping

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def read(self, offset, length):
        if (
            type(offset) is not int
            or type(length) is not int
            or offset < 0
            or not 0 <= length <= CHUNK
            or offset + length > self.size
        ):
            raise ValueError("Invalid or oversized logical range")
        if self.fd is None:
            raise ValueError("Asset pack is closed")
        result = bytearray()
        while length:
            number, within = divmod(offset, CHUNK)
            take = min(length, CHUNK - within)
            physical = self.mapping[number]
            if physical < 0:
                result.extend(bytes(take))
            else:
                data = os.pread(self.fd, take, len(HEADER) + physical * CHUNK + within)
                if len(data) != take:
                    raise OSError("Asset payload truncated during read")
                result.extend(data)
            offset += take
            length -= take
        return bytes(result)
