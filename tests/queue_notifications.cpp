// The driver inserts actual queue methods between this prelude and the test.
// BEGIN PRELUDE
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

std::atomic<bool> firstPublished{false}, waiterReady{false}, firstReturned{false}, waitArmed{false};
std::atomic<unsigned> popOrdinal{0};
std::mutex testMutex;
std::condition_variable notification;
unsigned notificationGeneration = 0;
bool timedOut = false;

void afterFirstPublication() {
    firstPublished.store(true);
    while (!waiterReady.load()) std::this_thread::yield();
}
void beforeWait() {
    waiterReady.store(true);
    while (!firstReturned.load()) std::this_thread::yield();
}
void testWait(std::atomic<unsigned> &word, unsigned seen, int timeout) {
    std::unique_lock lock(testMutex);
    if (word.load() != seen) return;
    const auto generation = notificationGeneration;
    waitArmed.store(true);
    // Like a futex, test the word before blocking. A later store alone does
    // not wake the sleeper. Notify takes this mutex, so the second actor can
    // only deliver a notification after wait_for has released it.
    timedOut = !notification.wait_for(lock, std::chrono::milliseconds(timeout < 0 ? 200 : timeout),
                                      [&] { return notificationGeneration != generation; });
}
void testNotify() {
    std::lock_guard lock(testMutex);
    ++notificationGeneration;
    notification.notify_all();
}
// END PRELUDE

// BEGIN TEST
int main() {
    using namespace ps2::gs::queue;
    Ring q;
    q.start(256);
    Header h{};
    const std::uint8_t *data = nullptr;
#if TEST_PRODUCER
    std::uint8_t payload[48]{};
    for (unsigned i = 0; i < 4; ++i) q.post(kGif, i, 0, payload, sizeof payload);
    std::thread consumer([&] {
        Header header{};
        const std::uint8_t *bytes = nullptr;
#if TEST_EARLY
        while (!waiterReady.load()) std::this_thread::yield();
#endif
        if (!q.peek(header, bytes) || header.arg0 != 0) std::abort();
        q.pop(header); // Delayed after publishing the first freed counter.
#if TEST_BURST
        for (unsigned i = 1; i < 4; ++i) {
            if (!q.peek(header, bytes) || header.arg0 != i) std::abort();
            q.pop(header);
        }
#endif
        firstReturned.store(true);
#if !TEST_EARLY
        while (!waitArmed.load()) std::this_thread::yield();
        if (!q.peek(header, bytes) || header.arg0 != 1) std::abort();
        q.pop(header); // Must wake the new producer wait.
#endif
    });
#if !TEST_EARLY
    while (!firstPublished.load()) std::this_thread::yield();
    q.post(kGif, 4, 0, payload, sizeof payload); // Consume the first freed slot.
    q.post(kGif, 5, 0, payload, sizeof payload); // Wait on a full queue again.
#else
    q.post(kGif, 4, 0, payload, sizeof payload); // Space arrives before the futex check.
#endif
    consumer.join();
    bool valid = true;
    const unsigned first = TEST_BURST ? 4 : TEST_EARLY ? 1 : 2;
    for (unsigned i = first; i < (TEST_BURST ? 5 : first + 4); ++i) {
        valid = valid && q.peek(h, data) && h.arg0 == i;
        if (valid) q.pop(h);
    }
#else
    std::thread producer([&] {
#if TEST_EARLY
        while (!waiterReady.load()) std::this_thread::yield();
#endif
        q.post(kGif, 1, 0, nullptr, 0); // Delayed after publishing the counter.
#if TEST_BURST
        for (unsigned i = 2; i <= 12; ++i) q.post(kGif, i, 0, nullptr, 0);
        q.wake();
#endif
        firstReturned.store(true);
#if !TEST_EARLY
        while (!waitArmed.load()) std::this_thread::yield();
        q.post(kGif, 2, 0, nullptr, 0); // Must wake the new consumer wait.
#endif
    });
#if !TEST_EARLY
    while (!firstPublished.load()) std::this_thread::yield();
    if (!q.peek(h, data) || h.arg0 != 1) std::abort();
    q.pop(h);
#endif
    q.wait_for_work(200);
    producer.join();
    bool valid = q.peek(h, data) && h.arg0 == (TEST_EARLY ? 1u : 2u);
#if TEST_BURST
    for (unsigned i = 1; i <= 12; ++i) {
        if (!q.peek(h, data) || h.arg0 != i) std::abort();
        q.pop(h);
    }
    valid = valid && !q.peek(h, data);
#endif
#endif
    std::printf("{\"timedOut\":%s,\"contentsCorrect\":%s,\"notifications\":%u}\n", timedOut ? "true" : "false", valid ? "true" : "false",
                notificationGeneration);
    return timedOut || !valid ? 1 : 0;
}
// END TEST
