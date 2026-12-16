#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
void put32(Bytes &b, std::size_t at, std::uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) b.at(at + i) = static_cast<std::uint8_t>(n >> (8 * i));
}
void put16(Bytes &b, std::size_t at, std::uint16_t n) {
    b.at(at) = static_cast<std::uint8_t>(n);
    b.at(at + 1) = static_cast<std::uint8_t>(n >> 8);
}
struct Segment {
    std::uint32_t offset, address, filesz, memsz, type = 1;
};
Bytes fixture(const std::vector<Segment> &segments, std::uint16_t stride = 32) {
    Bytes b(1024, 0);
    const std::uint8_t ident[] = {0x7F, 'E', 'L', 'F', 1, 1, 1};
    std::copy(std::begin(ident), std::end(ident), b.begin());
    put16(b, 16, 2);
    put16(b, 18, 8);
    put32(b, 20, 1);
    put32(b, 24, 0x80001008);
    put32(b, 28, 64);
    put16(b, 40, 52);
    put16(b, 42, stride);
    put16(b, 44, segments.size());
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const auto &s = segments[i];
        const auto at = 64 + i * stride;
        put32(b, at, s.type);
        put32(b, at + 4, s.offset);
        put32(b, at + 8, s.address);
        put32(b, at + 16, s.filesz);
        put32(b, at + 20, s.memsz);
        if (s.type == 1)
            for (unsigned j = 0; j < s.filesz; ++j) b.at(s.offset + j) = (j * 17 + i * 39 + 3) & 255;
    }
    return b;
}
} // namespace

