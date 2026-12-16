#include "gs/queue.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

using namespace std::chrono_literals;
using namespace ps2::gs::queue;

namespace {
std::atomic<bool> fail_array{false};
std::atomic<std::size_t> array_bytes{0}, peak_array_bytes{0};
struct alignas(std::max_align_t) Allocation {
    std::size_t bytes;
};
} // namespace

void *operator new[](std::size_t bytes) {
    if (fail_array.exchange(false)) throw std::bad_alloc();
    auto *allocation = static_cast<Allocation *>(std::malloc(sizeof(Allocation) + bytes));
    if (!allocation) throw std::bad_alloc();
    allocation->bytes = bytes;
    const auto total = array_bytes.fetch_add(bytes) + bytes;
    auto peak = peak_array_bytes.load();
    while (peak < total && !peak_array_bytes.compare_exchange_weak(peak, total)) {
    }
    std::memset(allocation + 1, 0xA5, bytes);
    return allocation + 1;
}
void operator delete[](void *pointer) noexcept {
    if (!pointer) return;
    auto *allocation = static_cast<Allocation *>(pointer) - 1;
    array_bytes.fetch_sub(allocation->bytes);
    std::free(allocation);
}
void operator delete[](void *pointer, std::size_t) noexcept { ::operator delete[](pointer); }

namespace {
void check(bool ok, const char *message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::abort();
    }
}

void packet(std::size_t capacity, std::size_t offset, std::size_t bytes, std::size_t maximum = 0) {
    Ring ring;
    ring.start(capacity, maximum);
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
        check(std::chrono::steady_clock::now() < deadline, "Large command blocked behind wrap padding");
        ring.wait_for_work(1);
    }
    check(header.type == kGif && header.arg0 == 0xAB123456 && header.arg1 == 0xCD654321 && header.bytes == bytes,
          "Large command header changed");
    check(!bytes || std::memcmp(payload, expected.data(), bytes) == 0, "Large command payload changed");
    ring.pop(header);
    producer.join();
    check(!ring.peek(header, payload), "Drained ring replayed a command");
#ifdef __EMSCRIPTEN__
    // Let the SDK return the exited pthread to its pool before the next case.
    emscripten_sleep(0);
#endif
}

void delayed_growth() {
    Ring ring;
    ring.start(256, 512);
    std::vector<std::uint8_t> old(48, 0x31), next(300, 0x72);
    ring.post(kGif, 1, 0, old.data(), old.size());
    Header header{};
    const std::uint8_t *payload = nullptr;
    check(ring.peek(header, payload) && header.arg0 == 1, "Missing held command");
    std::atomic<bool> entered{false}, done{false};
    std::thread producer([&] {
        entered.store(true);
        ring.post(kGif, 2, 0, next.data(), next.size());
        done.store(true);
    });
    const auto enter_deadline = std::chrono::steady_clock::now() + 2s;
    while (!entered.load()) {
        check(std::chrono::steady_clock::now() < enter_deadline, "Growth producer did not start");
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(10ms);
    check(!done.load(), "Growth replaced a buffer still held by its consumer");
    check(std::memcmp(payload, old.data(), old.size()) == 0, "Growth invalidated the consumer's held pointer");
    ring.pop(header);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!ring.peek(header, payload)) {
        check(std::chrono::steady_clock::now() < deadline, "Growth did not resume after draining");
        ring.wait_for_work(1);
    }
    check(header.arg0 == 2 && header.bytes == next.size() && std::memcmp(payload, next.data(), next.size()) == 0,
          "Growth changed the new packet");
    ring.pop(header);
    producer.join();
#ifdef __EMSCRIPTEN__
    emscripten_sleep(0);
#endif
}

void failed_growth() {
    Ring ring;
    ring.start(128, 512);
    std::vector<std::uint8_t> bytes(256, 0x63);
    fail_array.store(true);
    bool failed = false;
    try {
        ring.post(kGif, 1, 0, bytes.data(), bytes.size());
    } catch (const std::bad_alloc &) {
        failed = true;
    }
    check(failed && ring.active(), "Allocation failure destroyed the original ring");
    ring.post(kGif, 2, 0, nullptr, 0);
    Header header{};
    const std::uint8_t *payload = nullptr;
    check(ring.peek(header, payload) && header.arg0 == 2, "Original ring unusable after failed growth");
    ring.pop(header);
    ring.post(kGif, 3, 0, bytes.data(), bytes.size());
    check(ring.peek(header, payload) && header.arg0 == 3 && std::memcmp(payload, bytes.data(), bytes.size()) == 0, "Growth retry failed");
    ring.pop(header);
}

