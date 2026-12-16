"""Independent byte-for-byte expectations for compact logical asset blocks."""

import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from pack_game_assets import build, pack_chunks


class PackTests(unittest.TestCase):
    def unpack(self, source, spans=()):
        output = io.BytesIO()
        mapping, unique = pack_chunks(io.BytesIO(source), len(source), spans, output, 8)
        payload = output.getvalue()
        self.assertEqual(len(payload), unique * 8)
        rebuilt = b"".join(
            bytes(8) if index == -1 else payload[index * 8 : (index + 1) * 8] for index in mapping
        )
        return rebuilt[: len(source)], mapping, payload

    def test_unchanged_assets_and_zero_gaps(self):
        original = b"abcdefgh" + bytes(8) + b"ijklmnop" + b"last"
        rebuilt, mapping, _ = self.unpack(original)
        self.assertEqual(rebuilt, original)
        self.assertEqual(mapping, [0, -1, 1, 2])

    def test_duplicate_content_keeps_logical_addresses(self):
        original = b"abcdefgh" + b"ijklmnop" + b"abcdefgh"
        rebuilt, mapping, payload = self.unpack(original)
        self.assertEqual(rebuilt, original)
        self.assertEqual(mapping, [0, 1, 0])
        self.assertEqual(payload, b"abcdefghijklmnop")

    def test_removal_crosses_block_boundary_without_touching_neighbors(self):
        rebuilt, _, _ = self.unpack(b"abcdefghijklmnopqrstuvwx", [(6, 18)])
        self.assertEqual(rebuilt, b"abcdef" + bytes(12) + b"stuvwx")

    def test_adjacent_and_final_partial_removals(self):
        rebuilt, _, _ = self.unpack(b"abcdefghijklmnopqr", [(0, 8), (8, 10), (15, 18)])
        self.assertEqual(rebuilt, bytes(10) + b"klmno" + bytes(3))

    def test_entire_zero_or_removed_blocks_are_absent(self):
        rebuilt, mapping, payload = self.unpack(b"abcdefghijklmnop", [(0, 16)])
        self.assertEqual(rebuilt, bytes(16))
        self.assertEqual(mapping, [-1, -1])
        self.assertEqual(payload, b"")

    def test_invalid_and_overlapping_extents_rejected(self):
        for spans in [[(-1, 2)], [(0, 17)], [(4, 4)], [(0, 5), (4, 8)]]:
            with self.assertRaises(ValueError):
                self.unpack(bytes(16), spans)

    def test_truncated_input_rejected(self):
        with self.assertRaises(ValueError):
            pack_chunks(io.BytesIO(b"short"), 16, [], io.BytesIO(), 8)

    def test_input_cannot_be_overwritten(self):
        with self.assertRaises(ValueError):
            build(Path("original.iso"), Path("original.iso"))
        with self.assertRaises(ValueError):
            build(Path("original.pack"), Path("original.pack"))


if __name__ == "__main__":
    unittest.main()
