#include "iop/disc_transfer.hpp"

#include <cstdlib>

namespace {
void check(bool ok) {
    if (!ok) std::abort();
}
void *destination;
std::uint32_t watch_address, length, decoded;
bool closed;
} // namespace

namespace ps2 {
std::uint8_t g_ram[kRamSize];
void watch_span(std::uint32_t at, std::uint32_t size, const char *via) {
    check(std::strcmp(via, "cdvd:read") == 0);
    watch_address = at;
    length = size;
}
namespace disc {
bool read(std::uint32_t sector, std::uint32_t count, void *out) {
    check(sector == 77 && count == 1);
    destination = out;
    if (closed) return false;
    std::memset(out, 0x3a, kSector / 2);
    std::memset(static_cast<std::uint8_t *>(out) + kSector / 2, 0, kSector / 2);
    return true;
}
} // namespace disc
namespace iop {
std::uint8_t g_ram[kRamSize];
void write8(std::uint32_t addr, std::uint8_t value) {
    ++decoded;
    if (is_ram(phys(addr))) *ram_ptr(addr) = value;
}
} // namespace iop
} // namespace ps2

int main() {
    using namespace ps2::iop::kernel;
    namespace io = ps2::iop;
    constexpr auto sector = ps2::disc::kSector;
    constexpr auto end = io::kRamSize;
    std::memset(io::g_ram, 0xff, end);
    read_to_iop(77, 1, 0x80600000 + end - sector);
    check(destination == io::g_ram + end - sector && !decoded);
    check(io::g_ram[end - sector] == 0x3a && !io::g_ram[end - 1]);
    read_to_iop(77, 1, end - 1);
    check(decoded == sector && io::g_ram[end - 1] == 0x3a && io::g_ram[0] == 0x3a);
    read_to_iop(77, 1, 0x1f800000);
    check(decoded == 2 * sector);
    ps2::g_ram[0] = 0xff;
    read_to_ee(77, 1, 0x80000004);
    check(destination == ps2::g_ram + 4 && watch_address == 4 && length == sector);
    check(ps2::g_ram[4] == 0x3a && !ps2::g_ram[4 + sector - 1]);
    read_to_ee(77, 1, ps2::kRamSize - 1);
    check(watch_address == ps2::kRamSize - 1 && length == 1);
    check(ps2::g_ram[watch_address] == 0x3a && ps2::g_ram[0] == 0xff);
    closed = true;
    read_to_ee(77, 1, 0);
    read_to_iop(77, 1, 0);
    for (unsigned i = 0; i < sector; ++i) check(!ps2::g_ram[i] && !io::g_ram[i]);
}
