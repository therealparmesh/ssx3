#pragma once

#include <array>
#include <cstdint>
#include <cstring>

// MULA.x, MADDA.y, MADDA.z, MADD.w. The first pair loads over its
// multiplicand, and the final instruction leaves the destination W intact.
inline auto vu1_products() {
    constexpr unsigned full = 15u << 21, scale = 10u << 16, nop = 0x8000033Cu;
    constexpr std::uint32_t instructions[] = {
        full | (6u << 16) | 1u,
        full | scale | (6u << 11) | 0x1BCu,
        nop,
        full | scale | (7u << 11) | 0xBDu,
        nop,
        full | scale | (8u << 11) | 0xBEu,
        nop,
        (14u << 21) | scale | (9u << 11) | (11u << 6) | 0xBu,
        nop,
        0x400002FFu,
        nop,
        0x2FFu,
    };
    std::array<std::uint8_t, 16384> code{};
    std::memcpy(code.data(), instructions, sizeof instructions);
    return code;
}

// ADD.x produces zero. The ADD.w instructions paired with a branch and
// its delay slot replace the flags, but neither is visible to FMAND yet.
inline auto vu1_delayed_flags() {
    constexpr unsigned nop = 0x8000033Cu, add = (1u << 6) | 0x28u;
    constexpr std::uint32_t instructions[] = {
        nop,
        (8u << 21) | add,
        (0x28u << 25) | (4u << 11) | 6u,
        (1u << 21) | add, // IBEQ VI4, VI0, 64
        nop,
        (1u << 21) | add,
        nop,
        0x400002FFu,
        nop,
        0x2FFu,
        nop,
        0x2FFu,
        nop,
        0x2FFu,
        nop,
        0x2FFu,
        nop,
        0x2FFu,
        (0x1Au << 25) | (2u << 16) | (3u << 11),
        0x400002FFu, // FMAND VI2, VI3
        nop,
        0x2FFu,
    };
    std::array<std::uint8_t, 16384> code{};
    std::memcpy(code.data(), instructions, sizeof instructions);
    return code;
}
