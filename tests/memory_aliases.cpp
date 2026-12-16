#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "hw.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace ps2 {
Cpu g_cpu{};
}
namespace {
unsigned code_changes[2]{};
std::uint32_t io_address = 0;
std::uint64_t io_value = 0;
unsigned io_width = 0;
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
std::uint32_t word(std::uint32_t a) { return a ^ 0xA271B8C3u; }
} // namespace
namespace ps2::vu {
void code_changed(int unit) { ++code_changes[unit]; }
} // namespace ps2::vu
namespace ps2::hw {
std::uint32_t read32(std::uint32_t a) { return word(a); }
std::uint64_t read64(std::uint32_t a) { return (std::uint64_t(word(a)) << 32) | word(a + 4); }
void read128(std::uint32_t a, Reg128 &v) {
    v.d[0] = read64(a);
    v.d[1] = read64(a + 8);
}
void write32(std::uint32_t a, std::uint32_t v) {
    io_address = a;
    io_value = v;
    io_width = 4;
}
void write64(std::uint32_t a, std::uint64_t v) {
    io_address = a;
    io_value = v;
    io_width = 8;
}
void write128(std::uint32_t a, const Reg128 &v) {
    io_address = a;
    io_value = v.d[0];
    io_width = 16;
}
} // namespace ps2::hw

int main() {
    using namespace ps2;
    try {
        constexpr unsigned offsets[] = {0,
                                        1,
                                        2,
                                        3,
                                        7,
                                        15,
                                        16,
                                        31,
                                        32,
                                        kRamSize - 17,
                                        kRamSize - 16,
                                        kRamSize - 15,
                                        kRamSize - 8,
                                        kRamSize - 4,
                                        kRamSize - 1,
                                        kRamSize,
                                        kRamSize + 1,
                                        0x0FFFFFE0u,
                                        0x0FFFFFF0u,
                                        0x0FFFFFFFu};
        const Reg128 value{.d = {0xFEDCBA9876543210ull, 0x0123456789ABCDEFull}};
        unsigned cases = 0;
        for (unsigned base : {0x20000000u, 0x30000000u})
            for (unsigned offset : offsets) {
                const unsigned a = base + offset;
                auto *p = g_ram + physical(a) % kRamSize;
                for (unsigned width : {1u, 2u, 4u, 8u, 16u}) {
                    std::array<std::uint8_t, 32> expected;
                    std::memset(p, 0xA5, expected.size());
                    switch (width) {
                    case 1: slow_st8(a, value.w[0]); break;
                    case 2: slow_st16(a, value.w[0]); break;
                    case 4: slow_st32(a, value.w[0]); break;
                    case 8: slow_st64(a, value.d[0]); break;
                    case 16: slow_st128(a, value); break;
                    }
                    std::memcpy(expected.data(), p, expected.size());
                    std::memset(p, 0xA5, expected.size());
                    switch (width) {
                    case 1:
                        st8(a, value.w[0]);
                        check(ld8(a) == std::uint8_t(value.w[0]), "Byte alias read");
                        break;
                    case 2:
                        st16(a, value.w[0]);
                        check(ld16(a) == std::uint16_t(value.w[0]), "Halfword alias read");
                        break;
                    case 4:
                        st32(a, value.w[0]);
                        check(ld32(a) == value.w[0], "Word alias read");
                        break;
                    case 8:
                        st64(a, value.d[0]);
                        check(ld64(a) == value.d[0], "Doubleword alias read");
                        break;
                    case 16: {
                        st128(a, value);
                        Reg128 got{};
                        ld128(a, got);
                        check(!std::memcmp(&got, &value, 16), "Quadword alias read");
                        break;
                    }
                    }
                    check(!std::memcmp(expected.data(), p, expected.size()), "Store changed bytes outside reference span");
                    ++cases;
                }
            }
        // These addresses must continue through hardware and VU dispatch.
        st64(0x10000008, value.d[0]);
        check(io_width == 8 && io_address == 0x10000008 && io_value == value.d[0], "Hardware doubleword write bypassed");
        check(ld64(0x10000008) == hw::read64(0x10000008), "Hardware doubleword read bypassed");
        st128(0x10000010, value);
        check(io_width == 16 && io_address == 0x10000010 && io_value == value.d[0], "Hardware quadword write bypassed");
        Reg128 got{}, expected{};
        ld128(0x10000010, got);
        hw::read128(0x10000010, expected);
        check(!std::memcmp(&got, &expected, 16), "Hardware quadword read bypassed");
        for (unsigned base : {0x11000000u, 0x91000000u, 0xB1000000u}) {
            st64(base, value.d[0]);
            st128(base + 0x8000, value);
            st128(base + 0x4000, value);
            st64(base + 0xC000, value.d[0]);
        }
        check(code_changes[0] == 3 && code_changes[1] == 3, "VU code invalidation or data routing changed");
        std::printf("PASS %u RAM alias boundary cases and hardware/VU routing\n", cases);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
