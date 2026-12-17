#pragma once

#include <array>
#include <cstdint>
#include <cstring>

// Use two synthetic programs so the dispatch guard must distinguish
// code images with the same entry address.
inline auto vu0_fixture(bool loop) {
    std::array<std::uint8_t, 4096> code{};
    const auto put = [&](unsigned pc, std::uint32_t lo, std::uint32_t hi = 0x2FFu) {
        std::memcpy(code.data() + pc, &lo, 4);
        std::memcpy(code.data() + pc + 4, &hi, 4);
    };
    for (unsigned pc = 0; pc < 128; pc += 8) put(pc, 0x8000033Cu);
    if (loop) {
        // Copy three quadwords from VI4 to VI7, including the store in
        // the branch delay slot. Both pointers can wrap independently.
        put(0, (8u << 25) | (3u << 16) | 3u); // IADDIU VI3, VI0, 3
        put(8, 0x81FC237Cu);                  // LQI VF28, (VI4++)
        put(80, (9u << 25) | (3u << 16) | (3u << 11) | 1u);
        put(96, (0x2Du << 25) | (3u << 11) | 0x7F4u); // IBGTZ VI3, 8
        put(104, 0x81E7E37Du);                        // SQI VF28, (VI7++)
    } else {
        put(0, (0x28u << 25) | (1u << 11) | 15u); // IBEQ VI1, VI0, 128
        put(8, (8u << 25) | (2u << 16) | 7u);     // branch delay slot
        put(120, (8u << 25) | (3u << 16) | 1u);
        put(128, 0x8000033Cu, 0x400002FFu);
        put(136, (8u << 25) | (3u << 16) | 2u);
    }
    put(112, 0x8000033Cu, 0x400002FFu);
    return code;
}

// A fixed call to PC 0, followed by an interpreter continuation at PC 272.
inline auto vu0_call_image() {
    std::array<std::uint8_t, 4096> code{};
    const auto put = [&](unsigned pc, std::uint32_t lo, std::uint32_t hi = 0x2FFu) {
        std::memcpy(code.data() + pc, &lo, 4);
        std::memcpy(code.data() + pc + 4, &hi, 4);
    };
    for (unsigned pc = 0; pc < 288; pc += 8) put(pc, 0x8000033Cu);
    put(0, (8u << 25) | (1u << 16) | 42u);
    put(112, (0x24u << 25) | (15u << 11));          // JR VI15
    put(256, (0x21u << 25) | (15u << 16) | 0x7DFu); // BAL VI15, 0
    put(272, 0x8000033Cu, 0x400002FFu);
    return code;
}
