#include "dmac.hpp"
#include "gs/gif.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"
#include "hw.hpp"
#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "iop/sio2.hpp"
#include "iop/spu2.hpp"
#include "ipu/ipu.hpp"
#include "ps2/disc.hpp"
#include "kernel.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"
#include "ps2/visuals.hpp"
#include "ps2/startup.hpp"
#include "binary_file.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <stdexcept>

namespace ps2 {

Cpu g_cpu;
Options g_options;
bool full_visual_effects() noexcept { return g_options.full_visual_effects; }
bool fast_boot() noexcept { return g_options.fast_boot; }

namespace {

constexpr std::int64_t kMaxSlice = 20000;

// Whole-machine snapshots are porting tools. Browser career saves use SIO2.
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
constexpr bool kMachineSnapshots = true;
#else
constexpr bool kMachineSnapshots = false;
#endif

struct Event {
    int id;
    std::uint64_t at;
    std::function<void()> action;
};

std::uint64_t g_base = 0;
std::int64_t g_given = 0;
std::vector<Event> g_events;
std::uint64_t g_next_event = UINT64_MAX;

void refresh_next_event() {
    std::uint64_t t = UINT64_MAX;
    for (const Event &e : g_events) t = std::min(t, e.at);
    g_next_event = t;
}
bool g_halted = false;
std::string g_halt_reason;
// The emulation thread advances this; status and GPU profiling read it too.
std::atomic<std::uint64_t> g_frames{0};
std::uint64_t g_iop_synced = 0;
bool g_state_request = false;
bool g_resumed = false;

void frame_state(state::Stream &s) {
    // Keep the existing eight-byte value on disk, never the live atomic object.
    std::uint64_t frames = g_frames.load(std::memory_order_relaxed);
    s.pod(frames);
    if (s.loading()) g_frames.store(frames, std::memory_order_relaxed);
}

std::uint64_t next_event_time() { return g_next_event; }

void run_due_events() {
    sync_iop();
    if (now() < g_next_event) return;
    for (;;) {
        const std::uint64_t t = now();
        if (t < g_next_event) return;
        auto it = std::min_element(g_events.begin(), g_events.end(), [](const Event &a, const Event &b) { return a.at < b.at; });
        if (it == g_events.end() || it->at > t) {
            refresh_next_event();
            return;
        }
        auto action = std::move(it->action);
        if (it + 1 != g_events.end()) *it = std::move(g_events.back());
        g_events.pop_back();
        refresh_next_event();
        action();
    }
}

void refill(Cpu &c) {
    const std::uint64_t t = now(), next = next_event_time();
    std::int64_t slice = kMaxSlice;
    if (next != UINT64_MAX) slice = std::clamp<std::int64_t>(static_cast<std::int64_t>(next - std::min(next, t)), 1, kMaxSlice);
    set_budget(c, slice);
}

std::uint64_t frame_cycles() { return kEeClock / (g_options.pal ? 50u : 60u); }

#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
void dump_frame() {
    std::vector<std::uint32_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!gs::display(rgba, w, h)) return;
    char name[512];
    std::snprintf(name, sizeof name, "%s/frame_%05llu.ppm", g_options.frames_dir.c_str(), static_cast<unsigned long long>(g_frames));
    std::FILE *f = std::fopen(name, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (std::uint32_t p : rgba) {
        const std::uint8_t px[3] = {static_cast<std::uint8_t>(p), static_cast<std::uint8_t>(p >> 8), static_cast<std::uint8_t>(p >> 16)};
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
}

#endif

void apply_presses() {
    if (!g_options.presses.empty()) {
        std::uint16_t mask = 0;
        std::uint8_t stick = 0;
        for (const Press &p : g_options.presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) {
                mask |= p.buttons;
                stick |= p.stick;
            }
        iop::sio2::set_buttons(0, mask);
        iop::sio2::set_axis(0, 2, (stick & 4u) ? 0x00 : (stick & 8u) ? 0xFF : 0x80);
        iop::sio2::set_axis(0, 3, (stick & 1u) ? 0x00 : (stick & 2u) ? 0xFF : 0x80);
    }
    if (!g_options.axis_presses.empty()) {
        // Outside a hold the stick rests; within one it takes the given tilt.
        std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};
        for (const AxisPress &p : g_options.axis_presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) axes[p.axis] = p.value;
        for (int a = 0; a < 4; ++a) iop::sio2::set_axis(0, a, axes[a]);
    }
}

#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
void time_frames() {
    static const char *spec = std::getenv("PS2_TIME");
    if (!spec) return;
    static const std::uint64_t from = std::strtoull(spec, nullptr, 10);
    static const std::uint64_t count = std::strchr(spec, ',') ? std::strtoull(std::strchr(spec, ',') + 1, nullptr, 10) : 500;
    static std::chrono::steady_clock::time_point start;
    if (g_frames == from) {
        gs::flush_and_wait();
        start = std::chrono::steady_clock::now();
    } else if (g_frames == from + count) {
        gs::flush_and_wait();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[time] frames %llu-%llu: %.2f ms per frame\n", static_cast<unsigned long long>(from),
                     static_cast<unsigned long long>(from + count), ms / static_cast<double>(count));
    }
}

#endif

void apply_patches(bool boot) {
    for (const Patch &p : g_options.patches) {
        if (boot ? p.place == 1 : p.place == 0) continue;
        switch (p.bytes) {
        case 1: st8(p.address, static_cast<std::uint8_t>(p.value)); break;
        case 2: st16(p.address, static_cast<std::uint16_t>(p.value)); break;
        case 4: st32(p.address, static_cast<std::uint32_t>(p.value)); break;
        default: st64(p.address, p.value); break;
        }
    }
}

void vblank() {
    g_frames.fetch_add(1, std::memory_order_relaxed);
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    time_frames();
#endif
    apply_presses();
    apply_patches(false);
    if (g_options.on_vblank) g_options.on_vblank();
    iop::sio2::flush_cards();
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    if (g_options.trace_iop_modules && g_frames % 25 == 0)
        std::fprintf(stderr, "[frame] %llu prims %llu\n", static_cast<unsigned long long>(g_frames),
                     static_cast<unsigned long long>(gs::primitives_drawn()));
    if (!g_options.frames_dir.empty() && g_options.frame_every && g_frames % g_options.frame_every == 0) dump_frame();
#endif
    hw::vblank_start();
    iop::vblank(true);
    schedule(hw::kEventVblankEnd + 100, now() + hblank_cycles() * 22u, [] { iop::vblank(false); });
    kernel::on_vblank_start();
    if (g_options.max_frames && g_frames >= g_options.max_frames) halt("frame limit reached");
    if (kMachineSnapshots && g_options.save_state_frame && g_frames == g_options.save_state_frame) g_state_request = true;
    schedule(hw::kEventVblank, now() + frame_cycles(), vblank);
}

void idle(Cpu &c) {
    std::uint64_t next = next_event_time();
    if (next == UINT64_MAX && iop::idle()) {
        halt("deadlock: every thread waits and no event is pending");
        return;
    }
    next = std::min(next, now() + kEeClock / 2000);
    g_base = std::max(now(), next);
    g_given = 0;
    c.budget = 0;
    run_due_events();
}

} // namespace

