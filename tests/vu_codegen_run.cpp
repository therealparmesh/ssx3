#include "vu0_loop.hpp"
#include "ps2/vu_ops.hpp"
#include "ps2/warmup.hpp"

#include <array>
#include <cstdio>
#include <stdexcept>

void register_generated_vu();

namespace {
ps2::vu::ProgramFn program = nullptr;
unsigned preparations = 0, resumed = 0;
void observe() { ++preparations; }
void expect(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
void check_loop() {
    auto code = vu0_fixture(true);
    for (auto start : {255u, 65535u}) {
        for (bool wrap_store : {false, true}) {
            ps2::Vu0Regs r{};
            r.vf[0].w[3] = ps2::fp::kOne;
            unsigned src = wrap_store ? 8u : start, dst = wrap_store ? start : 8u;
            r.vi[4] = src;
            r.vi[7] = dst;
            std::array<std::uint8_t, 4096> mem{};
            for (unsigned i = 0; i < 48; ++i) mem[(16 * src + i) % mem.size()] = i + 1;
            auto expected = mem;
            for (unsigned i = 0; i < 48; ++i) expected[(16 * dst + i) % mem.size()] = i + 1;
            const auto fn = ps2::vu::match_generated_vu0(code.data(), 0);
            expect(fn, "Counted loop fell back");
            fn(r, mem.data());
            expect(mem == expected && !r.vi[3] && r.vi[4] == ((src + 3) & 65535u) && r.vi[7] == ((dst + 3) & 65535u) && r.tpc == 128,
                   "Counted loop corrupted memory, delay slot or exit state");
            code.back() ^= 1;
            expect(!ps2::vu::match_generated_vu0(code.data(), 0), "Modified image accepted");
            code.back() ^= 1;
        }
    }
}
void check_exit() {
    const auto code = vu0_fixture(false);
    for (unsigned value : {0u, 1u}) {
        ps2::Vu0Regs r{};
        r.vf[0].w[3] = ps2::fp::kOne;
        r.vi[1] = value;
        std::array<std::uint8_t, 4096> mem{};
        const auto fn = ps2::vu::match_generated_vu0(code.data(), 0);
        expect(fn, "Constant exit fell back");
        fn(r, mem.data());
        expect(r.vi[2] == 7 && r.vi[3] == (value ? 1 : 2) && r.tpc == (value ? 128 : 144), "Wrong conditional exit or delay slot");
    }
}
} // namespace

namespace ps2::vu {
void register_programs(const Program *programs, std::uint32_t count) {
    expect(count == 1, "Expected one generated VU fixture");
    program = programs[0].function;
}
void resume_vu0(std::uint32_t pc, unsigned executed) {
    expect(pc == 272 && executed == 18, "Wrong resume address or instruction budget");
    ++resumed;
}
void interpret(int, std::uint32_t) { throw std::runtime_error("Unexpected VU interpreter fallback"); }
} // namespace ps2::vu

int main() {
    try {
        ps2::warm_generated_code();
        register_generated_vu();
        ps2::register_code_warmup(nullptr);
        ps2::register_code_warmup(observe);
        ps2::register_code_warmup(observe);
        ps2::warm_generated_code();
        expect(preparations == 1, "Duplicate preparation callback ran twice");
        ps2::warm_generated_code(0);
        expect(preparations == 1, "Zero preparation passes invoked a callback");
        ps2::warm_generated_code(3);
        expect(preparations == 4, "Repeated preparation did not preserve callback registration");

        check_loop();
        check_exit();
        const auto call = vu0_call_image();
        const auto leaf = ps2::vu::match_generated_vu0(call.data(), 256);
        expect(leaf && !resumed, "Generated leaf missing or ran during warmup");
        ps2::Vu0Regs state{};
        state.vf[0].w[3] = ps2::fp::kOne;
        std::array<std::uint8_t, 4096> data{};
        leaf(state, data.data());
        expect(resumed == 1 && state.vi[1] == 42 && state.vi[15] == 34, "Leaf failed to commit registers before returning");
        ps2::Vu0Regs registers;
        std::memset(&registers, 0xA5, sizeof registers);
        std::array<std::uint8_t, sizeof registers> before;
        std::memcpy(before.data(), &registers, sizeof registers);
        program(registers, nullptr);
        expect(std::memcmp(before.data(), &registers, sizeof registers) == 0, "VU preparation changed guest registers or flags");

        registers = {};
        registers.vi[1] = 16;
        registers.vf[1].w[0] = 0x80000001u; // flush to negative zero
        registers.vf[1].w[1] = 0x7F800000u; // clamp to largest finite value
        registers.vf[1].w[2] = 0xBFC00000u;
        registers.vf[3].w[3] = 0x12345678u;
        std::array<std::uint8_t, 16384> memory{};
        program(registers, memory.data());
        std::uint32_t stored = 0;
        std::memcpy(&stored, memory.data(), sizeof stored);
        expect(registers.vi[2] == 23 && stored == 23 && registers.tpc == 32,
               "Preparation changed normal VU execution or its end-delay store");
        const auto &result = registers.vf[3];
        expect(result.w[0] == 0x80000000u && result.w[1] == 0x7F7FFFFFu && result.w[2] == 0xBFC00000u && result.w[3] == 0x12345678u,
               "MULw by VF00.w lost normalization, signed zero or the preserved lane");
        // Compare the generated SIMD path to the scalar reference, including
        // subnormals, overflow and non-finite input bit patterns.
        std::uint32_t seed = 731;
        const auto next = [&] { return seed = seed * 1664525u + 1013904223u; };
        for (int sample = 0; sample < 8192; ++sample) {
            auto &a = registers.vf[4];
            auto &b = registers.vf[5];
            for (int i = 0; i < 4; ++i) {
                a.w[i] = next();
                b.w[i] = next();
            }
            registers.acc.w[3] = next();
            const auto original = a;
            const auto w = registers.acc.w[3];
            program(registers, memory.data());
            for (int i = 0; i < 3; ++i) {
                const int j = (i + 1) % 3, k = (i + 2) % 3;
                const auto product = ps2::vuops::mul(original.w[j], b.w[k]);
                expect(registers.acc.w[i] == product, "OPMULA lane or normalization mismatch");
                expect(a.w[i] == ps2::vuops::msub(product, b.w[j], original.w[k]), "OPMSUB lane or normalization mismatch");
            }
            expect(a.w[3] == original.w[3] && registers.acc.w[3] == w, "Outer product modified W");
        }
        std::puts("Generated VU preparation and normal execution passed");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
