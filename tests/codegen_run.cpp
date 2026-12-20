#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include "units.hpp"

#include <cstdio>
#include <cstring>
#include <stdexcept>

void register_generated_code();

namespace {
constexpr std::uint32_t base = 0x100000, done = 0x200000;
constexpr int budget = 1000000000;

void expect(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

void check_registration() {
    constexpr std::uint16_t ids[] = {1, 0, 2, 3};
    const auto run = [](ps2::Cpu &cpu, std::uint32_t entry, std::uint32_t depth) { cpu.pc = entry + depth; };
    // Exercise gaps, adjacent units in one bucket, and an image whose
    // address range is much larger than its translated code.
    const ps2::UnitInfo units[] = {
        {base + 0x1000000, 16, run, ids},
        {base + 12, 8, run, ids + 2},
        {base, 12, run, ids},
    };
    ps2::register_units(units, 3);
    for (auto offset : {0u, 8u, 12u, 16u, 0x1000000u, 0x100000cu}) expect(ps2::has_code(base + offset), "Lost a registered entry");
    for (auto pc : {base - 4, base + 4, base + 20, base + 0xfffffc, base + 0x1000010})
        expect(!ps2::has_code(pc), "Lookup crossed a gap or an empty entry");

    // A missing main-image entry may still be supplied by a loaded overlay.
    const ps2::UnitInfo overlay{0, 8, run, ids + 2};
    const ps2::ModuleInfo module{"fixture", base, 8, nullptr, 0, &overlay, 1};
    ps2::register_modules(&module, 1);
    ps2::Cpu cpu{};
    cpu.base = 123;
    cpu.pc = base;
    ps2::dispatch(cpu, 0, 5);
    expect(cpu.pc == 6 && cpu.base == 123, "Overlay shadowed a main-image entry");
    cpu.pc = base + 4;
    expect(ps2::has_code(cpu.pc), "Overlay entry missing");
    ps2::dispatch(cpu, 0, 5);
    expect(cpu.pc == 8 && cpu.base == base, "Overlay dispatch used the wrong entry or base");
    ps2::register_modules(nullptr, 0);
    expect(!ps2::has_code(base + 4), "Stale overlay after unregistering");
    ps2::register_units(nullptr, 0);
    expect(!ps2::has_code(base), "Stale entry after unregistering");
}

void execute(ps2::Cpu &cpu) {
    unsigned dispatches = 0;
    while (cpu.pc != done) {
        expect(!(cpu.pc & ps2::kUnwind), "Unexpected execution stop");
        expect(++dispatches <= 500000, "Guest control flow did not terminate");
        ps2::dispatch(cpu, 0, 0);
    }
}
} // namespace

int main() {
    try {
        check_registration();
        ps2::warm_generated_code(); // Older generated code has no callbacks.
        register_generated_code();
        ps2::Cpu sentinel;
        std::memset(&sentinel, 0xA5, sizeof sentinel);
        unsigned char before[sizeof sentinel];
        std::memcpy(before, &sentinel, sizeof sentinel);
        for (const auto function : {gen::unit_0000, gen::unit_0001, gen::unit_0002, gen::unit_0003}) {
            function(sentinel, ps2::kWarmupEntry, 0);
            expect(std::memcmp(before, &sentinel, sizeof sentinel) == 0, "Code preparation mutated CPU state");
        }
        ps2::warm_generated_code(262144);
        ps2::Cpu cpu{};
        cpu.pc = base;
        cpu.budget = budget;
        cpu.r[8].w[0] = base + 0x200;
        cpu.r[17].w[0] = 100000;
        cpu.r[23].w[0] = done;
        execute(cpu);
        expect(cpu.r[16].w[0] == 100000, "Indirect jump delay slot was lost");
        expect(cpu.r[18].w[0] == 700000, "Cross-unit call or tail jump was lost");
        expect(cpu.r[19].w[0] == 100000, "Backward branch delay slot was lost");
        expect(cpu.r[20].w[0] == 100000, "Call delay slot was lost");
        expect(cpu.r[2].w[0] == 42, "Final return delay slot was lost");
        expect(cpu.budget == budget - 1000003, "Guest instruction accounting changed");

        cpu = {};
        cpu.pc = base + 0xF8;
        cpu.budget = budget;
        cpu.r[31].w[0] = done;
        execute(cpu);
        expect(cpu.r[3].w[0] == 17 && cpu.r[18].w[0] == 7, "Cross-unit fallthrough was lost");
        expect(cpu.budget == budget - 6, "Fallthrough instruction accounting changed");
        for (const auto start : {0x4FCu, 0x500u}) {
            cpu = {};
            cpu.pc = base + start;
            cpu.budget = budget;
            cpu.r[5].w[0] = 10000;
            cpu.r[31].w[0] = done;
            ps2::dispatch(cpu, 0, 0);
            expect(cpu.pc == done, "Short loop returned to the outer dispatcher");
            const auto extra = start == 0x500u ? 1 : 0;
            expect(cpu.r[4].w[0] == 10000 && cpu.r[6].w[0] == 10000u + extra && cpu.r[7].w[0] == 1, "Loop delay slots changed");
            expect(cpu.budget == budget - 30002 - 2 * extra, "Short loop instruction accounting changed");
        }
        cpu = {};
        cpu.pc = base + 0x520;
        cpu.budget = budget;
        cpu.r[31].w[0] = done;
        ps2::dispatch(cpu, 0, 0);
        expect(cpu.pc == done && cpu.r[2].w[0] == 17 && cpu.budget == budget - 2, "Entry after a moved boundary was lost");
        for (auto start : {0x540u, 0x560u}) {
            for (auto address : {0x1800u, 0x20001800u, 0x70000100u}) {
                cpu = {};
                cpu.pc = base + start;
                cpu.budget = budget;
                cpu.r[4].w[0] = 0x80000000u ^ address ^ start;
                cpu.r[5].w[0] = address;
                cpu.r[31].w[0] = done;
                execute(cpu);
                expect(cpu.budget == budget - 3, "Memory helper changed instruction accounting");
                expect(ps2::ld32(address == 0x20001800u ? 0x1800u : address) == cpu.r[4].w[0], "Incorrect generated store");
                expect(cpu.r[2].sd[0] == cpu.r[4].sw[0], "Incorrect generated delay-slot load or sign extension");
            }
        }
        // Exercise compact find_entry() edge cases and empty compact units (nullptr + entry_count == 0).
        const std::uint16_t dense_offsets[] = {0u, 5u, 1024u, 0xFFFFu};
        expect(ps2::find_entry(nullptr, 4u, 0u) == 0u, "find_entry(nullptr) should return 0");
        expect(ps2::find_entry(dense_offsets, 0u, 0u) == 0u, "find_entry(count=0) should return 0");
        expect(ps2::find_entry(dense_offsets, 4u, 0u) == 1u, "find_entry first element mismatch");
        expect(ps2::find_entry(dense_offsets, 4u, 5u) == 2u, "find_entry middle element mismatch");
        expect(ps2::find_entry(dense_offsets, 4u, 0xFFFFu) == 4u, "find_entry max uint16 element mismatch");
        expect(ps2::find_entry(dense_offsets, 4u, 4u) == 0u, "find_entry miss should return 0");
        expect(ps2::find_entry(dense_offsets, 4u, 0x10000u) == 0u, "find_entry >0xFFFF should return 0");
        const ps2::UnitInfo empty_unit = {0x00700000u, 4096u, nullptr, nullptr, 0u};
        ps2::register_units(&empty_unit, 1u);
        expect(!ps2::has_code(0x00700000u) && !ps2::has_code(0x00700100u), "Empty compact unit should report no code");
        std::puts("Generated control flow: 100000 calls, jumps and delay slots passed");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