void save_context(const Cpu &c, ThreadContext &t) {
    std::memcpy(t.r, c.r, sizeof t.r);
    t.hi = c.hi;
    t.lo = c.lo;
    t.sa = c.sa;
    t.pc = c.pc & ~kUnwind;
    std::memcpy(t.f, c.f, sizeof t.f);
    t.facc = c.facc;
    t.fcr31 = c.fcr31;
}

void load_context(Cpu &c, const ThreadContext &t) {
    std::memcpy(c.r, t.r, sizeof t.r);
    c.hi = t.hi;
    c.lo = t.lo;
    c.sa = t.sa;
    c.pc = t.pc;
    std::memcpy(c.f, t.f, sizeof t.f);
    c.facc = t.facc;
    c.fcr31 = t.fcr31;
}

std::uint64_t now() { return g_base + static_cast<std::uint64_t>(g_given - g_cpu.budget); }

std::uint64_t hblank_cycles() { return frame_cycles() * 2u / (g_options.pal ? 625u : 525u); }

void set_budget(Cpu &c, std::int64_t cycles) {
    g_base = now();
    g_given = cycles;
    c.budget = static_cast<std::int32_t>(cycles);
}

void schedule(int event, std::uint64_t at, std::function<void()> action) {
    if (at == UINT64_MAX) {
        for (auto it = g_events.begin(); it != g_events.end(); ++it) {
            if (it->id == event) {
                const bool was_min = it->at == g_next_event;
                if (it + 1 != g_events.end()) *it = std::move(g_events.back());
                g_events.pop_back();
                if (was_min) refresh_next_event();
                break;
            }
        }
        return;
    }
    for (Event &e : g_events) {
        if (e.id == event) {
            const std::uint64_t prev = e.at;
            e.at = at;
            e.action = std::move(action);
            if (at < g_next_event)
                g_next_event = at;
            else if (prev == g_next_event && at > prev)
                refresh_next_event();
            return;
        }
    }
    g_events.push_back({event, at, std::move(action)});
    if (at < g_next_event) g_next_event = at;
}

