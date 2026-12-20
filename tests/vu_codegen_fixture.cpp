#include "vu0_loop.hpp"
#include "vu1_programs.hpp"
#include "ps2/vu_ops.hpp"

#include <array>
#include <filesystem>
#include <format>
#include <fstream>

// No game assets: add to VI2, then store it in the end-delay instruction.
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::array<std::uint8_t, 16384> code{};
    const std::uint32_t instructions[] = {
        // OPMULA and OPMSUB form a cross product. Overwrite one input to
        // exercise simultaneous register reads and the preserved W lanes.
        0x8000033Cu,
        (5u << 16) | (4u << 11) | 0x2FEu,
        0x8000033Cu,
        (4u << 16) | (5u << 11) | (4u << 6) | 0x2Eu,
        (0x08u << 25) | (2u << 16) | (1u << 11) | 7u,
        // MULw.xyz VF03, VF01, VF00.w, paired with the integer add.
        0x40000000u | (14u << 21) | (1u << 11) | (3u << 6) | 0x1Bu,
        (0x05u << 25) | (8u << 21) | (2u << 16),
        0x000002FFu,
    };
    std::memcpy(code.data(), instructions, sizeof instructions);
    const auto pcs = ps2::vu::reachable(code.data(), code.size() - 1, 0);
    const auto key = ps2::vu::program_key(code.data(), pcs, 0);
    std::filesystem::create_directories(argv[1]);
    std::ofstream out(std::filesystem::path(argv[1]) / std::format("{:016X}_0000.bin", key), std::ios::binary);
    out.write(reinterpret_cast<const char *>(code.data()), code.size());
    for (const auto &image : {vu1_products(), vu1_delayed_flags()}) {
        const auto image_key = ps2::vu::program_key(image.data(), ps2::vu::reachable(image.data(), image.size() - 1, 0), 0);
        std::ofstream file(std::filesystem::path(argv[1]) / std::format("{:016X}_0000.bin", image_key), std::ios::binary);
        file.write(reinterpret_cast<const char *>(image.data()), image.size());
        if (!file) return 1;
    }
    const auto vu0 = std::filesystem::path(argv[1]) / "vu0";
    std::filesystem::create_directories(vu0);
    const auto write_vu0 = [&](const auto &image, unsigned entry) {
        const auto image_key = ps2::vu::program_key(image.data(), ps2::vu::reachable(image.data(), image.size() - 1, entry), entry);
        std::ofstream file(vu0 / std::format("{:016X}_{:04X}.bin", image_key, entry), std::ios::binary);
        file.write(reinterpret_cast<const char *>(image.data()), image.size());
        return file.good();
    };
    return out.good() && write_vu0(vu0_fixture(false), 0) && write_vu0(vu0_fixture(true), 0) && write_vu0(vu0_call_image(), 256) &&
                   write_vu0(vu0_routine_image(), 256) && write_vu0(vu0_div_image(), 0) && write_vu0(vu0_limit_image(), 256)
               ? 0
               : 1;
}
