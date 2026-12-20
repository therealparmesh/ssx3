#include "vu_jit_web.hpp"
#include "ps2/vu_ops.hpp"
#include "vu1_programs.hpp"

#include <array>
#include <cstring>
#include <emscripten.h>
#include <thread>

namespace {
unsigned interpreted = 0;
}

namespace ps2::vu {
void interpret(int, std::uint32_t) { ++interpreted; }
void kick(int, std::uint32_t) {}
std::uint32_t top() { return 0; }
std::uint32_t itop() { return 0; }
} // namespace ps2::vu

// No game data: an unseen microprogram must compile, link all runtime helpers,
// execute integer arithmetic and perform its store in the end-delay slot.
extern "C" EMSCRIPTEN_KEEPALIVE int run_vu_jit_fixture() {
    std::array<std::uint8_t, 16384> code{}, memory{};
    const std::uint32_t instructions[] = {
        (0x08u << 25) | (2u << 16) | (1u << 11) | 7u,
        0x400002FFu,
        (0x05u << 25) | (8u << 21) | (2u << 16),
        0x000002FFu,
    };
    std::memcpy(code.data(), instructions, sizeof instructions);
    const auto program = ps2::vu::jit::compile(code.data(), 0);
    if (!program) return 1;
    ps2::Vu0Regs registers{};
    registers.vi[1] = 16;
    program(registers, memory.data());
    std::uint32_t stored = 0;
    std::memcpy(&stored, memory.data(), sizeof stored);
    if (registers.vi[2] != 23 || stored != 23 || registers.tpc != 16) return 2;
    const auto flags = vu1_delayed_flags();
    const auto branch = ps2::vu::jit::compile(flags.data(), 0);
    if (!branch) return 4;
    registers = {};
    registers.vf[0].w[3] = ps2::fp::kOne;
    registers.vi[3] = 0xFFFFu;
    branch(registers, memory.data());
    if (registers.vi[2] != 8 || registers.tpc != 88) return 5;

    // Dynamic VU programs must use the same Q arithmetic as recorded ones.
    // Cover rounding, negative square roots, signed zero and flushed inputs.
    constexpr std::uint32_t inputs[][2] = {
        {0x3F800000u, 0x40400000u}, {0xBF800000u, 0xC0000000u}, {0x80000000u, 0x40400000u},
        {0xBF800000u, 0x00000000u}, {0x3F800000u, 0x80000001u}, {0x7FFFFFFFu, 0x40000000u},
    };
    for (unsigned op = 0; op < 3; ++op) {
        const std::uint32_t arithmetic[] = {
            0x800003BCu | (1u << 11) | (2u << 16) | op,
            0x400002FFu, // DIV, SQRT, RSQRT
            0x8000033Cu,
            0x2FFu,
        };
        std::memcpy(code.data(), arithmetic, sizeof arithmetic);
        const auto calculate = ps2::vu::jit::compile(code.data(), 0);
        if (!calculate) return 6;
        for (const auto &[s, t] : inputs) {
            registers = {};
            registers.vf[1].w[0] = s;
            registers.vf[2].w[0] = t;
            registers.status = 0x30u;
            auto expected = registers;
            if (op == 0) ps2::vu::div(expected, s, t);
            if (op == 1) ps2::vu::sqrt(expected, t);
            if (op == 2) ps2::vu::rsqrt(expected, s, t);
            calculate(registers, memory.data());
            if (registers.q != expected.q || registers.status != expected.status) return 7 + op;
        }
    }
    return interpreted ? 3 : 0;
}

extern "C" EMSCRIPTEN_KEEPALIVE int run_vu_jit_worker_fixture() {
    int result = -1;
    std::thread worker([&] { result = run_vu_jit_fixture(); });
    worker.join();
    return result;
}