std::uint64_t scheduled_at(int event) {
    for (const Event &e : g_events)
        if (e.id == event) return e.at;
    return UINT64_MAX;
}

bool preempt(Cpu &c) {
    run_due_events();
    refill(c);
    return g_halted || (kMachineSnapshots && g_state_request) || kernel::must_unwind();
}

void halt(const std::string &reason) {
    if (!g_halted) std::fprintf(stderr, "[ee] halted: %s\n", reason.c_str());
    g_halted = true;
    g_halt_reason = reason;
}

bool halted() { return g_halted; }
const std::string &halt_reason() { return g_halt_reason; }

namespace {

constexpr char kStateMagic[8] = {'P', 'S', '2', 'S', 'T', 'A', 'T', 'E'};
constexpr std::uint32_t kStateVersion = 6;

std::function<void()> event_action(int id, std::uint64_t at) {
    if (id == hw::kEventVblank) return vblank;
    if (id == hw::kEventVblankEnd + 100) return [] { iop::vblank(false); };
    if (id >= hw::kEventCount) return kernel::alarm_action(id - hw::kEventCount);
    return hw::event_action(id, at);
}

std::atomic<std::uint32_t> g_vu_fence{0};

void sync_vu_thread() {
    if (!gs::queue::vu_active()) return;
    const std::uint32_t seen = g_vu_fence.load();
    gs::queue::vu().post(gs::queue::kVuFence, 0, 0, nullptr, 0);
    while (g_vu_fence.load() == seen) gs::queue::wait(g_vu_fence, seen);
}

void machine_state(state::Stream &s) {
    char magic[8];
    std::memcpy(magic, kStateMagic, sizeof magic);
    s.bytes(magic, sizeof magic);
    std::uint32_t version = kStateVersion;
    s.pod(version);
    if (std::memcmp(magic, kStateMagic, sizeof magic) != 0) {
#ifdef __cpp_exceptions
        throw std::runtime_error("not a state file");
#else
        std::fprintf(stderr, "[state] not a state file\n");
        std::abort();
#endif
    }
    if (version != kStateVersion && !(s.loading() && version >= 2 && version < kStateVersion)) {
#ifdef __cpp_exceptions
        throw std::runtime_error("state file from another version");
#else
        std::fprintf(stderr, "[state] state file from another version\n");
        std::abort();
#endif
    }
    s.set_version(version);
    s.tag("ee");
    s.pod(g_cpu);
    s.bytes(g_ram, kRamSize);
    s.bytes(g_spr, kScratchpadSize);
    s.pod(g_base);
    s.pod(g_given);
    frame_state(s);
    s.pod(g_iop_synced);
    s.pod(g_options.pal);
    s.vec(g_events, [&s](Event &e) {
        s.pod(e.id);
        s.pod(e.at);
        if (s.loading()) e.action = event_action(e.id, e.at);
    });
    if (s.loading()) refresh_next_event();
    kernel::state(s);
    hw::state(s);
    dmac::state(s);
    sync_vu_thread();
    vif::state(s);
    vu::state(s);
    ipu::state(s);
    gs::state(s);
    gif::state(s);
    iop::state(s);
    sif::state(s);
    s.tag("end");
}

} // namespace

