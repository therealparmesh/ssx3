#include "gs/gpu/recovery_log.hpp"

#include <array>
#include <cstdio>

int main() {
    // Small pages force boundary crossings for data, parameters and cache
    // undo records. Compare every possible retained suffix with a flat log.
    using Word = std::uint32_t;
    constexpr unsigned capacity = 80;
    ps2::gs::gpu::RecoveryLog<capacity, 8> log;
    std::array<Word, capacity> expected{}, actual{}, cache{};
    for (unsigned cut = 0; cut <= capacity; ++cut) {
        for (unsigned i = 0; i < capacity; ++i) expected[i] = i + 1000 * cut;
        log.write(0, expected.data(), 7);
        log.write(7, expected.data() + 7, 9);
        log.write(16, expected.data() + 16, capacity - 16);
        log.discard(cut, capacity);
        std::rotate(expected.begin(), expected.begin() + cut, expected.end());
        log.write(capacity - cut, expected.data() + capacity - cut, cut);
        log.read(0, actual.data(), capacity);
        if (actual != expected) return 1;
        cache.fill(0xdeadbeef);
        auto original = cache;
        for (unsigned offset : {3u, 7u, 21u}) {
            log.exchange(offset, cache.data(), 51);
            std::swap_ranges(expected.begin() + offset, expected.begin() + offset + 51, original.begin());
            if (cache != original) return 2;
        }
        log.read(0, actual.data(), capacity);
        if (actual != expected) return 3;
    }
    log.discard(capacity, capacity);
    log.write(0, nullptr, 0);
    log.write(0, expected.data(), capacity);
    log.read(0, actual.data(), capacity);
    if (actual != expected) return 4;
    std::puts("PASS: checkpoint suffix, page reuse, record boundaries and reverse cache updates");
}
