#include "queue.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/threading.h>
#elif defined(__linux__)
#include <ctime>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#else
#include <chrono>
#include <thread>
#endif

namespace ps2::gs::queue {

namespace {

constexpr std::uint64_t align16(std::uint64_t n) { return (n + 15) & ~15ull; }

// Zero means no waiter. The low 31 bits identify the progress value the
// waiter observed. Aliasing after 2^31 publications can only add a wake.
// The full counter remains the futex predicate, including across wrap.
constexpr std::uint32_t wait_token(std::uint32_t seen) { return seen | 0x80000000u; }

#ifdef __EMSCRIPTEN__
// Set on the runtime thread before either producer starts.
bool g_batch_render_wakes = false;
constexpr bool defer_render_wake(Type type, std::uint64_t begin, std::uint64_t end) {
    constexpr std::uint64_t batch = 256u << 10;
    return type == kGif && begin / batch == end / batch;
}

static_assert(defer_render_wake(kGif, 0, 16));
static_assert(!defer_render_wake(kGif, 262128, 262144));
static_assert(!defer_render_wake(kGif, 32, 524320));
static_assert(!defer_render_wake(kPresent, 0, 16) && !defer_render_wake(kDownload, 0, 16));
#endif

Ring g_render, g_vu;
thread_local Role g_role = Role::Emulation;
#if defined(__EMSCRIPTEN__) && defined(PS2_RENDER_PROXY_WAKE)
std::atomic<int> g_render_proxy_policy{-1};
#endif

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
void futex_wait(std::atomic<std::uint32_t> &word, std::uint32_t seen, int timeout_ms) {
    timespec limit{timeout_ms / 1000, static_cast<long>(timeout_ms % 1000) * 1000000L};
    syscall(SYS_futex, reinterpret_cast<std::uint32_t *>(&word), FUTEX_WAIT_PRIVATE, seen, timeout_ms < 0 ? nullptr : &limit, nullptr, 0);
}

void futex_wake(std::atomic<std::uint32_t> &word) {
    syscall(SYS_futex, reinterpret_cast<std::uint32_t *>(&word), FUTEX_WAKE_PRIVATE, INT_MAX, nullptr, nullptr, 0);
}
#endif

} // namespace

#ifdef __EMSCRIPTEN__
#ifdef PS2_RENDER_PROXY_WAKE
EM_JS(int, ps2_render_proxy_enabled, (), { return Module.yieldForBufferedFrames ? 1 : 0; });
#endif
EM_ASYNC_JS(void, ps2_wait_async, (std::atomic<std::uint32_t> *word, std::uint32_t seen, int timeout_ms), {
    const result = Atomics.waitAsync(HEAP32, word >> 2, seen, timeout_ms);
    if (result.async) await new Promise((resolve) => {
        let finished = false, refresh = 0;
        const finish = () => {
            if (finished) return;
            finished = true;
            cancelAnimationFrame(refresh);
            if (wake && Module.renderWorkWake === wake) Module.renderWorkWake = undefined;
            resolve();
        };
        const wake = Module.yieldForBufferedFrames ? address => {
            if ((address >>> 0) === (word >>> 0) &&
                (Atomics.load(HEAP32, word >> 2) >>> 0) !== (seen >>> 0)) finish();
        } : undefined;
        if (wake) Module.renderWorkWake = wake;
        const check = () => {
            if (finished) return;
            // A worker can post work while the browser delays the wait's
            // promise until its timeout. Observe the shared predicate at the
            // refresh too, before that delay drains the presentation queue.
            if ((Atomics.load(HEAP32, word >> 2) >>> 0) !== (seen >>> 0)) finish();
            else refresh = requestAnimationFrame(check);
        };
        refresh = requestAnimationFrame(check);
        result.value.then(finish);
    });
});

#ifdef PS2_RENDER_PROXY_WAKE
void post_render_wake(std::atomic<std::uint32_t> *word) {
    if (g_render_proxy_policy.load(std::memory_order_acquire) != 1) return;
    // A browser may defer the waitAsync promise past the next presentation.
    // Post a separate wake when the producer actually makes work available.
    MAIN_THREAD_ASYNC_EM_ASM({
        const wake = Module.renderWorkWake;
        if (wake) wake($0);
    }, word);
}
#endif
#endif

void wait(std::atomic<std::uint32_t> &value, std::uint32_t seen) {
#ifdef __EMSCRIPTEN__
    emscripten_futex_wait(&value, seen, INFINITY);
#elif defined(__linux__)
    futex_wait(value, seen, -1);
#else
    value.wait(seen);
#endif
}

void notify(std::atomic<std::uint32_t> &value) {
#ifdef __EMSCRIPTEN__
    emscripten_futex_wake(&value, INT_MAX);
#elif defined(__linux__)
    futex_wake(value);
#else
    value.notify_all();
#endif
}

Ring &render() { return g_render; }
Ring &vu() { return g_vu; }
Role &role() { return g_role; }

Ring &outbox() {
    if (g_role == Role::Emulation && g_vu.active()) return g_vu;
    return g_render;
}

bool active() { return g_render.active(); }
bool vu_active() { return g_vu.active(); }

void post(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes) {
    outbox().post(type, arg0, arg1, data, bytes);
}

void Ring::start(std::size_t capacity, std::size_t maximum) {
    if (capacity < sizeof(Header) || capacity % 16) {
#ifdef __cpp_exceptions
        throw std::invalid_argument("GS queue capacity must hold aligned headers");
#else
        std::fprintf(stderr, "[queue] GS queue capacity must hold aligned headers\n");
        std::abort();
#endif
    }
    if (!maximum) maximum = capacity;
    if (maximum < capacity || maximum % 16) {
#ifdef __cpp_exceptions
        throw std::invalid_argument("GS queue maximum must hold the initial capacity");
#else
        std::fprintf(stderr, "[queue] GS queue maximum must hold the initial capacity\n");
        std::abort();
#endif
    }
    // Each header and payload is written before head_ publishes it.
    reader_ = std::make_unique<Segment>(capacity);
    writer_ = reader_.get();
    maximum_ = maximum;
#ifdef __EMSCRIPTEN__
    if (this == &g_render) g_batch_render_wakes = EM_ASM_INT({ return Module.batchRenderWakes ? 1 : 0; });
#endif
    capacity_.store(capacity, std::memory_order_release);
}

std::uint64_t Ring::grow_for(std::uint64_t need, std::uint64_t head) {
    if (need > maximum_) {
#ifdef __cpp_exceptions
        throw std::length_error("GS queue command exceeds capacity");
#else
        std::fprintf(stderr, "[queue] GS queue command exceeds capacity\n");
        std::abort();
#endif
    }
    // pop() releases the consumer's final pointer before publishing tail_.
    // Empty peek() never reads the buffer/capacity. The next head_ release
    // publishes the replacement to the consumer without resetting positions.
    for (;;) {
        const std::uint32_t seen = freed_.load(std::memory_order_acquire);
        if (tail_.load(std::memory_order_acquire) == head) break;
        producer_waiting_.store(wait_token(seen));
        if (tail_.load() != head) wait(freed_, seen);
        producer_waiting_.store(0);
    }
    std::uint64_t next = capacity_.load(std::memory_order_relaxed);
    while (next < need) next = next > maximum_ / 2 ? maximum_ : next * 2;
    // Allocate before replacing: failure leaves the original empty ring usable.
    writer_->bytes = std::make_unique_for_overwrite<std::uint8_t[]>(next);
    capacity_.store(next, std::memory_order_relaxed);
    return next;
}

// Production segments are powers of two. Keep arbitrary aligned test and
// custom capacities valid without a 64-bit remainder on every hot packet.
static std::uint64_t ring_offset(std::uint64_t cursor, std::uint64_t capacity) {
    const auto mask = capacity - 1;
    return (capacity & mask) == 0 ? cursor & mask : cursor % capacity;
}

void Ring::post(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes) {
    const std::uint64_t need = sizeof(Header) + align16(bytes);
    std::uint64_t head = head_.load(std::memory_order_relaxed);
    std::uint64_t capacity = capacity_.load(std::memory_order_relaxed);
    if (need > capacity) {
#ifdef __EMSCRIPTEN__
        wake(); // Drain any deferred packets before waiting for an empty ring.
#endif
        capacity = grow_for(need, head);
    }
#ifdef __EMSCRIPTEN__
    const auto start = head;
#endif
    std::uint8_t *at;
    for (;;) {
        const std::uint64_t pos = ring_offset(head, capacity);
        const std::uint64_t pad = pos + need > capacity ? capacity - pos : 0;
        const bool split = pad && pad + need > capacity;
        const std::uint64_t reservation = pad + (split ? 0 : need);
        // A stale tail only underestimates free space. Refresh it when the
        // current reservation (including wrap padding) would exceed it.
        if (head + reservation - acquired_tail_ >= capacity) {
            const auto tail = tail_.load(std::memory_order_acquire);
            // Until the reader crosses the link, this segment starts empty.
            if (tail > acquired_tail_) acquired_tail_ = tail;
            if (backlog_ && head + reservation - acquired_tail_ >= capacity && head - acquired_tail_ < capacity && head - tail < backlog_ &&
                reservation < capacity) {
                // One aligned header links the next segment. Publish the
                // link and its first packet together with the head release.
                // The consumer keeps exclusive ownership of older storage.
                writer_->next = std::make_unique<Segment>(capacity);
                const Header link{kWrap, 0, 1, 0};
                std::memcpy(writer_->bytes.get() + pos, &link, sizeof link);
                writer_ = writer_->next.get();
                head += capacity - pos;
                acquired_tail_ = head;
                at = writer_->bytes.get();
                break;
            }
        }
        if (head + reservation - acquired_tail_ <= capacity) {
            if (pad) {
                const Header wrap{kWrap, 0, 0, 0};
                std::memcpy(writer_->bytes.get() + pos, &wrap, sizeof wrap);
                head += pad;
                if (split) {
                    // Only oversized combinations need a separate wake. Small
                    // packets can publish padding and data together as before.
                    head_.store(head, std::memory_order_release);
                    wake();
                    continue;
                }
            }
            at = writer_->bytes.get() + (pad ? 0 : pos);
            break;
        }
        const std::uint32_t seen = freed_.load(std::memory_order_acquire);
        producer_waiting_.store(wait_token(seen));
        if (head + reservation - tail_.load() > capacity) {
#ifdef __EMSCRIPTEN__
            wake();
#endif
            wait(freed_, seen);
        }
        producer_waiting_.store(0);
    }
    const Header h{type, bytes, arg0, arg1};
    std::memcpy(at, &h, sizeof h);
#if defined(__EMSCRIPTEN__) && defined(__wasm_simd128__)
    // Small quadword packets are common. Keep their copies in Wasm rather
    // than entering the browser's general memory.copy implementation.
    if (bytes <= 256 && (bytes & 15u) == 0) {
        for (std::uint32_t offset = 0; offset < bytes; offset += 16)
            __builtin_memcpy_inline(at + sizeof h + offset, static_cast<const std::uint8_t *>(data) + offset, 16);
    } else
#endif
        if (bytes)
        std::memcpy(at + sizeof h, data, bytes);
    // Pair the sequentially consistent cursor store and waiter probe with
    // wait_for_work's flag store and cursor recheck. If we miss its flag,
    // it must see the packet. Only a possible sleeper needs a futex update.
    head_.store(head + need);
#ifdef __EMSCRIPTEN__
    // Publish each packet for an active renderer. A sleeping renderer only
    // needs one wake per 256 KiB of consecutive GIF traffic. Control packets
    // (including downloads and presents) always flush the pending wake.
    if (g_batch_render_wakes && this == &g_render && defer_render_wake(type, start, head + need)) return;
#endif
    if (!consumer_waiting_.load()) return;
    const auto previous = posted_.fetch_add(1);
    // Only the first publication after the observed counter needs to wake
    // this wait. A late publisher must never disarm a subsequent wait.
    if (consumer_waiting_.load() == wait_token(previous)) {
        notify(posted_);
#if defined(__EMSCRIPTEN__) && defined(PS2_RENDER_PROXY_WAKE)
        if (this == &g_render) post_render_wake(&posted_);
#endif
    }
}

bool Ring::peek(Header &header, const std::uint8_t *&payload) {
    std::uint64_t tail = tail_.load(std::memory_order_relaxed);
    for (;;) {
        if (tail == acquired_head_) {
            acquired_head_ = head_.load(std::memory_order_acquire);
            if (tail == acquired_head_) return false;
        }
        const std::uint64_t capacity = capacity_.load(std::memory_order_relaxed);
        const std::uint64_t pos = ring_offset(tail, capacity);
        std::memcpy(&header, reader_->bytes.get() + pos, sizeof header);
        if (header.type != kWrap) {
            payload = reader_->bytes.get() + pos + sizeof header;
            return true;
        }
        if (header.arg0) {
            auto next = std::move(reader_->next);
            reader_ = std::move(next);
        }
        tail += capacity - pos;
        release_tail(tail);
    }
}

void Ring::pop(const Header &header) { release_tail(tail_.load(std::memory_order_relaxed) + sizeof(Header) + align16(header.bytes)); }

void Ring::release_tail(std::uint64_t tail) {
    // The producer also rechecks the cursor after registering its wait,
    // both when reserving space and when draining the ring for growth.
    tail_.store(tail);
    if (!producer_waiting_.load()) return;
    const auto previous = freed_.fetch_add(1);
    if (producer_waiting_.load() == wait_token(previous)) notify(freed_);
}

void Ring::wake() {
    const auto previous = posted_.fetch_add(1);
    if (consumer_waiting_.load() == wait_token(previous)) {
        notify(posted_);
#if defined(__EMSCRIPTEN__) && defined(PS2_RENDER_PROXY_WAKE)
        if (this == &g_render) post_render_wake(&posted_);
#endif
    }
}

void Ring::wait_for_work(int timeout_ms) {
    const std::uint32_t seen = posted_.load();
    consumer_waiting_.store(wait_token(seen));
    if (head_.load() != tail_.load()) {
        consumer_waiting_.store(0);
        return;
    }
#ifdef __EMSCRIPTEN__
    // The rendering runtime can own an OffscreenCanvas in a dedicated worker.
    // Its event loop must remain available for presentation and GPU promises.
    // Synchronous EE/VU pthreads keep their native futex wait below.
    if (emscripten_is_main_runtime_thread()) {
#ifdef PS2_RENDER_PROXY_WAKE
        if (g_render_proxy_policy.load(std::memory_order_relaxed) < 0)
            g_render_proxy_policy.store(ps2_render_proxy_enabled(), std::memory_order_release);
#endif
        ps2_wait_async(&posted_, seen, timeout_ms);
    } else
        emscripten_futex_wait(&posted_, seen, timeout_ms);
#elif defined(__linux__)
    futex_wait(posted_, seen, timeout_ms);
#else
    (void)seen;
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeout_ms, 1)));
#endif
    consumer_waiting_.store(0);
}

} // namespace ps2::gs::queue
