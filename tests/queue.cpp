#include "gs/queue.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>

// Queue correctness must not depend on unused backing storage being zero.
void *operator new[](std::size_t size) {
    void *data = std::malloc(size ? size : 1);
    if (!data) throw std::bad_alloc();
    std::memset(data, 0xA5, size);
    return data;
}
void operator delete[](void *data) noexcept { std::free(data); }
void operator delete[](void *data, std::size_t) noexcept { std::free(data); }

using ps2::gs::queue::Header;
using ps2::gs::queue::Ring;
using namespace std::chrono_literals;

namespace {
void check(bool ok, const char *message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::abort();
    }
}
bool await(const std::atomic<bool> &flag, std::chrono::milliseconds limit = 500ms) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!flag.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    return flag.load();
}
void sleeping_consumer(bool wake_only) {
    Ring q;
    q.start(256);
    std::atomic<bool> entering{false}, done{false};
    std::thread consumer([&] {
        entering.store(true);
        q.wait_for_work(1000);
        done.store(true);
    });
    check(await(entering), "Consumer did not start");
    std::this_thread::sleep_for(10ms);
    check(!done.load(), "Consumer did not wait on the empty ring");
    if (wake_only)
        q.wake();
    else
        q.post(ps2::gs::queue::kGif, 0x1234, 0, nullptr, 0);
    check(await(done), "Sleeping consumer missed its notification");
    consumer.join();
    Header h{};
    const std::uint8_t *data = nullptr;
    check(q.peek(h, data) == !wake_only, "Explicit wake changed queue contents");
    if (!wake_only) {
        check(h.arg0 == 0x1234 && h.bytes == 0, "Wake lost the command");
        q.pop(h);
    }
}
void sleeping_producer() {
    Ring q;
    q.start(256);
    std::array<std::uint8_t, 48> payload{};
    for (unsigned i = 0; i < 4; ++i) q.post(ps2::gs::queue::kGif, i, 0, payload.data(), payload.size());
    std::atomic<bool> entering{false}, done{false};
    std::thread producer([&] {
        entering.store(true);
        q.post(ps2::gs::queue::kGif, 4, 0, payload.data(), payload.size());
        done.store(true);
    });
    check(await(entering), "Producer did not start");
    std::this_thread::sleep_for(10ms);
    check(!done.load(), "Full ring did not block the producer");
    Header h{};
    const std::uint8_t *data = nullptr;
    check(q.peek(h, data) && h.arg0 == 0, "Full ring lost its first command");
    q.pop(h);
    check(await(done), "Sleeping producer missed freed space");
    producer.join();
    for (unsigned i = 1; i <= 4; ++i) {
        check(q.peek(h, data) && h.arg0 == i && h.bytes == 48, "Full-ring wake reordered commands");
        q.pop(h);
    }
    check(!q.peek(h, data), "Full-ring wake duplicated a command");
}
void pipeline(std::size_t capacity_a, std::size_t capacity_b, unsigned count) {
    Ring a, b;
    a.start(capacity_a);
    b.start(capacity_b);
    const unsigned limit = 32;
    const auto bytes = [](unsigned i) { return i % 7 == 0 ? 0 : (i * 13) % (limit + 1); };
    const auto value = [](unsigned i, unsigned j) { return static_cast<std::uint8_t>(i * 17 + j * 29); };
    const auto consume = [&](Ring &in, Ring *out) {
        for (unsigned i = 0; i < count; ++i) {
            Header h{};
            const std::uint8_t *data = nullptr;
            while (!in.peek(h, data)) in.wait_for_work(100);
            check(h.type == ps2::gs::queue::kGif && h.arg0 == i && h.arg1 == (i ^ 0xA51234u) && h.bytes == bytes(i),
                  "Pipeline lost or reordered a header");
            for (unsigned j = 0; j < h.bytes; ++j) check(data[j] == value(i, j), "Pipeline published or reused incomplete payload");
            if (out) out->post(static_cast<ps2::gs::queue::Type>(h.type), h.arg0, h.arg1, data, h.bytes);
            in.pop(h);
        }
    };
    std::thread middle([&] { consume(a, &b); }), sink([&] { consume(b, nullptr); });
    for (unsigned i = 0; i < count; ++i) {
        std::array<std::uint8_t, limit> data{};
        for (unsigned j = 0; j < bytes(i); ++j) data[j] = value(i, j);
        a.post(ps2::gs::queue::kGif, i, i ^ 0xA51234u, data.data(), bytes(i));
        data.fill(0xCD); // Publication must copy before returning to the producer.
        if (i % 4096 == 0) std::this_thread::yield();
    }
    middle.join();
    sink.join();
    Header h{};
    const std::uint8_t *data = nullptr;
    check(!a.peek(h, data) && !b.peek(h, data), "Drained pipeline replayed data");
}
} // namespace

int main() {
    std::atomic<bool> finished{false};
    std::thread watchdog([&] {
        const auto deadline = std::chrono::steady_clock::now() + 15s;
        while (!finished.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(10ms);
        check(finished.load(), "Queue progress timed out");
    });
    for (int i = 0; i < 8; ++i) {
        sleeping_consumer(false);
        sleeping_consumer(true);
        sleeping_producer();
    }
    pipeline(256, 272, 50000);
    pipeline(4096, 8192, 100000);
    pipeline(65536, 65520, 100000);
    finished.store(true);
    watchdog.join();
    std::puts(
        "PASS: 500000 ordered pipeline packets, copied payloads, zero lengths, wrapping, non-power-of-two capacities, blocked producers/consumers and explicit wakes");
}
