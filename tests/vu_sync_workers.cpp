#include "ps2/cpu.hpp"
#include "ps2/vu_ops.hpp"
#include "ps2/system.hpp"
#include "hw.hpp"
#include "vu_micro.hpp"
#include "vu_jit_web.hpp"
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <emscripten.h>
#include <pthread.h>

// Supply memory and a GIF sink without game assets or a GPU. The fixture
// deliberately selects the interpreter; runtime JIT has separate coverage.
namespace ps2 {
Cpu g_cpu{};
Options g_options{};
alignas(16) std::uint8_t g_vu0_code[4096]{}, g_vu0_mem[4096]{}, g_vu1_code[16384]{}, g_vu1_mem[16384]{};
} // namespace ps2
namespace ps2::vu::jit {
bool g_dry = false;
std::int64_t g_escape = -1;
std::vector<std::uint32_t> *g_kicks = nullptr;
int mode() { return 0; }
ProgramFn compile(const std::uint8_t *, std::uint32_t) {
    assert(false);
    return nullptr;
}
} // namespace ps2::vu::jit
namespace ps2::vu {
void run_fast(int, std::uint32_t);
}
namespace {
struct GifError {
    unsigned value;
};
bool throw_gif = false;
unsigned kicks = 0;
const std::uint8_t *packet_memory = nullptr;
unsigned packet_start, packet_size, packet_capacity;

void kick_packets() {
    for (unsigned unit : {0u, 1u}) {
        auto *memory = unit ? ps2::g_vu1_mem : ps2::g_vu0_mem;
        packet_capacity = unit ? 1024 : 256;
        for (unsigned start : {0u, 1u, packet_capacity - 6, packet_capacity - 1}) {
            for (unsigned format = 0; format < 4; ++format) {
                for (unsigned i = 0; i < packet_capacity * 16; ++i) memory[i] = (i * 29 + i / 16) & 255;
                const auto tag = [&](unsigned offset, std::uint64_t value) {
                    std::memcpy(memory + 16 * ((start + offset) % packet_capacity), &value, sizeof value);
                };
                const auto check = [&](unsigned count) {
                    packet_memory = memory;
                    packet_start = start;
                    packet_size = count;
                    ps2::vu::kick(unit, start + 3 * packet_capacity);
                    assert(!packet_memory);
                };
                // Three loops, three registers, including an odd register list.
                tag(0, (3ull << 60) | (std::uint64_t(format) << 58) | 3);
                const unsigned next = format == 0 ? 10 : format == 1 ? 6 : 4;
                tag(next, 0x8000);
                check(next + 1);
                tag(0, 0x8001); // zero register count encodes sixteen
                check(17);
                tag(0, 0x7fff); // oversize body, no EOP
                check(packet_capacity);
                std::memset(memory, 0, packet_capacity * 16);
                check(packet_capacity); // no terminating tag
            }
        }
    }
}
constexpr std::uint32_t nop = 0x8000033c, upper_nop = 0x2ff, end = 0x40000000;
std::uint64_t hash(const void *p, std::size_t n) {
    auto *b = static_cast<const unsigned char *>(p);
    std::uint64_t h = 1469598103934665603ull;
    while (n--) {
        h ^= *b++;
        h *= 1099511628211ull;
    }
    return h;
}
void put(unsigned unit, unsigned pc, std::uint32_t lo, std::uint32_t hi = upper_nop) {
    auto *code = unit ? ps2::g_vu1_code : ps2::g_vu0_code;
    std::memcpy(code + pc, &lo, 4);
    std::memcpy(code + pc + 4, &hi, 4);
}
std::uint32_t lower(unsigned index, unsigned fields) { return 0x80000000u | ((index / 4) << 6) | (0x3cu + (index & 3)) | fields; }

// Compare whole interpreted instructions against independent scalar arithmetic.
// Include raw denormals, signed zeros, infinities/NaNs and register aliasing.
void upper_arithmetic() {
    constexpr std::uint32_t edge[] = {0,          0x80000000, 1,          0x80000001, 0x7fffff,   0x807fffff, 0x800000,   0x80800000,
                                      0x3f000000, 0xbf000000, 0x3f800000, 0xbf800000, 0x40000000, 0xc0000000, 0x3f800001, 0x3f7fffff,
                                      0x4b000000, 0xcb000000, 0x7f7fffff, 0xff7fffff, 0x7f800000, 0xff800000, 0x7fffffff, 0xffffffff,
                                      0x7fc00000, 0xffc00000, 0x00800001, 0x80800001, 0x3eaaaaab, 0xbeaaaaab, 0x00800000, 0x01000000};
    // Vector, broadcast, Q and I encodings. MAX/MIN have no Q form.
    constexpr unsigned opcodes[7][4] = {{0x28, 0x00, 0x20, 0x22}, {0x2c, 0x04, 0x24, 0x26}, {0x2a, 0x18, 0x1c, 0x1e},
                                        {0x29, 0x08, 0x21, 0x23}, {0x2d, 0x0c, 0x25, 0x27}, {0x2b, 0x10, ~0u, 0x1d},
                                        {0x2f, 0x14, ~0u, 0x1f}};
    std::uint32_t seed = 0x73d982b1;
    unsigned cases = 0;
    const auto random = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    for (unsigned unit : {0u, 1u})
        for (unsigned op = 0; op < 7; ++op)
            for (unsigned source = 0; source < 4; ++source) {
                if (opcodes[op][source] == ~0u) continue;
                for (unsigned mask = 0; mask < 16; ++mask)
                    for (unsigned sample = 0; sample < 128; ++sample) {
                        auto &r = ps2::vu::regs(unit);
                        std::memset(&r, 0, sizeof r);
                        r.vf[0].w[3] = 0x3f800000;
                        for (unsigned reg = 1; reg < 4; ++reg)
                            for (auto &w : r.vf[reg].w) w = sample < 32 ? edge[(sample + random() % 32) % 32] : random();
                        for (auto &w : r.acc.w) w = sample < 32 ? edge[(sample + random() % 32) % 32] : random();
                        r.q = sample < 32 ? edge[sample] : random();
                        r.i = sample < 32 ? edge[31 - sample] : random();
                        const unsigned fd = sample % 4, bc = sample % 4;
                        const auto before = r;
                        auto expected = before.vf[fd];
                        for (unsigned lane = 0; lane < 4; ++lane) {
                            const auto a = before.vf[1].w[lane];
                            const auto b = source == 0   ? before.vf[2].w[lane]
                                           : source == 1 ? before.vf[2].w[bc]
                                           : source == 2 ? before.q
                                                         : before.i;
                            std::uint32_t value;
                            switch (op) {
                            case 0: value = ps2::vuops::add(a, b); break;
                            case 1: value = ps2::vuops::sub(a, b); break;
                            case 2: value = ps2::vuops::mul(a, b); break;
                            case 3: value = ps2::vuops::madd(before.acc.w[lane], a, b); break;
                            case 4: value = ps2::vuops::msub(before.acc.w[lane], a, b); break;
                            case 5: value = ps2::fp::max(a, b); break;
                            default: value = ps2::fp::min(a, b); break;
                            }
                            if (fd && (mask & (8u >> lane))) expected.w[lane] = value;
                        }
                        auto *code = unit ? ps2::g_vu1_code : ps2::g_vu0_code;
                        std::memset(code, 0, unit ? 16384 : 4096);
                        put(unit, 0, nop,
                            end | (mask << 21) | (2u << 16) | (1u << 11) | (fd << 6) | opcodes[op][source] | (source == 1 ? bc : 0));
                        put(unit, 8, nop);
                        ps2::vu::code_changed(unit);
                        ps2::vu::run_fast(unit, 0);
                        assert(std::memcmp(&r.vf[fd], &expected, sizeof expected) == 0);
                        for (unsigned reg = 1; reg < 32; ++reg)
                            if (reg != fd) assert(std::memcmp(&r.vf[reg], &before.vf[reg], sizeof r.vf[reg]) == 0);
                        assert(std::memcmp(&r.acc, &before.acc, sizeof r.acc) == 0 && r.tpc == 16);
                        ++cases;
                    }
            }
    assert(cases == 106496);
    std::printf("UPPER %u interpreted/scalar arithmetic outcomes\n", cases);
}

// Upper decoding must track upper-word changes while lower execution reads
// fresh immediates and branches, including at the microcode wrap boundary.
void cache_word_changes() {
    unsigned cases = 0;
    for (unsigned unit : {0u, 1u}) {
        auto &r = ps2::vu::regs(unit);
        auto *code = unit ? ps2::g_vu1_code : ps2::g_vu0_code;
        const unsigned size = unit ? 16384u : 4096u, mask = size - 1;
        for (unsigned pc : {0u, size - 8}) {
            std::memset(code, 0, size);
            std::memset(&r, 0, sizeof r);
            r.vf[0].w[3] = 0x3f800000;
            put(unit, pc, 0, 0xc0000000u | upper_nop);
            put(unit, (pc + 8) & mask, nop);
            ps2::vu::code_changed(unit);
            for (auto value : {0u, 0xa5a55a5au}) {
                put(unit, pc, value, 0xc0000000u | upper_nop);
                ps2::vu::run_fast(unit, pc);
                assert(r.i == value && r.tpc == ((pc + 16) & mask));
                ++cases;
            }
            for (unsigned lane = 0; lane < 4; ++lane) {
                r.vf[1].w[lane] = 0x3f800000;
                r.vf[2].w[lane] = 0x40000000;
            }
            put(unit, pc, 0, 0xc0000000u | (0xfu << 21) | (2u << 16) | (1u << 11) | (3u << 6) | 0x28u);
            ps2::vu::run_fast(unit, pc);
            for (auto value : r.vf[3].w) assert(value == 0x40400000);
            ++cases;
        }
        std::memset(code, 0, size);
        put(unit, 8, (8u << 25) | (2u << 16) | (2u << 11) | 1u);
        put(unit, 16, (0x29u << 25) | (1u << 11) | 0x7fdu);
        put(unit, 24, nop);
        put(unit, 32, nop, upper_nop | end);
        put(unit, 40, nop);
        ps2::vu::code_changed(unit);
        for (unsigned step : {1u, 4u}) {
            put(unit, 0, (9u << 25) | (1u << 16) | (1u << 11) | step);
            std::memset(&r, 0, sizeof r);
            r.vf[0].w[3] = 0x3f800000;
            r.vi[1] = 64;
            ps2::vu::run_fast(unit, 0);
            assert(r.vi[1] == 0 && r.vi[2] == 64 / step && r.tpc == 48);
            ++cases;
        }
    }
    assert(cases == 16);
    std::printf("CACHE_WORD %u upper/lower mutation and wrap outcomes\n", cases);
}

// A write immediately before a conditional branch remains invisible for
// that branch only. Cover both a wrapped next PC and a taken jump target.
void delayed_branch_operands() {
    constexpr unsigned set_one = (8u << 25) | (1u << 16) | 1u;
    constexpr unsigned flag_one = 0x10u << 25; // FCEQ with CLIP = 0
    constexpr unsigned if_zero = (0x28u << 25) | (1u << 11) | 3u;
    for (unsigned unit : {0u, 1u}) {
        auto &r = ps2::vu::regs(unit);
        // A NOP between the write and branch makes the new VI visible.
        // The same lower bits with the immediate flag set must write I.
        for (const unsigned immediate : {0u, 0x80000000u}) {
            put(unit, 0, set_one);
            put(unit, 8, nop, upper_nop | immediate);
            put(unit, 16, if_zero);
            put(unit, 24, nop);
            put(unit, 32, nop, upper_nop | end);
            put(unit, 40, nop);
            put(unit, 48, nop, upper_nop | end);
            put(unit, 56, nop);
            ps2::vu::code_changed(unit);
            for (auto run : {ps2::vu::run_fast, ps2::vu::run}) {
                r = {};
                run(unit, 0);
                assert(r.tpc == 48 && r.vi[1] == 1 && r.i == (immediate ? nop : 0u));
            }
        }
        const unsigned last = (unit ? 16384u : 4096u) - 8u;
        for (bool jump : {false, true}) {
            for (bool exempt : {false, true}) {
                const unsigned first = jump ? 64u : last;
                if (jump) put(unit, first, (0x20u << 25) | 0x7f7u); // jump to 0
                put(unit, jump ? first + 8 : first, exempt ? flag_one : set_one);
                put(unit, 0, if_zero);
                put(unit, 8, nop);
                put(unit, 16, nop, upper_nop | end);
                put(unit, 24, nop);
                put(unit, 32, nop, upper_nop | end);
                put(unit, 40, nop);
                const auto check = [&](unsigned expected_pc) {
                    ps2::vu::code_changed(unit);
                    for (auto run : {ps2::vu::run_fast, ps2::vu::run}) {
                        std::memset(&r, 0, sizeof r);
                        r.vf[0].w[3] = 0x3f800000;
                        run(unit, first);
                        assert(r.vi[1] == 1 && r.tpc == expected_pc);
                    }
                };
                check(exempt ? 32u : 48u);
                // Even in the delay slot a second branch must see VI1 = 1.
                // A stale snapshot would jump to 56 instead.
                put(unit, 8, if_zero + 2, upper_nop | end);
                check(exempt ? 24u : 40u);
            }
        }
    }
}

void fixtures() {
    cache_word_changes();
    upper_arithmetic();
    setenv("PS2_VU_EXACT", "1", 1);
    delayed_branch_operands();
    for (unsigned unit : {0u, 1u})
        for (unsigned test = 0; test < 4; ++test) {
            auto &r = ps2::vu::regs(unit);
            auto *mem = unit ? ps2::g_vu1_mem : ps2::g_vu0_mem;
            auto *code = unit ? ps2::g_vu1_code : ps2::g_vu0_code;
            const auto size = unit ? 16384u : 4096u;
            std::memset(&r, 0, sizeof r);
            r.vf[0].w[3] = 0x3f800000;
            r.vf[1].w[0] = 0x3f800000;
            r.vf[2].w[0] = 0x40000000;
            for (unsigned i = 0; i < size; ++i) mem[i] = static_cast<std::uint8_t>(i * 7 + test);
            std::memset(code, 0, size);
            if (test < 2) {
                const std::uint32_t add = (0xfu << 21) | (2u << 16) | (1u << 11) | (3u << 6) | 0x28u;
                for (unsigned pc = 0; pc < 64 * 8; pc += 8) put(unit, pc, nop, test ? add : upper_nop);
                if (test) put(unit, 60 * 8, (0x16u << 25) | (2u << 16) | (1u << 21) | 0x7ffu, add);
                put(unit, 62 * 8, nop, (test ? add : upper_nop) | end);
            } else if (test == 2) {
                r.vi[1] = 64;
                put(unit, 0, (9u << 25) | (1u << 16) | (1u << 11) | 1u);
                put(unit, 8, nop);
                put(unit, 16, (0x29u << 25) | (1u << 11) | 0x7fdu);
                put(unit, 24, nop);
                put(unit, 32, nop, upper_nop | end);
                put(unit, 40, nop);
            } else {
                r.vi[1] = 4;
                r.vi[2] = 8;
                put(unit, 0, lower(0x34, (0xfu << 21) | (3u << 16) | (1u << 11)));
                put(unit, 8, lower(0x35, (0xfu << 21) | (2u << 16) | (3u << 11)));
                put(unit, 16, nop, upper_nop | end);
                put(unit, 24, nop);
            }
            ps2::vu::code_changed(unit);
            ps2::Vu0Regs before{};
            std::memcpy(&before, &r, sizeof r);
            std::array<std::uint8_t, 16384> initial{};
            std::memcpy(initial.data(), mem, size);
            ps2::vu::run_fast(unit, 0);
            ps2::Vu0Regs fast{};
            std::memcpy(&fast, &r, sizeof r);
            std::array<std::uint8_t, 16384> written{};
            std::memcpy(written.data(), mem, size);
            if (test == 1) assert(r.vf[3].w[0] == 0x40400000);
            if (test == 2) assert(r.vi[1] == 0);
            if (test == 3) {
                assert(r.vi[1] == 5 && r.vi[2] == 9);
                assert(std::memcmp(mem + 8 * 16, initial.data() + 4 * 16, 16) == 0);
            }
            std::memcpy(&r, &before, sizeof r);
            std::memcpy(mem, initial.data(), size);
            ps2::vu::run(unit, 0);
            assert(std::memcmp(&r, &fast, sizeof r) == 0);
            assert(std::memcmp(mem, written.data(), size) == 0);
            std::printf("STATE %u %u %016llX %016llX\n", unit, test, (unsigned long long)hash(&r, sizeof r),
                        (unsigned long long)hash(mem, size));
        }
    // XGKICK crosses both changed functions and a legacy C++ exception bridge.
    auto &r = ps2::vu::regs(1);
    std::memset(&r, 0, sizeof r);
    r.vf[0].w[3] = 0x3f800000;
    r.vi[1] = 1;
    std::memset(ps2::g_vu1_code, 0, 16384);
    std::memset(ps2::g_vu1_mem, 0, 16384);
    ps2::g_vu1_mem[16 + 1] = 0x80;
    put(1, 0, lower(0x6c, 1u << 11), upper_nop | end);
    put(1, 8, nop);
    ps2::vu::code_changed(1);
    throw_gif = true;
    bool caught = false;
    try {
        ps2::vu::run_fast(1, 0);
    } catch (const GifError &e) {
        caught = e.value == 42;
    }
    assert(caught && kicks == 1);
    throw_gif = false;
    ps2::vu::run_fast(1, 0);
    assert(kicks == 2 && r.tpc == 16);
    kick_packets();
    std::puts("PASS: synchronous VU0/VU1 scalar references, integer branches, flags, memory writes and XGKICK exception recovery");
}
std::atomic<bool> done{false};
EM_JS(void,require_sync,(),{if(!ENVIRONMENT_IS_PTHREAD)abort('VU fixture requires a pthread');Asyncify.handleSleep=()=>abort('Unexpected asynchronous VU-worker operation');});
void *worker(void *arg) {
    require_sync();
    if (arg) emscripten_sleep(1);
    fixtures();
    done.store(true);
    return nullptr;
}
} // namespace
namespace ps2::gif {
void transfer(int path, const std::uint8_t *data, std::uint32_t count) {
    if (packet_memory) {
        assert(path == 1 && count == packet_size);
        if (packet_start + count <= packet_capacity) assert(data == packet_memory + packet_start * 16);
        for (unsigned i = 0; i < count; ++i)
            assert(std::memcmp(data + 16 * i, packet_memory + 16 * ((packet_start + i) % packet_capacity), 16) == 0);
        packet_memory = nullptr;
        return;
    }
    assert(path == 1 && count == 1 && data[1] == 0x80);
    ++kicks;
    if (throw_gif) throw GifError{42};
}
} // namespace ps2::gif
int main(int argc, char **) {
    pthread_t thread;
    if (pthread_create(&thread, nullptr, worker, argc > 1 ? reinterpret_cast<void *>(1) : nullptr)) return 1;
    while (!done.load()) emscripten_sleep(1);
    pthread_join(thread, nullptr);
    emscripten_sleep(10);
    emscripten_force_exit(0);
}