bool save_state(const std::string &path) {
#ifdef __cpp_exceptions
    try {
#endif
        state::Writer w;
        machine_state(w);
        if (!file::write_and_close(file::open(path, "wb"), w.out.data(), w.out.size())) {
#ifdef __cpp_exceptions
            throw std::runtime_error("cannot write " + path);
#else
        std::fprintf(stderr, "[state] cannot save: cannot write %s\n", path.c_str());
        return false;
#endif
        }
        std::fprintf(stderr, "[state] saved frame %llu to %s (%zu KB)\n", static_cast<unsigned long long>(g_frames), path.c_str(),
                     w.out.size() >> 10);
        return true;
#ifdef __cpp_exceptions
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot save: %s\n", e.what());
        return false;
    }
#endif
}

bool load_state(const std::uint8_t *data, std::size_t size) {
#ifdef __cpp_exceptions
    try {
#endif
        state::Reader r(data, size);
        machine_state(r);
        g_resumed = true;
        std::fprintf(stderr, "[state] loaded frame %llu\n", static_cast<unsigned long long>(g_frames));
        return true;
#ifdef __cpp_exceptions
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot load: %s\n", e.what());
        return false;
    }
#endif
}

bool load_state(const std::string &path) {
    auto in = file::open(path, "rb");
    if (!in) {
        std::fprintf(stderr, "[state] cannot open %s\n", path.c_str());
        return false;
    }
    std::vector<std::uint8_t> data;
    if (!file::read_all(in.get(), data)) {
        std::fprintf(stderr, "[state] cannot read %s\n", path.c_str());
        return false;
    }
    return load_state(data.data(), data.size());
}

std::uint64_t frame_count() { return g_frames.load(std::memory_order_relaxed); }

bool load_elf(const std::string &path, std::uint32_t &entry) {
    auto input = file::open(path, "rb");
    std::uint64_t size = 0;
    if (!input || !file::size(input.get(), size) || size < 52) return false;
    const auto read = [&](std::uint64_t offset, void *out, std::uint32_t bytes) {
        if (offset > size || bytes > size - offset) return false;
        return file::seek(input.get(), offset) && (!bytes || std::fread(out, 1, bytes, input.get()) == bytes);
    };
    const auto u32 = [](const std::uint8_t *p) {
        return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
    };
    const auto u16 = [](const std::uint8_t *p) { return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8); };
    std::uint8_t header[52], program[32];
    if (!read(0, header, sizeof header) ||
        std::memcmp(header,
                    "\x7f"
                    "ELF\1\1\1",
                    7) != 0 ||
        u32(header + 20) != 1 || u16(header + 40) < sizeof header)
        return false;
    const std::uint32_t phoff = u32(header + 28), stride = u16(header + 42), count = u16(header + 44);
    if (stride < sizeof program || !count || phoff > size || std::uint64_t(count) * stride > size - phoff) return false;
    // Validate every load before writing guest RAM, including later segments.
    // Keep headers on the stack and stream payloads into their final locations.
    for (int pass = 0; pass < 2; ++pass) {
        bool loadable = false;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!read(std::uint64_t(phoff) + std::uint64_t(i) * stride, program, sizeof program)) return false;
            if (u32(program) != 1) continue;
            loadable = true;
            const std::uint32_t offset = u32(program + 4), vaddr = physical(u32(program + 8));
            const std::uint32_t filesz = u32(program + 16), memsz = u32(program + 20);
            if (filesz > memsz || vaddr > kRamSize || memsz > kRamSize - vaddr || offset > size || filesz > size - offset) return false;
            if (!pass) continue;
            if (!read(offset, g_ram + vaddr, filesz)) return false;
            watch_span(vaddr, filesz, "boot:load_exec");
            std::memset(g_ram + vaddr + filesz, 0, memsz - filesz);
        }
        if (!loadable) return false;
    }
    entry = u32(header + 24);
    return true;
}

void sync_iop() {
    const std::uint64_t t = now();
    if (t > g_iop_synced) {
        iop::run(t - g_iop_synced);
        g_iop_synced = t;
    }
    sif::pump();
}

void request_iop_sync() {
    if (g_cpu.budget > 64) set_budget(g_cpu, 64);
}

