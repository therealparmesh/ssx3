#include "gs/gif.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"
#include "gs/gpu/readback_cache.hpp"
#include "gs/gpu/transfer_range.hpp"
#include "gs/gpu/upload_history.hpp"
#include "hw.hpp"
#include "iop/sio2.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "../host/pad_input.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(__unix__) || defined(__APPLE__)
#include <csignal>
#include <sys/resource.h>
#endif

namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);
}

namespace {

void expect(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

void packed_vertices_match_scalar() {
    using namespace ps2::gs;
    const State saved = g_state;
    const auto generation = g_setup_generation;
    unsigned seed = 342636;
    for (unsigned n = 1; n <= 128; ++n) {
        std::array<ps2::Reg128, 3 * 128> stream{};
        for (auto &q : stream)
            for (auto &w : q.w) w = seed = seed * 1664525u + 1013904223u;
        // Alternate strips and fans, with no raster target. Also exercise
        // a drawing vertex before the first complete triangle.
        for (unsigned i = 1; i < n; ++i) stream[3 * i + 2].w[3] |= 0x8000u;
        State initial{};
        initial.prim = 4 + (n & 1);
        initial.uv = 0x12345678;
        g_state = initial;
        for (unsigned i = 0; i < n; ++i) {
            write_packed(2, stream[3 * i]);
            write_packed(1, stream[3 * i + 1]);
            write_packed(4, stream[3 * i + 2]);
        }
        const State expected = g_state;
        g_state = initial;
        write_textured_vertices(reinterpret_cast<const std::uint8_t *>(stream.data()), n);
        expect(!std::memcmp(&expected, &g_state, sizeof(State)) && generation == g_setup_generation,
               "Packed textured vertices changed GS state");
    }
    g_state = saved;
}

void swizzle_tables_match_pixel_addresses() {
    using namespace ps2::gs;
    expect(init(), "Could not initialize GS swizzle tables");
    struct Format {
        std::uint32_t psm, width, height, bits;
    };
    constexpr Format formats[] = {
        {PSMCT32, 64, 32, 32}, {PSMZ32, 64, 32, 32},  {PSMCT16, 64, 64, 16}, {PSMCT16S, 64, 64, 16},
        {PSMZ16, 64, 64, 16},  {PSMZ16S, 64, 64, 16}, {PSMT8, 128, 64, 8},   {PSMT4, 128, 128, 4},
    };
    std::vector<std::uint32_t> tables(100000, 0xCCCCCCCC);
    swizzle_tables(tables);
    expect(tables.size() == 45056, "GS swizzle table size changed");
    std::size_t offset = 0;
    for (const auto &format : formats) {
        std::vector<std::uint32_t> addresses(format.width * format.height);
        // Label each physical word/halfword/byte/nibble by its address, then
        // recover it through the renderer's existing pixel-reading API. Small
        // pixel formats need several passes to encode all address bits.
        for (unsigned shift = 0; shift < 16; shift += std::min(format.bits, 16u)) {
            const unsigned units = 8192 * 8 / format.bits;
            for (unsigned i = 0; i < units; ++i) {
                const std::uint32_t value = i >> shift;
                if (format.bits == 32)
                    std::memcpy(memory() + i * 4, &value, 4);
                else if (format.bits == 16) {
                    const std::uint16_t half = static_cast<std::uint16_t>(value);
                    std::memcpy(memory() + i * 2, &half, 2);
                } else if (format.bits == 8)
                    memory()[i] = static_cast<std::uint8_t>(value);
                else if (!(i & 1u))
                    memory()[i / 2] = static_cast<std::uint8_t>(value & 15u);
                else
                    memory()[i / 2] |= static_cast<std::uint8_t>((value & 15u) << 4);
            }
            for (unsigned y = 0; y < format.height; ++y)
                for (unsigned x = 0; x < format.width; ++x) addresses[y * format.width + x] |= read_pixel(format.psm, 0, 1, x, y) << shift;
        }
        for (auto address : addresses) {
            const auto expected = format.bits == 4 ? address : address * (format.bits / 8);
            expect(tables[offset++] == expected, "GS swizzle words no longer match pixel addresses");
        }
    }
    expect(offset == tables.size(), "GS swizzle table formats lost their boundaries");
    const auto first = tables;
    swizzle_tables(tables);
    expect(tables == first, "Repeated GS swizzle table build changed output");
}

void state_files_preserve_binary_data() {
    namespace fs = std::filesystem;
    struct Scratch {
        fs::path path =
            fs::temp_directory_path() / ("ps2-state-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        Scratch() { expect(fs::create_directory(path), "Could not create state test directory"); }
        ~Scratch() {
            std::error_code error;
            fs::remove_all(path, error);
        }
    } scratch;
    const auto first = (scratch.path / "first.state").string(), second = (scratch.path / "second.state").string();
    const auto read = [](const std::string &path) {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        expect(bool(input), "Could not open saved state");
        const auto size = input.tellg();
        expect(size > 0, "Saved state is empty");
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        input.seekg(0);
        input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        expect(bool(input), "Saved state was truncated");
        return bytes;
    };
    ps2::g_cpu.r[3].w[0] = 0x1234ABCD;
    for (std::size_t i = 0; i < ps2::kRamSize; ++i) ps2::g_ram[i] = static_cast<std::uint8_t>(i * 31 + 17);
    const std::vector<std::uint8_t> ram(ps2::g_ram, ps2::g_ram + ps2::kRamSize);
    expect(ps2::save_state(first), "Could not save state file");
    const auto bytes = read(first);
    ps2::g_cpu.r[3].w[0] = 0;
    std::fill_n(ps2::g_ram, ps2::kRamSize, 0xCD);
    expect(ps2::load_state(first), "Could not reload state file");
    expect(ps2::g_cpu.r[3].w[0] == 0x1234ABCD && std::equal(ram.begin(), ram.end(), ps2::g_ram), "File load changed CPU/RAM state");
    expect(ps2::save_state(second) && read(second) == bytes, "State file round trip changed serialized bytes");
    expect(!ps2::load_state((scratch.path / "missing.state").string()), "Missing state file reported success");
    expect(!ps2::load_state(scratch.path.string()), "State read error reported success");
    expect(ps2::g_cpu.r[3].w[0] == 0x1234ABCD && std::equal(ram.begin(), ram.end(), ps2::g_ram), "Failed file open/read changed the guest");
    expect(!ps2::save_state((scratch.path / "missing" / "state").string()), "Failed state open reported success");
#ifdef __linux__
    expect(!ps2::save_state("/dev/full"), "Failed state write reported success");
#endif
}

void controller_snapshots() {
    static web::PadInput pads[2];
    static std::uint32_t seen[2]{};
    ps2::iop::sio2::reset();
    ps2::set_pad_sampler([](int port) { pads[port].sample(port, seen[port]); });
    auto poll = [](unsigned port, unsigned op = 0x42) {
        namespace sio = ps2::iop::sio2;
        sio::write(0x1F808268, 0xC);
        sio::write(0x1F808200, port | (2u << 8) | (21u << 18));
        sio::write(0x1F808260, 1);
        sio::write(0x1F808260, op);
        std::array<std::uint8_t, 21> response{};
        for (auto &byte : response) byte = static_cast<std::uint8_t>(sio::read(0x1F808264));
        return response;
    };
    expect(poll(1)[1] == 0xFF, "Player two starts disconnected");
    pads[1].buttons = 0x14100;
    pads[1].axes = 0x40BFFF00;
    pads[1].pressure[2] = 0xFFFFFF99;
    pads[1].sequence = 2;
    poll(1, 0x4F);
    const auto first = poll(1);
    expect(first[1] == 0x79 && first[3] == 0xFF && first[4] == 0xBE && first[5] == 0 && first[6] == 255 && first[7] == 191 &&
               first[8] == 64 && first[15] == 255 && first[19] == 153,
           "The first connected poll must include both sticks, buttons and pressure");
    pads[1].sequence = 3;
    pads[1].buttons = 0x10100;
    pads[1].axes = 0x80007F80;
    pads[1].pressure[2] = 0xFFFFFF01;
    expect(poll(1) == first, "A poll during publication must keep the entire previous sample");
    pads[1].sequence = 4;
    const auto second = poll(1);
    expect(second[4] == 0xFE && second[7] == 0 && second[15] == 0 && second[19] == 1, "New sample missed the next poll");
    expect(poll(0)[4] == 255, "Player two changed player one");
    pads[1].neutral();
    const auto paused = poll(1);
    expect(paused[1] == 0x79 && paused[4] == 255 && paused[7] == 128 && paused[19] == 0, "Pause did not neutralize the pad");
    pads[1].buttons = 0;
    pads[1].sequence = 8;
    expect(poll(1)[1] == 0xFF, "Disconnected controller still answered");
    ps2::set_pad_sampler(nullptr);
    ps2::iop::sio2::reset();
}

void memory_card_retries_failed_writes(bool partial = false) {
    namespace fs = std::filesystem;
    struct Scratch {
        fs::path path =
            fs::temp_directory_path() / ("ps2-card-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        Scratch() { expect(fs::create_directory(path), "Could not create card test directory"); }
        ~Scratch() {
            std::error_code error;
            fs::remove_all(path, error);
        }
    } scratch;
    const auto directory = scratch.path / "card", hidden = scratch.path / "temporarily-unavailable";
    fs::create_directory(directory);
    const auto file = directory / "Mcd001.ps2";
    std::vector<std::uint8_t> original(528u * 0x4000u, partial ? 0xFF : 0x7A);
    if (partial)
        for (unsigned i = 0; i < 17; ++i) original[i] = static_cast<std::uint8_t>(i * 13 + 7);
    const auto original_size = partial ? 17 : original.size();
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char *>(original.data()), original_size);
    }
    unsigned saved = 0, failures = 0;
    ps2::g_options.memcard_path = file.string();
    ps2::g_options.on_memcard_saved = [&] {
        expect(ps2::memory_card_pending(), "Card settled before notifying the host");
        ++saved;
    };
    ps2::g_options.on_memcard_save_failed = [&] { ++failures; };
    ps2::iop::sio2::reset();
    const auto command = [](std::initializer_list<std::uint8_t> bytes) {
        ps2::iop::sio2::write(0x1F808268, 0xC);
        ps2::iop::sio2::write(0x1F808200, 2u | (static_cast<std::uint32_t>(bytes.size()) << 8) | (8u << 18));
        for (auto byte : bytes) ps2::iop::sio2::write(0x1F808260, byte);
    };
    command({0x81, 0x22, 0, 0, 0, 0});
    command({0x81, 0x42, 3, 1, 2, 3});
    expect(ps2::memory_card_pending(), "Pending card writes were invisible before the quiet interval");
    const auto *pending_flag = ps2::memory_card_pending_flag();
    expect(pending_flag->load(), "Shared card status missed a native write");
    fs::rename(directory, hidden);
    for (int i = 0; i < 50; ++i) ps2::iop::sio2::flush_cards();
    expect(saved == 0, "Failed card save reported success");
    expect(failures == 1, "Card write failure was not reported");
    expect(ps2::memory_card_pending(), "Failed card write lost its pending status");
    fs::rename(hidden, directory);
    expect(fs::file_size(file) == original_size, "Failed save changed the previous card length");
    {
        std::vector<std::uint8_t> previous(original_size);
        std::ifstream in(file, std::ios::binary);
        in.read(reinterpret_cast<char *>(previous.data()), previous.size());
        expect(bool(in) && std::equal(previous.begin(), previous.end(), original.begin()), "Failed save changed the previous card bytes");
    }
    for (int i = 0; i < 50; ++i) ps2::iop::sio2::flush_cards();
    expect(saved == 1, "Card write failure discarded the pending save instead of retrying");
    expect(!ps2::memory_card_pending(), "Completed card write stayed pending");
    expect(pending_flag == ps2::memory_card_pending_flag() && !pending_flag->load(),
           "Shared card status did not retain its identity or settle");
    std::vector<std::uint8_t> contents(original.size());
    {
        std::ifstream in(file, std::ios::binary);
        in.read(reinterpret_cast<char *>(contents.data()), contents.size());
        expect(in.good(), "Retried card save was truncated");
    }
    auto expected = original;
    expected[0] = 1;
    expected[1] = 2;
    expected[2] = 3;
    expect(contents == expected, "Retried card save lost game data");

    const auto read_card = [&] {
        expect(fs::file_size(file) == original.size(), "Card file length changed");
        std::vector<std::uint8_t> bytes(original.size());
        std::ifstream in(file, std::ios::binary);
        in.read(reinterpret_cast<char *>(bytes.data()), bytes.size());
        expect(in.good(), "Could not read the saved card");
        return bytes;
    };
    const auto backup = directory / "previous.ps2";
    fs::rename(file, backup);
    fs::create_directory(file);
    {
        std::ofstream sentinel(file / "keep");
        sentinel << "do not remove";
    }
    command({0x81, 0x22, 0, 0, 0, 0});
    command({0x81, 0x42, 1, 4});
    for (int i = 0; i < 50; ++i) ps2::iop::sio2::flush_cards();
    expect(saved == 1 && failures == 2, "Card replacement failure reported success or failed to notify");
    expect(fs::exists(file / "keep"), "Failed replacement removed the destination directory");
    expect(!fs::exists(file.string() + ".tmp"), "Failed replacement left a partial temporary card");
    fs::remove(file / "keep");
    fs::remove(file);
    fs::rename(backup, file);
    expect(read_card() == expected, "Failed replacement changed the previous card");
    for (int i = 0; i < 50; ++i) ps2::iop::sio2::flush_cards();
    expected[0] = 4;
    expect(saved == 2 && read_card() == expected, "Card replacement was not retried correctly");

#if defined(__unix__) || defined(__APPLE__)
    command({0x81, 0x22, 0, 0, 0, 0});
    command({0x81, 0x42, 1, 9});
    {
        struct FileSizeLimit {
            struct rlimit previous{};
            using Handler = void (*)(int);
            Handler handler;
            FileSizeLimit() {
                expect(getrlimit(RLIMIT_FSIZE, &previous) == 0, "Could not read file-size limit");
                handler = std::signal(SIGXFSZ, SIG_IGN);
                auto limit = previous;
                limit.rlim_cur = 4096;
                expect(setrlimit(RLIMIT_FSIZE, &limit) == 0, "Could not set test file-size limit");
            }
            ~FileSizeLimit() {
                setrlimit(RLIMIT_FSIZE, &previous);
                std::signal(SIGXFSZ, handler);
            }
        } limit;
        for (int i = 0; i < 50; ++i) ps2::iop::sio2::flush_cards();
    }
    expect(saved == 2 && failures == 3, "Partial file write reported a completed save");
    expect(read_card() == expected, "Partial file write damaged the previous card");
    expect(!fs::exists(file.string() + ".tmp"), "Partial write left a temporary card");
    for (int i = 0; i < 50; ++i) ps2::iop::sio2::flush_cards();
    expected[0] = 9;
    expect(saved == 3 && read_card() == expected, "Partial card write was not retried correctly");
#endif
    const auto completed = saved;
    for (int i = 0; i < 100; ++i) ps2::iop::sio2::flush_cards();
    expect(saved == completed, "Clean card was saved again");
    ps2::g_options.on_memcard_saved = {};
    ps2::g_options.on_memcard_save_failed = {};
    ps2::g_options.memcard_path.clear();
}

void transfer_ranges_cover_aliases() {
    using namespace ps2::gs;
    using gpu::pages, gpu::PreOp, gpu::uploads_overlap;
    const auto upload = [](Psm psm, unsigned bw, unsigned x, unsigned y, unsigned w = 1, unsigned h = 1, unsigned bp = 0) {
        PreOp op;
        op.rec[0] = bp;
        op.rec[1] = bw;
        op.rec[2] = psm;
        op.x0 = x;
        op.x1 = x + w - 1;
        op.y0 = y;
        op.y1 = y + h - 1;
        op.range = pages(bp, bw, psm, x, y, op.x1, op.y1);
        return op;
    };
    const auto origin = upload(PSMCT32, 1, 0, 0);
    expect(uploads_overlap(origin, upload(PSMCT32, 1, 2047, 0, 2)), "Upload missed the first column after X wrap");
    expect(uploads_overlap(origin, upload(PSMCT32, 1, 0, 2047, 1, 2)), "Upload missed the first row after Y wrap");
    expect(uploads_overlap(origin, upload(PSMCT32, 1, 64, 0, 1, 1, 16352)), "Upload missed page zero after VRAM wrap");
    expect(uploads_overlap(origin, upload(PSMCT32, 1, 0, 0, 1, 1, 16383)), "Unaligned upload missed the wrapped end page");
    const auto wrapped = gpu::page_span(0x3FF0, 1, PSMCT32, 0, 0, 0, 0);
    expect(wrapped.first == kMemorySize - 4096 && wrapped.end == kMemorySize + 4096 && wrapped.hazards().lo == 0,
           "A small wrap must cover both aliases without dirtying all VRAM");
    expect(!uploads_overlap(origin, upload(PSMCT32, 1, 0, 0, 1, 1, 16352)), "Exact VRAM boundary treated as wrap");
    expect(!uploads_overlap(origin, upload(PSMCT32, 1, 1, 0)), "Disjoint columns in one page should batch");
    expect(!uploads_overlap(origin, upload(PSMCT32, 1, 0, 1)), "Disjoint rows in one page should batch");
    for (auto psm : {PSMCT32, PSMCT16, PSMT8, PSMT4}) {
        const bool indexed = psm == PSMT8 || psm == PSMT4;
        const unsigned width = indexed ? 128 : 64, bw = indexed ? 3 : 1;
        const unsigned height = psm == PSMCT32 ? 32 : psm == PSMT4 ? 128 : 64;
        auto right = upload(psm, bw, width, 0), below = upload(psm, bw, 0, height);
        expect(uploads_overlap(right, below), "Over-wide transfer aliased the next row");
        right.image = below.image = 1;
        expect(uploads_overlap(below, right), "Over-wide image chunks must stay ordered");
    }
    auto first = upload(PSMCT32, 1, 0, 0, 2);
    first.image = 1;
    first.rec[5] = 2;
    first.rec[7] = 1;
    auto second = first;
    second.rec[6] = 1;
    expect(!uploads_overlap(first, second), "Disjoint portions of a normal split row should batch");
}

void readback_cache_tracks_gpu_writes() {
    using Cache = ps2::gs::gpu::ReadbackCache;
    Cache cache;
    cache.reset_zero();
    std::array<std::uint8_t, 16> zero;
    zero.fill(0xA5);
    expect(cache.copy(Cache::size - zero.size(), zero.size(), zero.data()), "Initial zero VRAM must be valid through its last page");
    expect(zero == std::array<std::uint8_t, 16>{}, "Initial VRAM bytes must be zero");
    cache.clear();
    std::vector<std::uint8_t> input(Cache::size, 0x5A), output(Cache::page_size * 2);
    expect(!cache.copy(0, 1, output.data()), "Empty readback cache returned data");
    cache.store(0, Cache::size, input.data());
    expect(cache.copy(0, output.size(), output.data()) && output.front() == 0x5A && output.back() == 0x5A,
           "Completed readback was not cached");
    cache.invalidate(Cache::page_size - 1, Cache::page_size + 1);
    expect(!cache.copy(0, 1, output.data()) && !cache.copy(Cache::page_size, 1, output.data()),
           "Unaligned GPU write missed a touched page");
    expect(cache.copy(Cache::page_size * 2, 1, output.data()), "GPU write invalidated an unrelated page");
    cache.store(1, Cache::page_size - 1, input.data());
    expect(!cache.copy(1, 1, output.data()), "Partial readback marked an incomplete page valid");
    cache.store(0, Cache::page_size, input.data());
    expect(cache.copy(0, 1, output.data()), "Full page readback did not repair invalidation");
    cache.invalidate(Cache::size - 1, Cache::size + 1);
    expect(!cache.copy(0, 1, output.data()) && !cache.copy(Cache::size - 1, 1, output.data()), "Wrapped GPU write missed a touched page");
    expect(!cache.copy(Cache::size - 1, 2, output.data()), "Out-of-range readback was accepted");
    cache.store(0, Cache::size, input.data());
    cache.invalidate(256, Cache::size + 256ull);
    expect(!cache.copy(Cache::page_size * 2, 1, output.data()), "Full VRAM write retained cached data");
}

void upload_history_survives_capacity_pressure() {
    ps2::gs::gpu::UploadHistory<1> colliding;
    for (const auto key : {0ull, 1ull, 2ull, ~0ull}) {
        expect(!colliding.seen_before(key), "Distinct upload was reported as repeated");
        expect(colliding.seen_before(key), "Repeated upload was not admitted");
    }
    expect(!colliding.seen_before(3), "History collision admitted a different upload");
    expect(colliding.seen_before(~0ull), "Local replacement forgot an unrelated recent upload");
    expect(!colliding.seen_before(0), "Displaced history key was falsely recognized");
    expect(colliding.seen_before(0), "Displaced upload was not recognized when repeated again");

    ps2::gs::gpu::UploadHistory<> history;
    // The former table cleared every entry at 65,537 distinct uploads. Retain
    // recent history through repeated saturation instead of restarting it.
    for (std::uint64_t i = 1; i <= 200000; ++i) {
        const auto key = i * 0x9E3779B97F4A7C15ull;
        expect(!history.seen_before(key), "Unique upload matched a different history key");
        expect(history.seen_before(key), "Capacity pressure lost the newest upload");
    }
}

void feed(std::vector<std::uint32_t> words) {
    while (words.size() % 4) words.push_back(0);
    ps2::vif::transfer(1, reinterpret_cast<const std::uint8_t *>(words.data()), static_cast<std::uint32_t>(words.size() / 4));
}

void packed_colours_bypass_stmod() {
    for (const std::uint32_t mode : {1u, 2u, 3u}) {
        ps2::vif::reset();
        std::memset(ps2::g_vu1_mem, 0, 16384);
        feed({0x30000000, 1, 2, 3, 4, 0x01000101, 0x05000000 | mode, 0x6F010000, 0xFFFF});
        std::array<std::uint32_t, 4> got{};
        std::memcpy(got.data(), ps2::g_vu1_mem, 16);
        expect(got == std::array<std::uint32_t, 4>{248, 248, 248, 128}, "V4-5 colour was changed by STMOD");
        for (unsigned lane = 0; lane < 4; ++lane)
            expect(ps2::vif::read(1, 0x100 + lane * 16) == lane + 1, "V4-5 colour changed the row register");
    }
}

void packed_colour_cycles() {
    using Lanes = std::array<std::uint32_t, 4>;
    const auto read = [](unsigned index) {
        Lanes lanes;
        std::memcpy(lanes.data(), ps2::g_vu1_mem + 16 * index, 16);
        return lanes;
    };
    for (unsigned usn : {0u, 0x4000u}) {
        ps2::vif::reset();
        std::memset(ps2::g_vu1_mem, 0xA5, 16384);
        // Three colours, one skipped vector per write, wrapping at 1024.
        feed({0x01000102, 0x05000002, 0x6F0303FF | usn, 0x83E0001F, 0xFFFF7C00});
        expect(read(1023) == Lanes{248, 0, 0, 0}, "Packed red at end of memory");
        expect(read(1) == Lanes{0, 248, 0, 128}, "Packed green or alpha lost after wrap");
        expect(read(3) == Lanes{0, 0, 248, 0}, "Odd packed colour count");
        for (auto i : {0u, 2u, 4u, 5u}) expect(read(i) == Lanes{0xA5A5A5A5, 0xA5A5A5A5, 0xA5A5A5A5, 0xA5A5A5A5}, "Skipped vector changed");
    }
    // Fill and mask still need the general path.
    feed({0x30000000, 10, 20, 30, 40, 0x01000201, 0x6F020000, 0x8000});
    expect(read(1) == Lanes{10, 20, 30, 40}, "Packed colour fill ignored the row");
    feed({0x01000101, 0x20000000, 1, 0x7F010000, 0xFFFF});
    expect(read(0) == Lanes{10, 248, 248, 128}, "Packed colour ignored the write mask");
}

void mode_three_updates_row() {
    ps2::vif::reset();
    std::memset(ps2::g_vu1_mem, 0, 16384);
    feed({0x01000101, 0x05000003, 0x6C010000, 11, 22, 33, 44, 0x05000001, 0x6C010001, 1, 2, 3, 4});
    std::array<std::uint32_t, 4> got{};
    std::memcpy(got.data(), ps2::g_vu1_mem + 16, 16);
    expect(got == std::array<std::uint32_t, 4>{12, 24, 36, 48}, "STMOD 3 did not seed the following offset unpack");
}

void contiguous_unpack_wraps_and_preserves_padding_state() {
    for (const std::uint32_t start : {0u, 1023u}) {
        ps2::vif::reset();
        std::memset(ps2::g_vu1_mem, 0xA5, 16384);
        std::vector<std::uint32_t> words{0x01000101, 0x6C000000 | start}; // NUM=0 means 256 vectors
        for (unsigned i = 0; i < 1024; ++i) words.push_back(0x12340000u + i);
        feed(words);
        for (unsigned vector = 0; vector < 1024; ++vector) {
            const unsigned offset = (vector + 1024 - start) % 1024;
            for (unsigned lane = 0; lane < 4; ++lane) {
                std::uint32_t got;
                std::memcpy(&got, ps2::g_vu1_mem + vector * 16 + lane * 4, 4);
                const auto expected = offset < 256 ? 0x12340000u + offset * 4 + lane : 0xA5A5A5A5u;
                expect(got == expected, "Contiguous unpack corrupted wrapped or untouched VU memory");
            }
        }
        expect(ps2::vif::read(1, 0x80) == 0, "Padding NOP did not update CODE");
    }
    // An interrupting NOP must still stall until FBRST clears the interrupt.
    ps2::vif::reset();
    feed({0x80000000, 0x07000012, 0, 0});
    expect(ps2::vif::stalled(1), "Interrupting NOP did not stall VIF");
    expect(ps2::vif::read(1, 0x30) == 0, "VIF ran beyond an interrupting NOP");
    ps2::vif::write(1, 0x10, 8);
    expect(ps2::vif::read(1, 0x30) == 0x12, "VIF failed to resume after interrupting NOP");
}

void clip_flags_arrive_after_four_cycles() {
    constexpr std::uint32_t lower_nop = 0x8000033C, upper_nop = 0x000002FF;
    const auto clip = [](unsigned source) { return (0xEu << 21) | (3u << 16) | (source << 11) | 0x1FFu; };
    const std::array<std::array<std::uint32_t, 2>, 8> program{{
        {lower_nop, clip(1)},
        {lower_nop, clip(2)},
        {lower_nop, upper_nop},
        {lower_nop, upper_nop},
        {0x38010000, upper_nop}, // FCGET vi1: first vertex's flags
        {0x38020000, upper_nop}, // FCGET vi2: second vertex's flags
        {lower_nop, upper_nop | 0x40000000u},
        {lower_nop, upper_nop},
    }};
    for (const int unit : {0, 1}) {
        auto &r = ps2::vu::regs(unit);
        r = {};
        r.vf[0].w[3] = 0x3F800000;
        r.vf[1].w[0] = 0x40000000; // +2 outside the +X plane
        r.vf[2].w[0] = 0xC0000000; // -2 outside the -X plane
        r.vf[3].w[3] = 0x3F800000; // clipping extent 1
        auto *code = unit ? ps2::g_vu1_code : ps2::g_vu0_code;
        std::memset(code, 0, unit ? 16384 : 4096);
        std::memcpy(code, program.data(), sizeof program);
        ps2::vu::code_changed(unit);
        ps2::vu::run(unit, 0);
        expect(r.vi[1] == 0x1, "FCGET read the next vertex's CLIP flags a cycle early");
        expect(r.vi[2] == 0x42, "FCGET lost the second vertex's CLIP flags");
    }
}

std::array<ps2::Reg128, 2> packet(std::uint64_t value) {
    std::array<ps2::Reg128, 2> out{};
    out[0].d[0] = 1ull | (1ull << 15) | (1ull << 60); // one PACKED A+D, EOP
    out[0].d[1] = 0xE;
    out[1].d[0] = value;
    out[1].d[1] = 0x3B; // TEXA is observable without drawing pixels.
    return out;
}

class BufferState : public ps2::state::Stream {
  public:
    explicit BufferState(bool saving, std::vector<std::uint8_t> contents = {}) : Stream(saving), data(std::move(contents)) {
        set_version(5);
    }
    void bytes(void *ptr, std::size_t size) override {
        if (saving()) {
            const auto *first = static_cast<const std::uint8_t *>(ptr);
            data.insert(data.end(), first, first + size);
        } else {
            if (offset + size > data.size()) throw std::runtime_error("Truncated test snapshot");
            std::memcpy(ptr, data.data() + offset, size);
            offset += size;
        }
    }
    std::vector<std::uint8_t> data;
    std::size_t offset = 0;
};

void path_three_keeps_packet_order() {
    ps2::gs::render_reset();
    ps2::gif::reset();
    const auto a = packet(0x11), b = packet(0x22), c = packet(0x33);
    std::array<ps2::Reg128, 4> stream{a[0], a[1], b[0], b[1]};
    ps2::gif::set_path3_masked(true);
    ps2::gif::transfer(3, reinterpret_cast<const std::uint8_t *>(stream.data()), 4);
    expect(ps2::gs::g_state.texa == 0, "Masked PATH3 wrote GS registers");
    BufferState saved(true);
    ps2::gif::state(saved);
    ps2::gif::set_path3_masked(false);
    expect(ps2::gs::g_state.texa == 0x11, "PATH3 ran past its first EOP boundary");
    ps2::gif::transfer(1, reinterpret_cast<const std::uint8_t *>(c.data()), 2);
    expect(ps2::gs::g_state.texa == 0x33, "PATH1 could not draw between streamed textures");
    ps2::gif::set_path3_masked(true);
    ps2::gif::set_path3_masked(false);
    expect(ps2::gs::g_state.texa == 0x22, "PATH3 lost the remaining packet");

    BufferState restored(false, saved.data);
    ps2::gif::state(restored);
    ps2::gif::set_path3_masked(false);
    expect(ps2::gs::g_state.texa == 0x11, "Snapshot lost deferred PATH3 data");
    ps2::gif::reset();
    ps2::gif::set_path3_masked(false);
    expect(ps2::gs::g_state.texa == 0x11, "GIF reset retained a deferred transfer");
}

void path_three_streams_append_and_restore(bool queued) {
    using namespace ps2;
    const auto drain = [&] {
        if (!queued) return;
        gs::queue::Header header;
        const std::uint8_t *payload;
        while (gs::queue::render().peek(header, payload)) {
            if (header.type == gs::queue::kGifReset)
                gif::render_reset();
            else {
                expect(header.type == gs::queue::kGif && header.arg0 == 3 && header.bytes == 32,
                       "Deferred PATH3 queued the wrong packet boundary");
                gif::render(3, payload, header.arg1);
            }
            gs::queue::render().pop(header);
        }
    };
    gs::render_reset();
    gif::reset();
    drain();
    const auto append = [](unsigned first, unsigned last) {
        std::vector<Reg128> stream;
        for (unsigned i = first; i <= last; ++i) {
            const auto p = packet(i);
            stream.insert(stream.end(), p.begin(), p.end());
        }
        gif::transfer(3, reinterpret_cast<const std::uint8_t *>(stream.data()), static_cast<std::uint32_t>(stream.size()));
    };
    const auto release = [&](unsigned expected) {
        gif::set_path3_masked(false);
        drain();
        expect(gs::g_state.texa == expected, "Deferred PATH3 reordered, repeated or skipped a streamed packet");
    };
    gif::set_path3_masked(true);
    append(1, 96);
    for (unsigned i = 1; i <= 32; ++i) release(i);
    append(97, 128); // Append with less than half the storage consumed.
    for (unsigned i = 33; i <= 96; ++i) release(i);
    append(129, 224); // Reclaim a mostly consumed prefix before appending.
    for (unsigned i = 97; i <= 120; ++i) release(i);
    BufferState saved(true);
    gif::state(saved);
    std::uint32_t unread = 0;
    std::memcpy(&unread, saved.data.data() + saved.data.size() - 104 * 32 - 4, 4);
    expect(unread == 104 * 32, "Version-5 snapshot included consumed PATH3 bytes");
    release(121);
    BufferState rewind(false, saved.data);
    gif::state(rewind); // Loading over a partially consumed queue resets its cursor.
    for (unsigned i = 121; i <= 224; ++i) release(i);
    // The queue must own its payload after the backing vector is cleared.
    gif::set_path3_masked(true);
    append(225, 225);
    gif::set_path3_masked(false);
    append(226, 226);
    drain();
    expect(gs::g_state.texa == 226, "Queued PATH3 payload changed after its source was reused");
    BufferState restored(false, saved.data);
    gif::state(restored);
    for (unsigned i = 121; i <= 224; ++i) release(i);
    release(224); // Empty queue cannot replay the final packet.
    gif::set_path3_masked(true);
    append(1, 4);
    release(1);
    gif::reset();
    drain();
    release(1); // Reset must discard the unread suffix as well as its cursor.
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::strcmp(argv[1], "--partial-card") == 0) {
            memory_card_retries_failed_writes(true);
            std::puts("PASS: partial card prefix, unread FF fill, failed saves preserve original bytes, full-size save and retries");
            return 0;
        }
        transfer_ranges_cover_aliases();
        controller_snapshots();
        readback_cache_tracks_gpu_writes();
        upload_history_survives_capacity_pressure();
        packed_vertices_match_scalar();
        packed_colours_bypass_stmod();
        packed_colour_cycles();
        mode_three_updates_row();
        contiguous_unpack_wraps_and_preserves_padding_state();
        clip_flags_arrive_after_four_cycles();
        path_three_keeps_packet_order();
        memory_card_retries_failed_writes();
        path_three_streams_append_and_restore(false);
        state_files_preserve_binary_data();
        ps2::gs::queue::render().start(65536);
        path_three_streams_append_and_restore(true);
        swizzle_tables_match_pixel_addresses();
        std::puts("PASS: packed colours, STMOD row updates, VU CLIP latency, PATH3 ordering, snapshot and reset");
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
