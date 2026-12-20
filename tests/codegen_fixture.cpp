#include "analysis.hpp"
#include "codegen.hpp"
#include "elf.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

// An asset-free guest program: a call whose body tail-jumps to another unit,
// an indirect jump, a backward branch, and delay slots with observable effects.
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    constexpr std::uint32_t base = 0x100000;
    std::vector<std::uint8_t> bytes(0x600);
    const auto word = [&](unsigned offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) bytes[offset + i] = value >> (8 * i);
    };
    const auto addiu = [](unsigned target, unsigned source, unsigned immediate) {
        return (9u << 26) | (source << 21) | (target << 16) | immediate;
    };
    word(0x000, (3u << 26) | ((base + 0x100) >> 2)); // jal subroutine
    word(0x004, addiu(20, 20, 1));
    word(0x008, (8u << 21) | 8u); // jr t0
    word(0x00C, addiu(16, 16, 1));
    word(0x0F8, addiu(3, 0, 13)); // alternate fallthrough entry
    word(0x0FC, addiu(3, 3, 4));
    word(0x100, (2u << 26) | ((base + 0x300) >> 2)); // j tail
    word(0x104, addiu(18, 18, 3));
    word(0x200, (5u << 26) | (16u << 21) | (17u << 16) | 0xFF7Fu); // bne s0,s1,start
    word(0x204, addiu(19, 19, 1));
    word(0x208, (23u << 21) | (31u << 11) | 0x21u); // addu ra,s7,zero
    word(0x20C, (31u << 21) | 8u);                  // jr ra
    word(0x210, addiu(2, 0, 42));
    word(0x300, (31u << 21) | 8u); // jr ra
    word(0x304, addiu(18, 18, 4));
    // A small loop with its backward branch on the next translation page.
    word(0x4FC, addiu(4, 4, 1));
    word(0x500, (5u << 26) | (4u << 21) | (5u << 16) | 0xFFFEu);
    word(0x504, addiu(6, 6, 1));
    word(0x508, (31u << 21) | 8u);
    word(0x50C, addiu(7, 7, 1));
    word(0x520, (31u << 21) | 8u); // next function begins after the loop
    word(0x524, addiu(2, 0, 17));
    // Identical hot and cold stores followed by a load in a delay slot.
    for (auto offset : {0x540u, 0x560u}) {
        word(offset, (43u << 26) | (5u << 21) | (4u << 16));
        word(offset + 4, (31u << 21) | 8u);
        word(offset + 8, (35u << 26) | (5u << 21) | (2u << 16));
    }
    const auto image = recomp::Image::raw(base, std::move(bytes), {0, 0x600});
    auto program = recomp::analyse(
        image, {base, base + 0xF8, base + 0x200, base + 0x300, base + 0x4FC, base + 0x500, base + 0x520, base + 0x540, base + 0x560});
    recomp::CodegenOptions options;
    options.output = argv[1];
    options.unit_bits = 8;
    const std::string_view mode = argv[2];
    options.tail_calls = mode != "trampoline";
    options.record_blocks = mode == "profile";
    if (mode == "trampoline") options.hot_blocks.insert(base + 0x540);
    recomp::generate({{&image, &program}}, options);
}
