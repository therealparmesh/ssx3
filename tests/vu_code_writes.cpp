#include "ps2/memory.hpp"
#include "ps2/vu_ops.hpp"
#include "hw.hpp"
#include "vu0_loop.hpp"
#include "vu_micro.hpp"

#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {

unsigned compiled_calls = 0;
std::uint32_t entry = 0;

void old_program(ps2::Vu0Regs &r, std::uint8_t *) {
    ++compiled_calls;
    r.vi[1] = 1;
    r.tpc = (entry + 16) & 16383;
}

void expect(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

ps2::Reg128 program(unsigned immediate) {
    ps2::Reg128 code{};
    code.w[0] = (0x08u << 25) | (1u << 16) | immediate; // IADDIU VI1, VI0, immediate
    code.w[1] = 0x400002FF;                             // NOP with E bit
    code.w[2] = 0x8000033C;                             // NOP delay slot
    code.w[3] = 0x000002FF;
    return code;
}

void run_and_expect(unsigned value) {
    auto &r = ps2::vu::regs(1);
    std::memset(&r, 0, sizeof r);
    r.vf[0].w[3] = 0x3F800000;
    ps2::vu::run(1, entry);
    expect(r.vi[1] == value, "VU1 executed stale code after a guest code write");
    expect(r.tpc == ((entry + 16) & 16383), "VU1 lost its E-bit delay slot");
}

void check_write(std::uint32_t alias, unsigned width) {
    const auto old = program(1), changed = program(3);
    std::memcpy(ps2::g_vu1_code + entry, &old, sizeof old);
    ps2::vu::code_changed(1);
    const auto pcs = ps2::vu::reachable(ps2::g_vu1_code, 16383, entry);
    const ps2::vu::Program compiled{ps2::vu::program_key(ps2::g_vu1_code, pcs, entry), old_program};
    ps2::vu::register_programs(&compiled, 1);
    const auto before = compiled_calls;
    run_and_expect(1);
    run_and_expect(1); // Populate and reuse the entry cache before writing.
    expect(compiled_calls == before + 2, "Test did not exercise the compiled VU1 cache");

    const auto address = alias + entry;
    switch (width) {
    case 1: ps2::st8(address, changed.w[0] & 0xFF); break;
    case 2: ps2::st16(address, changed.w[0] & 0xFFFF); break;
    case 4: ps2::st32(address, changed.w[0]); break;
    case 8: ps2::st64(address, changed.d[0]); break;
    case 16: ps2::st128(address, changed); break;
    }
    expect(!std::memcmp(ps2::g_vu1_code + entry, &changed, sizeof changed), "Guest code write changed the wrong bytes");
    run_and_expect(3);
    run_and_expect(3); // Also cover a cached interpreter/JIT entry.
    expect(compiled_calls == before + 2, "Guest write reused the old compiled program");

    ps2::st128(address, old);
    run_and_expect(1);
    expect(compiled_calls == before + 3, "Restored code did not recover its compiled program");
    ps2::st128(alias + 0x4000 + entry, changed); // Same offset in VU data memory.
    expect(!std::memcmp(ps2::g_vu1_mem + entry, &changed, sizeof changed), "Guest data write missed VU1 memory");
    run_and_expect(1);
    expect(compiled_calls == before + 4, "VU data write changed the executed code");
}

void check_vu0_flags(std::uint32_t alias) {
    const auto nop = program(1);
    for (unsigned at = 0; at < 4096; at += 8) {
        const std::uint32_t pair[] = {0x8000033C, 0x000002FF};
        std::memcpy(ps2::g_vu0_code + at, pair, sizeof pair);
    }
    auto arithmetic = nop;
    arithmetic.w[0] = 0x8000033C;
    arithmetic.w[1] = 0x40000000 | (8u << 21) | (1u << 6) | 0x28; // ADD.x VF1, VF0, VF0, E
    std::memcpy(ps2::g_vu0_code, &arithmetic, sizeof arithmetic);
    ps2::vu::code_changed(0);
    auto &r = ps2::vu::regs(0);
    const auto run = [&] {
        std::memset(&r, 0, sizeof r);
        r.vf[0].w[3] = 0x3F800000;
        ps2::vu::run(0, 0);
    };
    run();
    expect(r.mac == 0, "VU0 fixture did not cache a program without flag consumers");
    // The interpreter's flag policy scans the complete microcode image,
    // including consumers outside the currently reachable block.
    auto consumer = nop;
    consumer.w[0] = 0x14u << 25;
    ps2::st128(alias + 32, consumer);
    run();
    expect(r.mac == 8, "VU0 kept stale flag-use metadata after a quadword code write");
    expect(r.tpc == 16, "VU0 lost its E-bit delay slot");
}

unsigned lookups = 0, vu0_calls = 0;
std::uint8_t expected_image[4096];

void check_vu0_cache(std::uint32_t alias) {
    const auto old = program(1);
    std::memcpy(ps2::g_vu0_code, &old, sizeof old);
    std::memcpy(expected_image, ps2::g_vu0_code, sizeof expected_image);
    ps2::vu::code_changed(0);
    auto &r = ps2::vu::regs(0);
    r = {};
    r.vf[0].w[3] = ps2::fp::kOne;
    const auto run = [&] { ps2::vu::run(0, 0); };
    lookups = vu0_calls = 0;
    run();
    ps2::st32(alias + 0x4000, 7);
    run();
    expect(lookups == 1 && vu0_calls == 2, "Data write evicted a valid VU0 entry");
    r.vi[0] = 1;
    run();
    expect(vu0_calls == 2 && !r.vi[0], "Cached entry bypassed the live register guard");
    const auto last = expected_image[4095];
    ps2::st8(alias + 4095, last ^ 1u);
    run();
    run();
    expect(lookups == 2 && vu0_calls == 2, "VU0 missed a distant code write or repeated a negative lookup");
    ps2::st8(alias + 4095, last);
    run();
    expect(lookups == 3 && vu0_calls == 3, "Restored VU0 code kept the cached miss");
    ps2::st128(alias, program(3));
    run();
    expect(lookups == 4 && vu0_calls == 3 && r.vi[1] == 3, "Rewritten VU0 code executed a stale entry");
    // Install a complete, compilable loop through the same guest alias.
    const auto loop = vu0_fixture(true);
    for (unsigned i = 0; i < loop.size(); i += 16) ps2::st128(alias + i, ps2::load<ps2::Reg128>(loop.data() + i));
    r.vi[4] = r.vi[7] = 0;
    run();
    expect(lookups == 5 && r.vi[4] == 3 && r.vi[7] == 3, "VU0 did not run the newly installed loop");
}

} // namespace

ps2::vu::ProgramFn ps2::vu::match_generated_vu0(const std::uint8_t *code, std::uint32_t address) {
    ++lookups;
    if (address || !vu0_code_matches(code, expected_image)) return nullptr;
    return [](Vu0Regs &r, std::uint8_t *) {
        ++vu0_calls;
        r.vi[1] = 1;
        r.tpc = 16;
    };
}

int main() {
    try {
        unsigned cases = 0;
        for (const auto pc : {0u, 0x3FF0u}) {
            entry = pc;
            for (const auto alias : {0x11008000u, 0x91008000u, 0xB1008000u}) {
                for (const auto width : {16u, 1u, 2u, 4u, 8u}) {
                    std::printf("Checking entry=%04X alias=%08X width=%u\n", entry, alias, width);
                    check_write(alias, width);
                    ++cases;
                }
            }
        }
        for (const auto alias : {0x11000000u, 0x91000000u, 0xB1000000u}) {
            check_vu0_flags(alias);
            check_vu0_cache(alias);
        }
        std::printf("PASS: %u guest code-write cases invalidate real compiled VU1 entries\n", cases);
        std::puts("PASS: 3 VU0 aliases invalidate cached flag-use metadata");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
