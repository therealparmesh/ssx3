#!/usr/bin/env python3
"""Serve a web build and compact assets (or a local build-input disc).

usage: serve.py <build dir> <game-assets.pack or disc image> [port] [--host address] [--record <dir for unrecorded VU1 programs>]
"""

import http.server
import os
import re
import shutil
import sys

from asset_pack import CHUNK, AssetPack

RECORD = None
if "--record" in sys.argv:
    at = sys.argv.index("--record")
    RECORD = os.path.abspath(sys.argv[at + 1])
    del sys.argv[at : at + 2]
HOST = "127.0.0.1"
if "--host" in sys.argv:
    at = sys.argv.index("--host")
    HOST = sys.argv[at + 1]
    del sys.argv[at : at + 2]
BUILD = os.path.abspath(sys.argv[1])
DISC = os.path.abspath(sys.argv[2])
PACK = AssetPack(DISC) if DISC.endswith(".pack") else None
PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 8620
TYPES = {
    ".html": "text/html",
    ".js": "text/javascript",
    ".wasm": "application/wasm",
    ".data": "application/octet-stream",
}


class Handler(http.server.BaseHTTPRequestHandler):
    # Each load requests hundreds of bounded ranges from the same origin.
    # Reuse sockets and handler threads, but retire idle clients promptly.
    protocol_version = "HTTP/1.1"
    disable_nagle_algorithm = True
    timeout = 15

    def target(self):
        path = self.path.split("?", 1)[0]
        if path in ("/", "/index.html"):
            path = "/ps2web.html"
        if path == "/disc.iso" and PACK:
            return None
        if path in ("/disc.iso", "/game-data") and not PACK:
            return DISC
        if path.endswith("/"):
            path += "index.html"
        name = os.path.normpath(path.lstrip("/"))
        if name.startswith("..") or name == ".":
            return None
        full = os.path.join(BUILD, name)
        return full if os.path.isfile(full) else None

    def headers_for(self, path, length, encoding=None):
        self.send_header("Content-Type", TYPES.get(os.path.splitext(path)[1], "application/octet-stream"))
        if encoding:
            self.send_header("Content-Encoding", encoding)
            self.send_header("Vary", "Accept-Encoding")
        self.send_header("Content-Length", str(length))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.end_headers()

    def do_HEAD(self):
        if self.asset_data(head=True):
            return
        path = self.target()
        if not path:
            self.send_error(404)
            return
        self.send_response(200)
        self.headers_for(path, os.path.getsize(path))

    def do_GET(self):
        if self.asset_data():
            return
        path = self.target()
        if not path:
            self.send_error(404)
            return
        packed = path + ".gz"
        if (
            "Range" not in self.headers
            and "gzip" in self.headers.get("Accept-Encoding", "")
            and os.path.isfile(packed)
            and os.path.getmtime(packed) >= os.path.getmtime(path)
        ):
            self.send_response(200)
            self.headers_for(path, os.path.getsize(packed), "gzip")
            with open(packed, "rb") as f:
                shutil.copyfileobj(f, self.wfile, 1 << 20)
            return
        size = os.path.getsize(path)
        match = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        start, end = 0, size - 1
        if match:
            start = int(match.group(1))
            end = min(int(match.group(2)) if match.group(2) else size - 1, size - 1)
            if start >= size or end < start:
                self.send_response(416)
                self.send_header("Content-Range", "bytes */%d" % size)
                self.headers_for(path, 0)
                return
            self.send_response(206)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        else:
            self.send_response(200)
        self.headers_for(path, end - start + 1)
        with open(path, "rb") as f:
            f.seek(start)
            left = end - start + 1
            while left > 0:
                chunk = f.read(min(left, 1 << 20))
                if not chunk:
                    break
                self.wfile.write(chunk)
                left -= len(chunk)

    def asset_data(self, head=False):
        if not PACK or self.path.split("?", 1)[0] != "/game-data":
            return False
        if head:
            self.send_response(200)
            self.headers_for("game-data", PACK.size)
            return True
        match = re.fullmatch(r"bytes=([0-9]{1,16})-([0-9]{1,16})", self.headers.get("Range", ""))
        start, end = (int(match[1]), int(match[2])) if match else (-1, -1)
        end = min(end, PACK.size - 1)
        if start < 0 or end < start or start >= PACK.size or end - start + 1 > CHUNK:
            self.send_response(416)
            self.send_header("Content-Range", "bytes */%d" % PACK.size)
            self.headers_for("game-data", 0)
            return True
        try:
            data = PACK.read(start, end - start + 1)
        except (OSError, ValueError):
            self.send_error(503, "Game data temporarily unavailable")
            return True
        self.send_response(206)
        self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, PACK.size))
        self.headers_for("game-data", len(data))
        self.wfile.write(data)
        return True

    def do_PUT(self):
        self.close_connection = True
        match = re.match(r"^/vu1/([0-9A-F]{16}_[0-9A-F]{4}\.bin)$", self.path.split("?", 1)[0])
        length = int(self.headers.get("Content-Length", "0"))
        if not RECORD or not match or length != 16384:
            self.send_error(501 if not RECORD else 400)
            return
        data = self.rfile.read(length)
        target = os.path.join(RECORD, match.group(1))
        if not os.path.exists(target):
            os.makedirs(RECORD, exist_ok=True)
            with open(target, "wb") as f:
                f.write(data)
            print("recorded", match.group(1), flush=True)
        self.send_response(201)
        self.send_header("Content-Length", "0")
        self.send_header("Connection", "close")
        self.end_headers()

    def log_message(self, fmt, *args):
        pass


server = http.server.ThreadingHTTPServer((HOST, PORT), Handler)
print("serving %s and %s on http://%s:%d/" % (BUILD, DISC, HOST, server.server_port), flush=True)
try:
    server.serve_forever()
except KeyboardInterrupt:
    pass
finally:
    server.server_close()
    if PACK:
        PACK.close()
