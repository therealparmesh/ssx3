#include "vu0_loop.hpp"
#include "vu1_programs.hpp"
#include "ps2/vu_ops.hpp"
#include "ps2/warmup.hpp"

#include <array>
#include <cstdio>
#include <stdexcept>

void register_generated_vu();

namespace {
ps2::vu::ProgramFn program = nullptr;
ps2::vu::ProgramFn products = nullptr;
ps2::vu::ProgramFn delayed_flags = nullptr;
unsigned preparations = 0, resumed = 0, exhausted = 0;
unsigned batch_calls = 0, batch_passes = 0;
void observe() { ++preparations; }
void observe_batch(unsigned count) {
    ++batch_calls;
    batch_passes += count;
}
void expect(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
void check_products() {
    using namespace ps2::vuops;
    std::array<std::uint8_t, 16384> mem{};
    std::memset(mem.data() + 16, 0x5A, 16);
    constexpr unsigned edges[] = {0,          0x80000000, 1,          0x007FFFFF, 0x00800000, 0x0BFFFFFF, 0x0C000000,
                                  0x3F800000, 0xBF800000, 0x7F7FFFFF, 0xFF7FFFFF, 0x7F800000, 0xFFC00000};
    std::uint32_t seed = 317;
    for (unsigned n = 0; n < 4096; ++n) {
        ps2::Vu0Regs r{};
        for (int i = 6; i <= 10; ++i) {
            for (auto &word : r.vf[i].w) {
                seed = seed * 1664525u + 1013904223u;
                word = n % 3 == 0 ? edges[(seed >> 16) % std::size(edges)] : n % 3 == 1 ? (seed & 0x83FFFFFFu) | 0x3C000000u : seed;
            }
        }
        r.vf[11].w[3] = 0xFEEDABCDu;
        const auto before = r;
        products(r, mem.data());
        expect(r.tpc == 48 && r.vf[6].w[0] == 0x5A5A5A5Au, "Product chain skipped its paired register load or end delay");
        const auto &b = before.vf[10].w;
        for (int i = 0; i < 4; ++i) {
            auto sum = mul(before.vf[6].w[i], b[0]);
            for (int j = 1; j < 3; ++j) sum = madd(sum, before.vf[6 + j].w[i], b[j]);
            expect(r.acc.w[i] == sum, "Product chain changed the previous accumulator");
            expect(r.vf[11].w[i] == (i == 3 ? 0xFEEDABCDu : madd(sum, before.vf[9].w[i], b[3])),
                   "Product chain changed a rounded, clamped or masked result");
        }
    }
}
void check_routine() {
    const auto image = vu0_routine_image();
    const auto fn = ps2::vu::match_generated_vu0(image.data(), 256);
    expect(fn != nullptr, "Verified local calls were rejected");
    std::array<std::uint8_t, 4096> mem{};
    for (unsigned first : {0u, 1u, 65535u}) {
        ps2::Vu0Regs r{};
        r.vf[0].w[3] = ps2::fp::kOne;
        r.vf[1].w[0] = 0x40000000u; // 2
        r.vf[2].w[0] = 0x40400000u; // 3
        r.vi[3] = first;
        fn(r, mem.data());
        expect(r.tpc == 328 && r.vi[15] == 37 && r.vi[4] == 2 && r.vi[5] == 8, "Call, return or delay instruction was skipped");
        expect(r.vi[6] == (first == 1 ? 6 : 3) && r.vi[3] == std::uint16_t(first + 1),
               "Register condition did not follow the call delay slot");
        expect(r.vf[7].w[0] == 0x43220000u, "Stale normalized value across local return");
    }
}
void check_division() {
    const auto image = vu0_div_image();
    const auto fn = ps2::vu::match_generated_vu0(image.data(), 0);
    expect(fn != nullptr, "Bounded division entry was rejected");
    std::array<std::uint8_t, 4096> mem{};
    for (unsigned first : {0u, 1u}) {
        ps2::Vu0Regs r{};
        r.vf[0].w[3] = ps2::fp::kOne;
        r.vf[1].w[0] = 0x40800000u;
        r.vf[2].w[0] = 0x40000000u;
        r.vf[3].w[0] = 0x40400000u;
        r.vi[1] = first;
        fn(r, mem.data());
        expect(r.tpc == 168 && r.vi[2] == (first ? 9 : 7) && r.q == 0x40000000u && r.vf[4].w[0] == 0x40C00000u,
               "Division output or branch exit changed");
    }
}

void check_limit() {
    const auto image = vu0_limit_image();
    const auto fn = ps2::vu::match_generated_vu0(image.data(), 256);
    expect(fn != nullptr, "Missing loop fixture");
    std::array<std::uint8_t, 4096> mem{};
    ps2::Vu0Regs r{};
    fn(r, mem.data());
    constexpr auto inside = ps2::vu::kIssueLimit - 2;
    expect(exhausted == 1 && r.vi[4] == std::uint16_t((inside + 2) / 3) && r.vi[5] == std::uint16_t(2 * (inside / 3)),
           "Local loop ignored its budget or lost a VI update");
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
    expect(count == 3, "Expected three generated VU fixtures");
    const auto key = [](const auto &code) { return program_key(code.data(), reachable(code.data(), code.size() - 1, 0), 0); };
    const auto matrix = key(vu1_products()), flags = key(vu1_delayed_flags());
    for (unsigned i = 0; i < count; ++i) {
        const auto &p = programs[i];
        if (p.key == matrix)
            products = p.function;
        else if (p.key == flags)
            delayed_flags = p.function;
        else
            program = p.function;
    }
    expect(products && delayed_flags && program, "Missing VU1 fixture entry");
}
void resume_vu0(std::uint32_t pc, unsigned executed) {
    if (pc == 256 && executed == kIssueLimit) {
        ++exhausted;
        return;
    }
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
        ps2::register_batched_warmup(nullptr);
        ps2::register_batched_warmup(observe_batch);
        ps2::register_batched_warmup(observe_batch);
        ps2::warm_generated_code();
        expect(preparations == 1, "Duplicate preparation callback ran twice");
        ps2::warm_generated_code(0);
        expect(preparations == 1, "Zero preparation passes invoked a callback");
        ps2::warm_generated_code(3);
        expect(preparations == 4, "Repeated preparation did not preserve callback registration");
        expect(batch_calls == 2 && batch_passes == 4, "Wrong number of batched preparations");
        ps2::warm_generated_code(1027);
        expect(preparations == 1031 && batch_passes == preparations && batch_calls == 5, "Partial warmup batch lost or duplicated a pass");

        check_products();
        check_loop();
        check_routine();
        check_division();
        check_limit();
        check_exit();
        const auto call = vu0_call_image();
        const auto leaf = ps2::vu::match_generated_vu0(call.data(), 256);
        expect(leaf && !resumed, "Generated leaf missing or ran during warmup");
        ps2::Vu0Regs state{};
        state.vf[0].w[3] = ps2::fp::kOne;
        std::array<std::uint8_t, 4096> data{};
        for (unsigned taken : {0u, 1u}) {
            ps2::Vu0Regs flags{};
            flags.vf[0].w[3] = ps2::fp::kOne;
            flags.vi[3] = 0xFFFFu;
            flags.vi[4] = taken ? 0 : 1;
            delayed_flags(flags, data.data());
            expect(flags.vi[2] == (taken ? 8 : 0) && flags.tpc == (taken ? 88 : 40), "Lost a delayed flag read across a branch");
        }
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