void boot(std::uint32_t entry, const std::vector<std::string> &args) {
    init_watch();
    hw::reset();
    kernel::reset();
    if (!g_options.disc_path.empty() && !disc::open(g_options.disc_path))
        std::fprintf(stderr, "[ee] cannot open disc image %s\n", g_options.disc_path.c_str());
    iop::set_trace(g_options.trace_iop_modules, g_options.trace_iop_hle);
    iop::reset();
    std::vector<std::string> guest_args = args;
    if (!guest_args.empty() && guest_args[0].find(':') == std::string::npos) {
        std::string name = guest_args[0].substr(guest_args[0].find_last_of("/\\") + 1);
        for (char &ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        guest_args[0] = "cdrom0:\\" + name + ";1";
    }
    std::uint32_t argv = 0x00000800u, payload = argv + 4u * static_cast<std::uint32_t>(guest_args.size() + 1);
    for (std::size_t i = 0; i < guest_args.size(); ++i) {
        store<std::uint32_t>(g_ram + argv + 4 * i, payload);
        std::memcpy(g_ram + payload, guest_args[i].c_str(), guest_args[i].size() + 1);
        payload += static_cast<std::uint32_t>(guest_args[i].size() + 1);
    }
    store<std::uint32_t>(g_ram + argv + 4 * guest_args.size(), 0);
    kernel::start_main_thread(entry, 0, static_cast<std::uint32_t>(guest_args.size()), argv);
    apply_patches(true);
    schedule(hw::kEventVblank, frame_cycles(), vblank);
}

int run() {
    Cpu &c = g_cpu;
    if (!g_resumed) set_budget(c, kMaxSlice);
    while (!g_halted) {
        if (kMachineSnapshots && g_state_request) {
            g_state_request = false;
            save_state(g_options.save_state_path);
        }
        c.pc &= ~kUnwind;
        run_due_events();
        kernel::service(c);
        if (g_halted) break;
        if (c.pc == kIdle) {
            idle(c);
            continue;
        }
        if (c.budget <= 0) refill(c);
        // Stay on the fast dispatch loop until a budget, event, reschedule,
        // halt, or unwind boundary requires full event/kernel servicing.
        do {
            dispatch(c, 0, 0);
        } while (!g_halted && !(kMachineSnapshots && g_state_request) && c.budget > 0 && !(c.pc & kUnwind) && c.pc != kIdle &&
                 c.pc != kHandlerReturn && !kernel::must_unwind());
    }
    kernel::dump();
    iop::dump();
    sif::dump();
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    if (const char *peek = std::getenv("PS2_PEEK")) {
        std::uint32_t at = 0, len = 0;
        if (std::sscanf(peek, "%x,%x", &at, &len) == 2)
            for (std::uint32_t i = 0; i < len; i += 16) {
                std::fprintf(stderr, "[peek] %08X:", at + i);
                for (std::uint32_t j = 0; j < 16 && i + j < len; j += 4) std::fprintf(stderr, " %08X", ld32(at + i + j));
                std::fprintf(stderr, "\n");
            }
    }
    if (const char *path = std::getenv("PS2_DUMP")) {
        if (std::FILE *f = std::fopen(path, "wb")) {
            std::fwrite(g_ram, 1, kRamSize, f);
            std::fwrite(iop::ram_ptr(0), 1, iop::kRamSize, f);
            std::fwrite(iop::spu2::ram(), 2, 1u << 20, f);
            std::fclose(f);
        }
    }
#endif
    gs::stats();
    ipu::stats();
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    if (const char *path = std::getenv("PS2_DUMP_AUDIO")) iop::spu2::dump_audio(path);
    if (std::getenv("PS2_TRACE_SPU2")) iop::spu2::dump_voices();
#endif
    dmac::stats();
    gif::stats();
    vif::stats();
    std::fprintf(stderr, "[ee] stopped after %llu frames, %llu cycles: %s\n", static_cast<unsigned long long>(g_frames),
                 static_cast<unsigned long long>(now()), g_halt_reason.c_str());
    return 0;
}

bool display_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    return gs::display(rgba, width, height);
}
bool attach_window(const WindowTarget &t) {
    return gs::attach_window(static_cast<int>(t.kind), t.display, t.window, t.surface, t.selector, t.width, t.height);
}
void resize_window(std::uint32_t width, std::uint32_t height) { gs::resize_window(width, height); }
bool present_frame() { return gs::present(); }
bool init_graphics() { return gs::init(); }
void start_render_thread() { gs::start_thread(); }
void start_vu_thread() { gs::queue::vu().start(gs::queue::kInitialCapacity, gs::queue::kMaximumCapacity); }

