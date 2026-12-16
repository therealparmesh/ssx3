"""Verify the real HTTP server against an independently constructed asset pack."""

import hashlib
import http.client
import json
import re
import selectors
import struct
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from asset_pack import CHUNK, AssetPack  # noqa: E402 - imported from the checkout above


def fixture(directory):
    pack = Path(directory) / "game-assets.pack"
    payload = struct.pack("<8sII", b"SSX3PACK", 1, CHUNK) + b"A" * CHUNK + b"B" * CHUNK
    pack.write_bytes(payload)
    manifest = dict(
        format="ssx3-asset-pack-v1",
        chunkBytes=CHUNK,
        headerBytes=16,
        logicalBytes=3 * CHUNK + 4096,
        packedBytes=len(payload),
        uniqueChunks=2,
        sha256=hashlib.sha256(payload).hexdigest(),
        chunks=[0, -1, 1, 0],
    )
    pack.with_suffix(".json").write_text(json.dumps(manifest))
    return pack, manifest


class ReaderTests(unittest.TestCase):
    def test_corrupt_manifest_rejected(self):
        changes = [
            dict(chunks=[0]),
            dict(chunks=[0, -2, 1, 0]),
            dict(chunks=[0, -1, 2, 0]),
            dict(chunks=[0, -1, True, 0]),
            dict(logicalBytes=True),
            dict(logicalBytes=42),
            dict(packedBytes=16),
            dict(uniqueChunks=-1),
            dict(sha256="invalid"),
            dict(format="unknown"),
        ]
        with tempfile.TemporaryDirectory() as directory:
            pack, original = fixture(directory)
            for change in changes:
                with self.subTest(change=change):
                    pack.with_suffix(".json").write_text(json.dumps(original | change))
                    with self.assertRaises(ValueError):
                        AssetPack(pack)

    def test_corrupt_payload_and_checksum_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            pack, _ = fixture(directory)
            with pack.open("r+b") as stream:
                stream.seek(16)
                stream.write(b"X")
            with self.assertRaisesRegex(ValueError, "checksum"):
                AssetPack(pack)
            pack, _ = fixture(directory)
            with pack.open("r+b") as stream:
                stream.truncate(17)
            with self.assertRaises(ValueError):
                AssetPack(pack)

    def test_bounds_closed_reader_and_late_truncation(self):
        with tempfile.TemporaryDirectory() as directory:
            pack, _ = fixture(directory)
            reader = AssetPack(pack)
            try:
                for offset, length in [(-1, 1), (0, CHUNK + 1), (reader.size, 1), (True, 1), (0, -1)]:
                    with self.assertRaises(ValueError):
                        reader.read(offset, length)
                self.assertEqual(reader.read(reader.size, 0), b"")
                with pack.open("r+b") as stream:
                    stream.truncate(16)
                with self.assertRaises(OSError):
                    reader.read(0, 16)
            finally:
                reader.close()
                reader.close()
            with self.assertRaises(ValueError):
                reader.read(0, 1)


class HTTPTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="ssx3-pack-http-")
        directory = Path(cls.temp.name)
        pack, _ = fixture(directory)
        cls.pack_path = pack
        dist = directory / "dist"
        dist.mkdir()
        (dist / "ps2web.html").write_text("<title>Pack fixture</title>Ready")
        cls.server = subprocess.Popen(
            [sys.executable, str(ROOT / "scripts/serve.py"), str(dist), str(pack), "0"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        with selectors.DefaultSelector() as selector:
            selector.register(cls.server.stdout, selectors.EVENT_READ)
            if not selector.select(10):
                cls.server.terminate()
                cls.server.wait(timeout=5)
                raise AssertionError("Asset server startup timed out")
        line = cls.server.stdout.readline()
        match = re.search(r"http://127\.0\.0\.1:([0-9]+)/", line)
        if not match:
            cls.server.terminate()
            cls.server.wait(timeout=5)
            raise AssertionError("Asset server did not start: " + cls.server.stderr.read())
        cls.origin = "http://127.0.0.1:" + match[1]
        cls.logical = b"A" * CHUNK + bytes(CHUNK) + b"B" * CHUNK + b"A" * 4096

    @classmethod
    def tearDownClass(cls):
        cls.server.terminate()
        cls.server.wait(timeout=5)
        cls.server.stdout.close()
        cls.server.stderr.close()
        cls.temp.cleanup()

    def request(self, path="/game-data", headers=None, method="GET"):
        request = urllib.request.Request(self.origin + path, headers=headers or {}, method=method)
        try:
            response = urllib.request.urlopen(request, timeout=5)
        except urllib.error.HTTPError as error:
            response = error
        with response:
            return response.status, response.headers, response.read()

    def test_persistent_range_requests(self):
        connection = http.client.HTTPConnection(self.origin.split("://")[1], timeout=5)
        self.addCleanup(connection.close)
        connection.request("HEAD", "/game-data")
        sock = connection.sock
        response = connection.getresponse()
        self.assertEqual(response.read(), b"")
        for start in [0, CHUNK, len(self.logical), 2 * CHUNK]:
            connection.request("GET", "/game-data", headers={"Range": f"bytes={start}-{start + 31}"})
            response = connection.getresponse()
            self.assertEqual(response.status, 416 if start == len(self.logical) else 206)
            self.assertEqual(response.read(), self.logical[start : start + 32])
            self.assertIs(connection.sock, sock)

    def test_head_exposes_logical_size_and_isolation(self):
        status, headers, body = self.request(method="HEAD")
        self.assertEqual(status, 200)
        self.assertEqual(int(headers["Content-Length"]), len(self.logical))
        self.assertEqual(headers["Content-Type"], "application/octet-stream")
        self.assertEqual(headers["Cross-Origin-Opener-Policy"], "same-origin")
        self.assertEqual(headers["Cross-Origin-Embedder-Policy"], "require-corp")
        self.assertEqual(headers["Cross-Origin-Resource-Policy"], "same-origin")
        self.assertEqual(body, b"")

    def check_range(self, start, end):
        status, headers, body = self.request(headers={"Range": f"bytes={start}-{end}"})
        end = min(end, len(self.logical) - 1)
        self.assertEqual(status, 206)
        self.assertEqual(body, self.logical[start : end + 1])
        self.assertEqual(int(headers["Content-Length"]), len(body))
        self.assertEqual(headers["Content-Range"], f"bytes {start}-{end}/{len(self.logical)}")

    def test_unique_zero_duplicate_boundary_and_final_ranges(self):
        for start, end in [
            (0, CHUNK - 1),
            (CHUNK, 2 * CHUNK - 1),
            (2 * CHUNK, 3 * CHUNK - 1),
            (CHUNK - 5, CHUNK + 4),
            (2 * CHUNK - 5, 2 * CHUNK + 4),
            (3 * CHUNK, len(self.logical) - 1),
            (len(self.logical) - 6, len(self.logical) + 9),
        ]:
            with self.subTest(start=start):
                self.check_range(start, end)

    def test_concurrent_reads_do_not_share_a_file_cursor(self):
        ranges = [
            (start, start + 31)
            for start in [0, 1000, CHUNK - 16, CHUNK, 2 * CHUNK - 16, 2 * CHUNK, 3 * CHUNK] * 5
        ]
        with ThreadPoolExecutor(max_workers=8) as pool:
            list(pool.map(lambda bounds: self.check_range(*bounds), ranges))

    def test_unbounded_invalid_and_oversized_ranges_rejected(self):
        for value in [
            None,
            "bytes=0-",
            "bytes=-16",
            "bytes=0-1,2-3",
            "bytes=0-10junk",
            "bytes=" + "0" * 5000 + "-1",
            "bytes=8-4",
            f"bytes=0-{CHUNK}",
            f"bytes={len(self.logical)}-{len(self.logical) + 1}",
        ]:
            with self.subTest(value=value):
                status, headers, body = self.request(headers={} if value is None else {"Range": value})
                self.assertEqual(status, 416)
                self.assertEqual(headers["Content-Range"], f"bytes */{len(self.logical)}")
                self.assertEqual(body, b"")

    def test_iso_and_raw_pack_are_not_served(self):
        self.assertEqual(self.request("/disc.iso")[0], 404)
        self.assertEqual(self.request("/disc.iso", method="HEAD")[0], 404)
        self.assertEqual(self.request("/game-assets.pack")[0], 404)
        self.assertEqual(self.request("/")[0], 200)

    def test_z_payload_loss_is_a_service_error(self):
        with self.pack_path.open("r+b") as stream:
            stream.truncate(16)
        status, _, _ = self.request(headers={"Range": "bytes=0-15"})
        self.assertEqual(status, 503)


if __name__ == "__main__":
    unittest.main()
