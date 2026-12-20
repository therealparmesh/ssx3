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
    put(272, 0x800003BCu, 0x400002FFu);             // DIV keeps the continuation in the interpreter.
    return code;
}

// Reuse one subroutine at two call sites. Both calls consume and
// produce vector values across the call and the return.
inline auto vu0_routine_image() {
    std::array<std::uint8_t, 4096> code{};
    const auto put = [&](unsigned pc, unsigned lo = 0x8000033Cu, unsigned hi = 0x2FFu) {
        std::memcpy(code.data() + pc, &lo, 4);
        std::memcpy(code.data() + pc + 4, &hi, 4);
    };
    const auto mul = [](unsigned dst, unsigned a, unsigned b) { return (15u << 21) | (b << 16) | (a << 11) | (dst << 6) | 0x2au; };
    const auto add = [](unsigned dst, unsigned imm) { return (8u << 25) | (dst << 16) | (dst << 11) | imm; };
    const auto call = [](unsigned pc) { return (0x21u << 25) | (15u << 16) | ((-(pc / 8u + 1u)) & 0x7ffu); };
    put(0, add(4, 1), mul(3, 1, 2));
    put(8, (0x28u << 25) | (3u << 16) | 3u); // IBEQ to 40
    put(16, add(5, 2));
    put(24, add(6, 3));
    put(32);
    put(40, (0x24u << 25) | (15u << 11)); // JR
    put(48);
    put(256, call(256));
    put(264);
    put(272, 0x8000033Cu, mul(1, 3, 2));
    put(280, call(280));
    put(288, add(3, 1));
    put(296);
    put(304);
    put(312, 0x8000033Cu, mul(7, 3, 2) | 0x40000000u);
    put(320, add(5, 4));
    return code;
}

inline auto vu0_div_image() {
    std::array<std::uint8_t, 4096> code{};
    const auto put = [&](unsigned pc, unsigned lo = 0x8000033cu, unsigned hi = 0x2ffu) {
        std::memcpy(code.data() + pc, &lo, 4);
        std::memcpy(code.data() + pc + 4, &hi, 4);
    };
    for (unsigned i = 0; i < 168; i += 8) put(i);
    put(0, 0x800003bcu | (1u << 11) | (2u << 16));                      // DIV Q, VF1.x, VF2.x
    put(72, 0x8000033cu, (15u << 21) | (3u << 11) | (4u << 6) | 0x1cu); // MULq VF4, VF3, Q
    put(104, (0x28u << 25) | (1u << 16) | 5u);                          // IBEQ to 152
    put(112, (8u << 25) | (2u << 16) | 7u);
    put(120, (8u << 25) | (2u << 16) | 9u);
    put(152, 0x8000033cu, 0x400002ffu);
    return code;
}

// A taken IBEQ in the subroutine loops over PC 0, 8 and 16.
inline auto vu0_limit_image() {
    auto code = vu0_routine_image();
    constexpr std::uint32_t back = (0x28u << 25) | 0x7FEu;
    std::memcpy(code.data() + 8, &back, 4);
    return code;
}