int main() {
    try {
        namespace fs = std::filesystem;
        struct Scratch {
            fs::path directory =
                fs::temp_directory_path() / ("ps2-elf-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            Scratch() { check(fs::create_directory(directory), "Cannot create ELF test directory"); }
            ~Scratch() {
                std::error_code e;
                fs::remove_all(directory, e);
            }
        } scratch;
        const auto file = (scratch.directory / "fixture.elf").string();
        const auto write = [&](const Bytes &b) {
            std::ofstream out(file, std::ios::binary);
            out.write(reinterpret_cast<const char *>(b.data()), b.size());
            check(bool(out), "Cannot write ELF fixture");
        };
        Bytes expected(ps2::kRamSize, 0xA5);
        unsigned accepted = 0, rejected = 0;
        const auto valid = [&](const std::vector<Segment> &segments, const std::vector<std::uint32_t> &destinations,
                               std::uint16_t stride = 32) {
            auto b = fixture(segments, stride);
            write(b);
            std::fill(expected.begin(), expected.end(), 0xA5);
            std::fill_n(ps2::g_ram, ps2::kRamSize, 0xA5);
            for (std::size_t i = 0; i < segments.size(); ++i) {
                const auto &s = segments[i];
                if (s.type != 1) continue;
                const auto dest = destinations.at(i);
                std::copy_n(b.begin() + s.offset, s.filesz, expected.begin() + dest);
                std::fill(expected.begin() + dest + s.filesz, expected.begin() + dest + s.memsz, 0);
            }
            std::uint32_t entry = 0;
            check(ps2::load_elf(file, entry), "Valid ELF rejected");
            check(entry == 0x80001008, "ELF entry changed");
            check(std::equal(expected.begin(), expected.end(), ps2::g_ram), "Loaded RAM differs, including BSS or untouched bytes");
            ++accepted;
        };
        valid({{512, 0x1000, 33, 64}, {0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0, 4}}, {0x1000, 0});
        valid({{512, 0x1000, 16, 32}, {768, 0x1010, 8, 16}}, {0x1000, 0x1010});
        valid({{1024, 0x2000, 0, 4096}}, {0x2000});
        valid({{1020, ps2::kRamSize - 8, 4, 8}}, {ps2::kRamSize - 8});
        valid({{512, 0x80001000, 3, 8}, {600, 0xA0002000, 4, 8}, {700, 0x20003000, 5, 8}, {800, 0x30004000, 6, 8}},
              {0x1000, 0x2000, 0x3000, 0x4000});
        valid({{512, 0x1000, 16, 32}, {768, 0x4000, 16, 32}}, {0x1000, 0x4000}, 40);
        valid({{1024, ps2::kRamSize, 0, 0}}, {ps2::kRamSize});
        valid({{1000, 0x1000, 24, 24}}, {0x1000});

#if !defined(__EMSCRIPTEN__) && (defined(__unix__) || defined(__APPLE__))
        // Exercise a real sparse file beyond signed 32-bit offsets without
        // allocating its holes in memory. Browser MEMFS has different limits.
        {
            auto b = fixture({{512, 0x3000, 16, 32}});
            constexpr std::uint32_t offset = 0x80000200u;
            put32(b, 64 + 4, offset);
            {
                std::ofstream out(file, std::ios::binary);
                out.write(reinterpret_cast<const char *>(b.data()), 512);
                out.seekp(static_cast<std::streamoff>(offset));
                out.write(reinterpret_cast<const char *>(b.data() + 512), 16);
                check(bool(out), "Cannot write sparse ELF fixture");
            }
            std::fill_n(ps2::g_ram, ps2::kRamSize, 0xA5);
            std::fill(expected.begin(), expected.end(), 0xA5);
            std::copy_n(b.begin() + 512, 16, expected.begin() + 0x3000);
            std::fill_n(expected.begin() + 0x3010, 16, 0);
            std::uint32_t entry = 0;
            check(ps2::load_elf(file, entry) && entry == 0x80001008, "ELF segment beyond signed 32-bit offset was rejected");
            check(std::equal(expected.begin(), expected.end(), ps2::g_ram), "Sparse ELF payload or BSS changed");
            ++accepted;
        }
#endif

        const auto reject = [&](const Bytes &b) {
            write(b);
            std::uint32_t entry = 0xDEADBEEF;
            check(!ps2::load_elf(file, entry), "Malformed ELF accepted");
            check(entry == 0xDEADBEEF, "Failed ELF load published an entry");
            check(std::equal(expected.begin(), expected.end(), ps2::g_ram), "Invalid later header modified RAM before validation finished");
            ++rejected;
        };
        const auto base = fixture({{512, 0x1000, 16, 32}, {768, 0x2000, 16, 32}});
        std::copy_n(ps2::g_ram, ps2::kRamSize, expected.begin());
        for (unsigned length : {0, 4, 51, 95, 127}) reject(Bytes(base.begin(), base.begin() + length));
        for (auto [at, value] : std::vector<std::pair<unsigned, unsigned>>{{0, 0}, {4, 2}, {5, 2}, {6, 0}, {20, 0}}) {
            auto b = base;
            b[at] = value;
            reject(b);
        }
        for (auto [at, value] :
             std::vector<std::pair<unsigned, unsigned>>{{40, 20}, {42, 0}, {42, 16}, {42, 31}, {44, 0}, {44, 65535}, {42, 65535}}) {
            auto b = base;
            put16(b, at, value);
            reject(b);
        }
        for (auto [at, value] : std::vector<std::pair<unsigned, std::uint32_t>>{{28, 1025},
                                                                                {28, 0xFFFFFFFF},
                                                                                {96 + 4, 1025},
                                                                                {96 + 4, 0xFFFFFFFF},
                                                                                {96 + 8, ps2::kRamSize + 1},
                                                                                {96 + 8, ps2::kRamSize - 16},
                                                                                {96 + 8, 0xFFFFFFFF},
                                                                                {96 + 16, 33},
                                                                                {96 + 16, 0xFFFFFFFF},
                                                                                {96 + 20, 0xFFFFFFFF}}) {
            auto b = base;
            put32(b, at, value);
            reject(b);
        }
        auto no_load = base;
        put32(no_load, 64, 4);
        put32(no_load, 96, 4);
        reject(no_load);
        std::uint32_t entry = 0xDEADBEEF;
        check(!ps2::load_elf((scratch.directory / "missing").string(), entry) && entry == 0xDEADBEEF,
              "Missing ELF accepted or changed entry");
        std::fill_n(ps2::g_ram, ps2::kRamSize, 0);
        std::printf("PASS: %u valid ELF layouts, %u malformed files, missing file, whole RAM, overlap, BSS, aliases and entry\n", accepted,
                    rejected);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
