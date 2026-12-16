// Exercise the generator's admission boundary without game code or assets.
#define main vurecomp_main
#include "../recomp/vurecomp.cpp"
#undef main

#include <stdexcept>

namespace {
void expect(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

void instruction(Program &p, unsigned pc, std::uint32_t lo, std::uint32_t hi) {
    std::memcpy(p.code.data() + pc, &lo, 4);
    std::memcpy(p.code.data() + pc + 4, &hi, 4);
}

Program fixture() {
    Program p{0, 16, std::vector<std::uint8_t>(4096)};
    for (unsigned pc = 0; pc < 4096; pc += 8) instruction(p, pc, 0x8000033Cu, 0x000002FFu);
    // Register-only arithmetic, followed by E and its required delay slot.
    const auto mul = (15u << 21) | (2u << 16) | (1u << 11) | (3u << 6) | 0x2Au;
    instruction(p, 16, 0x8000033Cu, mul);
    instruction(p, 16 + 14 * 8, 0x8000033Cu, 0x400002FFu);
    return p;
}
} // namespace

int main() {
    try {
        auto p = fixture();
        expect(vu0_straightline(p), "Bounded register-only program was rejected");
        std::string name;
        const auto without_flags = generate(p, name, true);
        expect(name.starts_with("vu0_") && without_flags.find("flags(r,") == std::string::npos,
               "VU0 code without whole-image flag readers changed its flag policy");
        instruction(p, 2048, 0x14u << 25, 0x000002FFu);
        const auto with_flags = generate(p, name, true);
        expect(with_flags.find("flags(r,") != std::string::npos, "A flag reader outside the executed block was ignored");

        p = fixture();
        p.entry = 17;
        expect(!vu0_straightline(p), "Unaligned entry accepted");
        p.entry = 4096;
        expect(!vu0_straightline(p), "Entry outside VU0 code accepted");
        p = fixture();
        instruction(p, 16, 0x8000033Cu, 0x400002FFu);
        expect(!vu0_straightline(p), "Short program accepted despite guard overhead");
        p = fixture();
        instruction(p, 128, 0x8000033Cu, 0x000002FFu);
        expect(!vu0_straightline(p), "Unbounded program accepted");

        for (const auto lo : {0x20u << 25, 0x24u << 25, 0x00u << 25, 0x01u << 25, 0x800003BCu, 0x800003FCu, 0x800006FCu}) {
            p = fixture();
            instruction(p, 24, lo, 0x000002FFu);
            expect(!vu0_straightline(p), "Branch, memory, Q or hardware instruction accepted");
        }
        p = fixture();
        instruction(p, 136, 0x20u << 25, 0x000002FFu);
        expect(!vu0_straightline(p), "Branch in E delay slot accepted");
        for (const auto hi : {0x0000001Cu, 0x00000030u, 0x000007FFu}) {
            p = fixture();
            instruction(p, 24, 0x8000033Cu, hi);
            expect(!vu0_straightline(p), "Q read or unsupported upper instruction accepted");
        }
        std::puts("VU0 admission, end-delay and whole-image flag policy passed");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