void recovery_backlog() {
    const auto baseline = array_bytes.load();
    Ring ring;
    ring.start(256, 512);
    ring.allow_backlog(768);
    Header h{};
    const std::uint8_t *p = nullptr;
    const auto post = [&](std::uint32_t i) {
        std::uint32_t data[12];
        std::fill_n(data, 12, i);
        ring.post(kGif, i, i + 1, data, sizeof data);
    };
    post(0);
    check(ring.peek(h, p), "Initial packet");
    const auto *held = p;
    for (unsigned i = 1; i < 12; ++i) post(i);
    check(array_bytes.load() == baseline + 4 * 256, "Use bounded overflow segments");
    check(held[0] == 0 && held[47] == 0, "Held packet overwritten");
    std::thread producer([&] {
        for (unsigned i = 12; i < 4096; ++i) post(i);
    });
    for (unsigned i = 0; i < 4096; ++i) {
        while (!ring.peek(h, p)) std::this_thread::yield();
        check(h.type == kGif && h.arg0 == i && h.arg1 == i + 1 && h.bytes == 48, "Backlog order");
        for (unsigned j = 0; j < 12; ++j) {
            std::uint32_t value;
            std::memcpy(&value, p + j * 4, 4);
            check(value == i, "Backlog payload");
        }
        ring.pop(h);
    }
    producer.join();
    check(!ring.peek(h, p) && array_bytes.load() == baseline + 256, "Release consumed segments");
}

void allocation_bounds() {
    constexpr std::size_t initial = 16u << 20, maximum = 32u << 20;
    const auto before = array_bytes.load();
    peak_array_bytes.store(before);
    {
        Ring first, second;
#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
        first.start(kInitialCapacity, kMaximumCapacity);
        second.start(kInitialCapacity, kMaximumCapacity);
#else
        first.start(initial, maximum);
        second.start(initial, maximum);
#endif
        check(array_bytes.load() == before + 2 * initial, "Initial queue footprint changed");
        std::vector<std::uint8_t> large(initial + 1, 0x56);
        for (Ring *ring : {&first, &second}) {
            ring->post(kGif, 9, 0, large.data(), large.size());
            Header header{};
            const std::uint8_t *payload = nullptr;
            check(ring->peek(header, payload) && header.bytes == large.size() && std::memcmp(payload, large.data(), large.size()) == 0,
                  "Legacy large command was not preserved");
            ring->pop(header);
        }
        check(array_bytes.load() == before + 2 * maximum, "Growth exceeded the legacy queue capacities");
        check(peak_array_bytes.load() == before + 2 * maximum + initial, "Growth temporary allocation bound changed");
    }
    check(array_bytes.load() == before, "Queue growth leaked an array");
}
} // namespace

int main() {
    // A full-capacity command at a nonzero offset cannot publish its padding
    // and payload together. This case deadlocks the old producer.
    packet(256, 16, 240);
    unsigned cases = 1;
    for (const std::size_t capacity : {16, 32, 64, 80, 256, 272}) {
        for (std::size_t offset = 0; offset < capacity; offset += 16) {
            for (std::size_t bytes = 0; bytes <= capacity - sizeof(Header); ++bytes) {
#ifdef PS2_QUEUE_WEB_CASES
                if (bytes != 0 && bytes != 1 && bytes != capacity / 2 - 1 && bytes != capacity - sizeof(Header) - 1 &&
                    bytes != capacity - sizeof(Header))
                    continue;
#endif
                packet(capacity, offset, bytes);
                ++cases;
            }
        }
    }
    for (const std::size_t capacity : {16, 32, 64, 80, 128, 272}) {
        for (std::size_t offset = 0; offset < capacity; offset += 16) {
            packet(capacity, offset, capacity * 2 - sizeof(Header), capacity * 4);
            packet(capacity, offset, capacity * 4 - sizeof(Header), capacity * 4);
            cases += 2;
        }
    }
    delayed_growth();
    failed_growth();
    allocation_bounds();
    recovery_backlog();
    for (const std::size_t capacity : {0, 1, 15, 17, 255}) {
        Ring ring;
        bool rejected = false;
        try {
            ring.start(capacity);
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        check(rejected, "Invalid capacity was accepted");
    }
    for (const std::size_t maximum : {128, 257}) {
        Ring invalid;
        bool rejected = false;
        try {
            invalid.start(256, maximum);
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        check(rejected, "Invalid maximum capacity was accepted");
    }
    Ring ring;
    ring.start(256);
    for (const std::uint32_t bytes : {241u, std::numeric_limits<std::uint32_t>::max()}) {
        bool rejected = false;
        try {
            ring.post(kGif, 0, 0, nullptr, bytes);
        } catch (const std::length_error &) {
            rejected = true;
        }
        check(rejected, "Oversized command did not fail before accessing its payload");
    }
    ring.post(kGif, 42, 0, nullptr, 0);
    Header header{};
    const std::uint8_t *payload = nullptr;
    check(ring.peek(header, payload) && header.arg0 == 42, "Rejected command changed queue contents");
    ring.pop(header);
    std::printf(
        "PASS: %u packet sizes/positions, including full-capacity wrapping commands; growth, held-reader data, allocation failure and bounds\n",
        cases);
}
