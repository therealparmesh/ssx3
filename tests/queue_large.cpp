#include "gs/queue.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

using namespace std::chrono_literals;
using namespace ps2::gs::queue;

namespace {
void check(bool ok, const char *message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::abort(); }
}

void packet(std::size_t capacity, std::size_t offset, std::size_t bytes) {
    Ring ring;
    ring.start(capacity);
    Header header{};
    const std::uint8_t *payload = nullptr;
    if (offset) {
        std::vector<std::uint8_t> prefix(offset - sizeof(Header), 0xA5);
        ring.post(kGif, 7, 11, prefix.data(), prefix.size());
        check(ring.peek(header, payload), "Missing prefix command");
        ring.pop(header);
    }
    std::vector<std::uint8_t> expected(bytes);
    for (std::size_t i = 0; i < bytes; ++i) expected[i] = static_cast<std::uint8_t>(i * 29 + bytes * 17);
    std::thread producer([&] {
        auto source = expected;
        ring.post(kGif, 0xAB123456, 0xCD654321, source.data(), source.size());
        std::fill(source.begin(), source.end(), 0xCD);
    });
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!ring.peek(header, payload)) {
        check(std::chrono::steady_clock::now() < deadline,
              "Large command blocked behind wrap padding");
        ring.wait_for_work(1);
    }
    check(header.type == kGif && header.arg0 == 0xAB123456 &&
          header.arg1 == 0xCD654321 && header.bytes == bytes,
          "Large command header changed");
    check(!bytes || std::memcmp(payload, expected.data(), bytes) == 0,
          "Large command payload changed");
    ring.pop(header);
    producer.join();
    check(!ring.peek(header, payload), "Drained ring replayed a command");
#ifdef __EMSCRIPTEN__
    // Let the SDK return the exited pthread to its pool before the next case.
    emscripten_sleep(0);
#endif
}
}

int main() {
    // A full-capacity command at a nonzero offset cannot publish its padding
    // and payload together. This case deadlocks the old producer.
    packet(256, 16, 240);
    unsigned cases = 1;
    for (const std::size_t capacity : {64, 80, 256, 272}) {
        for (std::size_t offset = 0; offset < capacity; offset += 16) {
            for (std::size_t bytes = 0; bytes <= capacity - sizeof(Header); ++bytes) {
#ifdef PS2_QUEUE_WEB_CASES
                if (bytes != 0 && bytes != 1 && bytes != capacity / 2 - 1 &&
                    bytes != capacity - sizeof(Header) - 1 && bytes != capacity - sizeof(Header)) continue;
#endif
                packet(capacity, offset, bytes);
                ++cases;
            }
        }
    }
    for (const std::size_t capacity : {0, 1, 15, 17, 255}) {
        Ring ring;
        bool rejected = false;
        try { ring.start(capacity); } catch (const std::invalid_argument &) { rejected = true; }
        check(rejected, "Invalid capacity was accepted");
    }
    Ring ring;
    ring.start(256);
    for (const std::uint32_t bytes : {241u, std::numeric_limits<std::uint32_t>::max()}) {
        bool rejected = false;
        try { ring.post(kGif, 0, 0, nullptr, bytes); }
        catch (const std::length_error &) { rejected = true; }
        check(rejected, "Oversized command did not fail before accessing its payload");
    }
    ring.post(kGif, 42, 0, nullptr, 0);
    Header header{};
    const std::uint8_t *payload = nullptr;
    check(ring.peek(header, payload) && header.arg0 == 42,
          "Rejected command changed queue contents");
    ring.pop(header);
    std::printf("PASS: %u packet sizes/positions, including full-capacity wrapping commands\n", cases);
}
