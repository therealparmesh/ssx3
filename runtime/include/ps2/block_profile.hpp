#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>

namespace ps2 {

// Instantiated only in the instrumented native translation. The EE thread
// owns all counters until shutdown, so a hit needs no call or atomic.
struct BlockProfile {
    std::uint32_t base;
    std::span<const std::uint64_t> hits;

    ~BlockProfile() {
        const auto *path = std::getenv("PS2_BLOCK_PROFILE");
        if (!path || !*path) return;
        auto *file = std::fopen(path, "w");
        if (!file) {
            std::perror(path);
            return;
        }
        for (std::size_t i = 0; i < hits.size(); ++i)
            if (hits[i]) std::fprintf(file, "%08X %llu\n", base + static_cast<unsigned>(i * 4), static_cast<unsigned long long>(hits[i]));
        if (std::fclose(file) != 0) std::perror(path);
    }
};

} // namespace ps2