std::atomic<double> g_vu_idle_ms{0.0};

double vu_thread_idle_ms() { return g_vu_idle_ms.load(); }
std::uint64_t vu1_interpreted_calls() { return vu::interpreted_calls(); }

void run_vu_thread() {
    gs::queue::role() = gs::queue::Role::Vu;
    gs::queue::Ring &in = gs::queue::vu();
    for (;;) {
        gs::queue::Header h;
        const std::uint8_t *payload = nullptr;
        while (in.peek(h, payload)) {
            switch (h.type) {
            case gs::queue::kVif1: vif::transfer(1, payload, h.arg0); break;
            case gs::queue::kVif1Write: vif::write(1, h.arg0, h.arg1); break;
            case gs::queue::kVuReset:
                vif::reset_vu_side();
                vu::reset();
                break;
            case gs::queue::kVuFence:
                g_vu_fence.fetch_add(1);
                gs::queue::notify(g_vu_fence);
                break;
            default: gs::queue::render().post(static_cast<gs::queue::Type>(h.type), h.arg0, h.arg1, payload, h.bytes); break;
            }
            in.pop(h);
        }
        const auto start = std::chrono::steady_clock::now();
        in.wait_for_work(50);
        g_vu_idle_ms.store(g_vu_idle_ms.load() +
                           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
}
void post_present(bool audio_paced) { gs::post_present(audio_paced); }

Rendered render_pending(bool surface, const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> &copy,
                        const std::function<void()> &before_present, double budget_ms, bool *displayed) {
    static std::vector<std::uint32_t> frame;
    if (displayed) *displayed = false;
    std::uint32_t width = 0, height = 0;
    const std::uint32_t *pixels = nullptr;
    const Rendered rendered = gs::render_pending(
        [&](const gs::DisplayRegs &regs) {
            if (surface) {
                if (before_present) before_present();
                const bool got = gs::present(regs);
                if (displayed) *displayed = got;
                return;
            }
            // Prepare the CPU image and submit the following GPU readback while
            // this refresh is still pending, rather than starting that work at
            // its deadline. Only the final canvas copy must wait for presentation.
            if (copy) gs::copy_frame(regs, frame, width, height, &pixels);
        },
        budget_ms);
#if defined(PS2_GPU) && defined(__EMSCRIPTEN__)
    // A partial render batch can complete the previous GPU map. Refill
    // before the last queued image drains. Only kPresent advances the
    // emulation acknowledgement and requests a new display readback.
    if (rendered == Rendered::busy && !surface && copy) {
        const bool needs_frame = EM_ASM_INT({ return Module.borrowFrames && !Module.paused && Module.blitFrames.length < 2; });
        if (needs_frame && gs::take_ready_frame(frame, width, height, &pixels)) copy(pixels, width, height);
    }
#endif
    if (!surface && rendered == Rendered::presented) {
        // The image is owned by this renderer. Acknowledge its GS work before
        // the display wait, so the EE worker can replenish audio independently.
        if (before_present) before_present();
        if (pixels) {
            copy(pixels, width, height);
            if (displayed) *displayed = true;
        }
    }
    return rendered;
}

void wait_render_work(int timeout_ms) { gs::queue::render().wait_for_work(timeout_ms); }
void wake_render_thread() { gs::queue::render().wake(); }
bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    return gs::copy_frame(rgba, width, height);
}

bool parse_press(const std::string &spec, Press &press) {
    static const char *const kNames[16] = {"select", "l3", "r3", "start", "up",       "right",  "down",  "left",
                                           "l2",     "r2", "l1", "r1",    "triangle", "circle", "cross", "square"};
    const auto colon = spec.find(':');
    if (colon == std::string::npos) return false;
    press.frame = std::strtoull(spec.c_str(), nullptr, 10);
    std::string rest = spec.substr(colon + 1);
    press.frames = 6;
    const auto second = rest.find(':');
    if (second != std::string::npos) {
        press.frames = static_cast<std::uint32_t>(std::strtoul(rest.c_str() + second + 1, nullptr, 10));
        rest = rest.substr(0, second);
    }
    press.buttons = 0;
    press.stick = 0;
    static const char *const kStick[4] = {"lup", "ldown", "lleft", "lright"};
    std::size_t start = 0;
    while (start <= rest.size()) {
        const auto plus = rest.find('+', start);
        const std::string name = rest.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        int bit = -1;
        for (int i = 0; i < 16; ++i)
            if (name == kNames[i]) bit = i;
        int axis = -1;
        for (int i = 0; i < 4; ++i)
            if (name == kStick[i]) axis = i;
        if (bit < 0 && axis < 0) return false;
        if (bit >= 0)
            press.buttons |= static_cast<std::uint16_t>(1u << bit);
        else
            press.stick |= static_cast<std::uint8_t>(1u << axis);
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    return true;
}

bool load_patches(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    unsigned place = 0, bytes = 0;
    unsigned long address = 0;
    unsigned long long value = 0;
    while (std::fscanf(f, "%u %lx %u %llx", &place, &address, &bytes, &value) == 4)
        g_options.patches.push_back(
            {static_cast<std::uint8_t>(place), static_cast<std::uint8_t>(bytes), static_cast<std::uint32_t>(address), value});
    std::fclose(f);
    return true;
}

bool parse_axis(const std::string &spec, AxisPress &press) {
    static const char *const kNames[4] = {"rx", "ry", "lx", "ly"};
    std::size_t at = 0;
    const auto field = [&](std::string &out) {
        const auto colon = spec.find(':', at);
        if (colon == std::string::npos) return false;
        out = spec.substr(at, colon - at);
        at = colon + 1;
        return true;
    };
    std::string frame, axis, value;
    if (!field(frame) || !field(axis)) return false;
    const auto tail = spec.find(':', at);
    value = spec.substr(at, tail == std::string::npos ? std::string::npos : tail - at);
    press.frame = std::strtoull(frame.c_str(), nullptr, 10);
    press.axis = -1;
    for (int i = 0; i < 4; ++i)
        if (axis == kNames[i]) press.axis = i;
    if (press.axis < 0) return false;
    press.value = static_cast<std::uint8_t>(std::strtoul(value.c_str(), nullptr, 0));
    press.frames = 6;
    if (tail != std::string::npos) press.frames = static_cast<std::uint32_t>(std::strtoul(spec.c_str() + tail + 1, nullptr, 10));
    return press.frame || press.frames;
}

double gpu_busy_ms() { return gs::gpu_busy_ms(); }

#ifdef __EMSCRIPTEN__
EM_JS_DEPS(browser_yield, "$Asyncify");
EM_JS(void, ps2_browser_yield, (), {
    // On Asyncify, handleSleep completes synchronous continuations without
    // unwinding the stack or creating an async-function promise chain. It also
    // owns rewind handling, so a resumed call cannot take this fast path again.
    // JSPI uses the same callback through its supported promise adapter.
    return Asyncify.handleSleep(resolve => {
        Module.presentIfDue?.();
        // With two completed images buffered, give the display its next refresh
        // before preparing more work. Posted-task continuations can otherwise
        // occupy the main thread across that refresh despite a healthy queue.
        // Preserve 40 ms of audio through this wait, the frame-completion wait
        // and a six-millisecond render slice, using the measured refresh period.
        if (Module.yieldForBufferedFrames && Module.bufferedSurface && Module.surfaceFrames?.length >= 2 &&
            Module.audioQueuedMs() >= 40 + 6 + 2 * Module.surfaceClock.refreshInterval()) {
            Module.yieldResumesLeft = 0;
            Module.surfaceYield = () => queueMicrotask(resolve);
            return;
        }
        // A delayed task must not cost another entire refresh for every small
        // native slice. Permit a short, bounded continuation burst after a refresh
        // wins. The count also bounds progress when privacy settings round time.
        if (Module.yieldResumesLeft > 0 && performance.now() < Module.yieldResumeUntil) {
            --Module.yieldResumesLeft;
            resolve();
            return;
        }
        Module.yieldResumesLeft = 0;
        const began = performance.now();
        let finished = false;
        let retry;
        const finish = (stamp, recovered = false) => {
            if (finished) return;
            finished = true;
            const now = performance.now();
            // Split presentation has no per-slice RAF to win this race. A
            // task delivered after a whole refresh needs the same bounded
            // catch-up; otherwise every following slice can lose a refresh.
            Module.presentIfDue?.();
            const delayedWorkerTask = Module.pixelProducer && now - began >= 1000 / 60;
            if (typeof stamp === 'number' || delayedWorkerTask) {
                Module.yieldResumeUntil = now + (recovered ? 1 : 3);
                Module.yieldResumesLeft = 8;
                if (!recovered) Module.yieldTaskRetryUntil = now + 250;
            } else if (Module.pixelProducer && (Module.blitFrames?.length || Module.audioQueuedMs?.() < 40)) {
                // An empty display queue normally needs frequent browser tasks.
                // Below the audio low-water mark, avoid an extra task delay
                // while the renderer is also holding up audio production.
                // After yielding to the browser, pair two short GPU batches
                // without a second Asyncify unwind. Keep a real task between
                // pairs even on browsers with coarse performance clocks.
                Module.yieldResumeUntil = now + 0.75;
                Module.yieldResumesLeft = 1;
            }
            if (refresh !== null) cancelAnimationFrame(refresh);
            if (retry !== undefined) clearTimeout(retry);
            // Retire the waking callback before native work resumes. In
            // particular, the message handler must finish updating its FIFO.
            queueMicrotask(resolve);
        };
        // Input handling may defer the posted task until after the next
        // paint. Resume at that refresh instead if it wins the race. Leave
        // its guarded callback queued so the later message cannot consume
        // a different yield's waiter or resume this one twice.
        // The split renderer does not share the page's input queue, and its
        // presenter has a separate refresh loop. Avoid registering and then
        // cancelling a refresh callback for every native work slice there.
        const refresh = Module.pixelProducer ? null : requestAnimationFrame(finish);
        const post = () => {
            if (finished) return;
            if (!Module.yieldPort) {
                const channel = new MessageChannel();
                Module.yieldWaiters = [];
                channel.port1.onmessage = () => {
                    Module.yieldMessagePending = false;
                    Module.yieldWaiters.shift()();
                    const next = Module.yieldNextPost;
                    Module.yieldNextPost = undefined;
                    if (next) next();
                };
                Module.yieldPort = channel.port2;
            }
            // Coalesce requests while an older posted wake is still queued.
            // Its handler retires that callback before posting the latest
            // unfinished request, preserving ownership with bounded storage.
            if (!Module.yieldMessagePending) {
                Module.yieldMessagePending = true;
                Module.yieldWaiters.push(finish);
                Module.yieldPort.postMessage(0);
            } else Module.yieldNextPost = post;
        };
        // Let the browser prioritize rendering/input between native slices.
        // A refresh still wins if task delivery is deferred during input.
        if (typeof globalThis.scheduler?.yield === 'function') {
            try { globalThis.scheduler.yield().then(finish, post); }
            catch (_) { post(); }
        } else post();
        // A refresh win or a late split-worker task identifies delayed task
        // delivery. Briefly race another task source on both scheduling paths.
        // Timer wins never extend recovery, and normal yields add no timer.
        if (!finished && !Module.bufferedSurface && Module.yieldTaskRetryUntil > performance.now())
            retry = setTimeout(() => finish(performance.now(), true), 0);
    });
});
void browser_yield() { ps2_browser_yield(); }
#else
void browser_yield() {}
#endif

std::uint64_t frames_run() { return g_frames.load(std::memory_order_relaxed); }
std::uint64_t primitives_drawn() { return gs::primitives_drawn(); }
void set_pad_sampler(void (*sample)(int)) { iop::sio2::set_sampler(sample); }
void set_pad_buttons(std::uint16_t pressed, int pad) { iop::sio2::set_buttons(pad, pressed); }
void set_pad_axis(int axis, std::uint8_t value, int pad) { iop::sio2::set_axis(pad, axis, value); }
void set_pad_pressure(int button, std::uint8_t value, int pad) { iop::sio2::set_pressure(pad, button, value); }
void set_pad_connected(int pad, bool connected) { iop::sio2::set_connected(pad, connected); }
std::uint16_t pad_rumble(int pad) { return iop::sio2::rumble(pad); }
bool memory_card_pending() { return iop::sio2::card_pending(); }
const std::atomic<bool> *memory_card_pending_flag() { return iop::sio2::card_pending_flag(); }
void set_audio_sink(std::function<void(const std::int16_t *, std::size_t)> sink) { iop::spu2::set_sink(std::move(sink)); }

} // namespace ps2
