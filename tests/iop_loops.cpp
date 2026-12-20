#include "iop/iop.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
using namespace ps2::iop;
#include "program.inc"
#include "iop_loops.inc"

constexpr unsigned alias = 0x80000000u;
constexpr unsigned data = 0x600;

struct Result {
    Cpu cpu{};
    std::int64_t budget;
    std::array<std::uint8_t, 4096> memory;
};

Result run(unsigned region, unsigned mode, int ticks) {
    Result out{};
    std::memset(g_ram, 0, out.memory.size());
    std::memcpy(g_ram + start, program, sizeof(program));
    set_ram32(start + sizeof(program), 0x1000FFFFu); // Idle after the last iteration.
    for (unsigned i = 0; i < 32; ++i) {
        set_ram32(data + 4 * i, i % 2 ? 0x80000000u + i : i);
        set_ram32(data + 128 + 4 * i, i % 3 ? i * 31 : 0x8001u);
    }
    auto &cpu = out.cpu;
    cpu.r[4] = data;
    cpu.r[5] = data + 128;
    cpu.r[6] = data + 256;
    cpu.r[7] = 15;
    cpu.pc = start + region;
    cpu.npc = cpu.pc + 4;
    switch (mode) {
    case 1: cpu.r[6] = data + 4; break;
    case 2: cpu.r[5] = data + 3; break;
    case 3: cpu.r[4] |= alias; break;
    case 4: cpu.npc += 4; break;
    case 5: set_ram32(start + sizeof(program) - 4, 0); break;
    case 6:
    case 8:
        // Write NOPs across the next iteration's code.
        std::memset(g_ram + data, 0, 256);
        cpu.r[6] = mode == 6 ? start : start - 8;
        break;
    case 7: cpu.r[0] = 1; break;
    }
    out.budget = ticks;
    execute(cpu, out.budget);
    cpu.pc &= ~alias;
    cpu.npc &= ~alias;
    std::memcpy(out.memory.data(), g_ram, out.memory.size());
    return out;
}
} // namespace

int main() {
    // Prove that the fixture really takes the generated path.
    auto seed = run(0, 0, 0);
    std::int64_t left = 32;
    if (run_load_loop(start, seed.cpu.r, left) != start || left > 8) return 1;
    // The cached alias maps to identical RAM but never matches a loop entry.
    for (unsigned mode = 0; mode < 9; ++mode) {
        for (int ticks = 0; ticks <= 384; ++ticks) {
            const auto expected = run(alias, mode, ticks);
            const auto actual = run(0, mode, ticks);
            if (actual.budget != expected.budget || actual.memory != expected.memory ||
                std::memcmp(&actual.cpu, &expected.cpu, sizeof(Cpu))) {
                std::fprintf(stderr, "IOP mismatch in case %u after %d instructions\n", mode, ticks);
                return 1;
            }
        }
    }
}
