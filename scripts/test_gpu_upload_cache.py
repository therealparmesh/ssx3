#!/usr/bin/env python3
"""Exercise texture decode keys and the upload cache with poisoned backing storage."""

import argparse
import re
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cxx", default="c++")
parser.add_argument("--sanitize", action="store_true")
args = parser.parse_args()
root = Path(__file__).resolve().parent.parent
source = (root / "runtime/src/gs/gpu/gpu.cpp").read_text()
start = source.index("constexpr std::uint32_t kCacheWords =")
end = source.index("std::uint32_t arena_append(", start)
cache, replaced = re.subn(r"kCacheWords = [^;]+;", "kCacheWords = 4096;", source[start:end], count=1)
assert replaced == 1
initialize = next(
    line.strip()
    for line in source.splitlines()
    if line.strip().startswith("g_cache_copy.") or line.strip().startswith("g_cache_copy =")
)
# Compile the same key construction used by plan_decodes. Palette slots
# rotate independently of texture addresses, including after device recovery.
plan = source.index("bool plan_decodes(")
key_start = source.index("        std::uint32_t key[9];", plan)
key_end = source.index("        const std::uint64_t h =", key_start)
key_fields = source.index("    static const int kKey[]", plan)
fixture = (
    r"""#include "gs/gpu/upload_history.hpp"
#include "gs/gs.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <vector>
using ps2::gs::gpu::UploadHistory;
using WGPUBuffer = void *;
void *g_queue = nullptr;
unsigned writes = 0;
std::vector<std::uint8_t> gpu(4096 * 4, 0xCD);
void check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
void wgpuQueueWriteBuffer(void *, void *, std::uint64_t offset, const void *bytes, std::uint64_t size) {
    check(offset + size <= gpu.size(), "Upload escaped cache allocation");
    ++writes;
    std::memcpy(gpu.data() + offset, bytes, size);
}
"""
    + source[
        source.index("constexpr std::uint32_t kClutSlots =") : source.index(
            "constexpr std::uint32_t kClutEntries ="
        )
    ]
    + r"""
namespace decode_test {
using namespace ps2::gs;
auto decode_key(const std::array<std::uint32_t, 25> &w) {
"""
    + source[key_fields : source.index("\n", key_fields) + 1]
    + source[key_start:key_end]
    + r"""
    return std::to_array(key);
}
void check_decode_keys() {
    const auto verify = [](Psm format, bool indexed) {
        std::array<std::uint32_t, 25> setup{};
        setup[14] = format;
        const auto original = decode_key(setup);
        check(original.back() == (indexed ? 0u : kClutSlots), "Palette eviction sentinel");
        for (unsigned field : {16, 17, 22}) {
            auto changed = setup;
            changed[field] = 1;
            check((decode_key(changed) != original) == indexed, "Palette dependency");
        }
        for (unsigned field : {12, 13, 15}) {
            auto changed = setup;
            changed[field] = 1;
            check(decode_key(changed) != original, "Texture address or size ignored");
        }
    };
    for (auto format : {PSMCT32, PSMCT24, PSMCT16, PSMCT16S, PSMZ32, PSMZ24, PSMZ16, PSMZ16S}) verify(format, false);
    for (auto format : {PSMT8, PSMT4, PSMT8H, PSMT4HL, PSMT4HH}) verify(format, true);
}
} // namespace decode_test
"""
    + cache
    + r"""
template<class T> auto backing(T &value) {
    if constexpr (requires { value.data(); }) return value.data();
    else return value.get();
}
void reset() {
    g_cache_index.clear(); g_cache_ring.clear(); g_cache_head = g_cache_flushed = writes = 0; g_serial = 1;
"""
    + initialize
    + r"""
    std::fill_n(backing(g_cache_copy), kCacheWords, 0xA5A5A5A5u);
}
void verify(std::uint64_t key, const std::vector<std::uint8_t> &bytes, std::uint32_t offset) {
    std::uint32_t found = ~0u;
    check(cache_find(key, bytes.data(), bytes.size(), found) && found == offset, "Inserted payload was not found");
    check(!std::memcmp(gpu.data() + offset * 4, bytes.data(), bytes.size()), "Uploaded payload differs");
    const auto words = (bytes.size() + 3) / 4 + 1;
    for (std::size_t i = bytes.size(); i < words * 4; ++i)
        check(gpu[offset * 4 + i] == 0, "Partial tail or shader guard contained uninitialized bytes");
    auto collision = bytes; collision.back() ^= 1;
    check(!cache_find(key, collision.data(), collision.size(), found), "Hash collision returned another payload");
}
int main() {
    decode_test::check_decode_keys();
    reset();
    // Fill the tail, retire that batch, then cross the wrap with an
    // outstanding upload. The two regions must never share one write.
    std::vector<std::uint8_t> large(4000, 0xAB), last(3956, 0x7D), wrapped(512, 0xDE);
    std::uint32_t pos[5];
    for (unsigned i=0; i<3; ++i) check(cache_insert(i, large.data(), large.size(), pos[i]), "Initial span");
    check(writes == 0, "Adjacent uploads were issued individually");
    flush_cache_writes();
    flush_cache_writes();
    check(writes == 1, "A batch must write each contiguous span once");
    for (unsigned i=0; i<3; ++i) verify(i, large, pos[i]);
    ++g_serial;
    check(cache_insert(3, last.data(), last.size(), pos[3]), "Tail span");
    check(cache_insert(4, wrapped.data(), wrapped.size(), pos[4]) && pos[4] == 0, "Wrap failed");
    check(writes == 2, "Wrap did not publish the pending tail");
    verify(3, last, pos[3]);
    flush_cache_writes();
    check(writes == 3, "Head span missing");
    verify(4, wrapped, pos[4]);
    reset();
    for (unsigned i = 0; i < 513; ++i) {
        ++g_serial;
        std::vector<std::uint8_t> bytes(256 + i % 513);
        for (unsigned j = 0; j < bytes.size(); ++j) bytes[j] = (i * 17 + j * 29) & 255;
        const auto key = content_key(bytes.data(), bytes.size());
        std::uint32_t offset;
        check(cache_insert(key, bytes.data(), bytes.size(), offset), "Unpinned entries did not permit ring wrap");
        flush_cache_writes();
        verify(key, bytes, offset);
    }
    reset();
    std::vector<std::uint8_t> bytes(256, 0x77);
    std::uint32_t offset, accepted = 0;
    while (cache_insert(accepted, bytes.data(), bytes.size(), offset)) {
        flush_cache_writes();
        verify(accepted++, bytes, offset);
        check(accepted < 100, "Cache did not stop at capacity");
    }
    check(accepted > 1, "Pinned cache did not fill");
    ++g_serial;
    check(cache_insert(999, bytes.data(), bytes.size(), offset), "Retired entries did not become evictable");
    flush_cache_writes();
    verify(999, bytes, offset);
    std::vector<std::uint8_t> too_big(kCacheWords + 1, 0);
    check(!cache_insert(1000, too_big.data(), too_big.size(), offset), "Oversized entry was accepted");
    std::puts("PASS: texture keys, poisoned upload cache, 513 payloads, hash collisions, padding, ring wrap and pinned-entry eviction");
}
"""
)
with tempfile.TemporaryDirectory(prefix="ssx3-upload-cache-") as directory:
    cpp = Path(directory) / "cache.cpp"
    binary = Path(directory) / "cache"
    cpp.write_text(fixture)
    flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else []
    subprocess.run(
        [
            args.cxx,
            "-std=c++20",
            "-O2",
            *flags,
            "-I" + str(root / "runtime/src"),
            "-I" + str(root / "runtime/include"),
            str(cpp),
            "-o",
            str(binary),
        ],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
