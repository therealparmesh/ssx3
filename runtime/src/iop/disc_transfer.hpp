#pragma once

#include "iop.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace ps2::iop::kernel {

// A contiguous transfer can use guest RAM as the reader's destination.
// disc::read pads short reads. A closed disc leaves the output untouched,
// so preserve the zeroes previously supplied by the temporary vector.
inline void read_contiguous(std::uint32_t sector, std::uint32_t count, std::uint8_t *out) {
    if (!disc::read(sector, count, out)) std::memset(out, 0, static_cast<std::size_t>(count) * disc::kSector);
}

inline void read_to_iop(std::uint32_t sector, std::uint32_t count, std::uint32_t dst) {
    const auto p = phys(dst);
    const auto at = p & (kRamSize - 1);
    if (is_ram(p) && count <= (kRamSize - at) / disc::kSector) {
        read_contiguous(sector, count, g_ram + at);
        return;
    }
    // Mirrored RAM boundaries and hardware writes require address decoding.
    std::vector<std::uint8_t> data(static_cast<std::size_t>(count) * disc::kSector);
    disc::read(sector, count, data.data());
    for (std::size_t i = 0; i < data.size(); ++i) write8(dst + static_cast<std::uint32_t>(i), data[i]);
}

inline void read_to_ee(std::uint32_t sector, std::uint32_t count, std::uint32_t dst) {
    const auto at = dst & (ps2::kRamSize - 1);
    const auto remaining = ps2::kRamSize - at;
    const auto bytes = static_cast<std::size_t>(count) * disc::kSector;
    if (count <= remaining / disc::kSector) {
        read_contiguous(sector, count, ps2::g_ram + at);
    } else {
        // EE transfers clip at the end of RAM, without wrapping to address zero.
        std::vector<std::uint8_t> data(bytes);
        disc::read(sector, count, data.data());
        std::memcpy(ps2::g_ram + at, data.data(), std::min<std::size_t>(bytes, remaining));
    }
    ps2::watch_span(at, static_cast<std::uint32_t>(std::min<std::size_t>(bytes, remaining)), "cdvd:read");
}

} // namespace ps2::iop::kernel
