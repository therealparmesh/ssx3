#include "gif.hpp"

#include "gs.hpp"
#include "queue.hpp"

#include "ps2/state.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <type_traits>

namespace ps2::gif {

namespace {

#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
constexpr bool kDiagnostics = false;
#else
constexpr bool kDiagnostics = true;
#endif

struct Path {
    bool active = false;
    std::uint32_t nloop = 0, loop = 0, nreg = 0, reg = 0, flg = 0;
    std::uint64_t regs = 0;
    bool eop = false;
    bool address_data = false;
};

Path g_paths[4];
std::uint32_t g_stat = 0;
std::uint64_t g_tags[4][4];
std::vector<std::uint8_t> g_masked_path3;
std::size_t g_masked_path3_begin = 0;

void compact_masked_path3() {
    if (!g_masked_path3_begin) return;
    g_masked_path3.erase(g_masked_path3.begin(), g_masked_path3.begin() + static_cast<std::ptrdiff_t>(g_masked_path3_begin));
    g_masked_path3_begin = 0;
}

struct GsSink;

template <typename Sink> void walk(Path &p, const std::uint8_t *data, std::uint32_t qwc, Sink &sink) {
    for (std::uint32_t i = 0; i < qwc; ++i) {
        const std::uint8_t *const at = data + static_cast<std::size_t>(i) * 16;
        if (!p.active) {
            Reg128 q;
            std::memcpy(&q, at, 16);
            p.nloop = static_cast<std::uint32_t>(q.d[0]) & 0x7FFFu;
            p.eop = (q.d[0] >> 15) & 1u;
            p.flg = static_cast<std::uint32_t>(q.d[0] >> 58) & 3u;
            p.nreg = static_cast<std::uint32_t>(q.d[0] >> 60) & 0xFu;
            if (!p.nreg) p.nreg = 16;
            p.regs = q.d[1];
            p.loop = 0;
            p.reg = 0;
            sink.tag(p, q);
            p.active = p.nloop != 0;
            continue;
        }
        switch (p.flg) {
        case 0:
            if constexpr (!kDiagnostics && std::is_same_v<Sink, GsSink>) {
                if (p.reg == 0 && p.nreg == 3 && qwc - i >= 3) {
                    const auto pattern = p.regs & 0xfffu;
                    if (pattern == 0x412) {
                        const auto run = std::min(p.nloop - p.loop, (qwc - i) / 3);
                        gs::write_textured_vertices(at, run);
                        i += 3 * run - 1;
                        p.loop += run;
                        p.active = p.loop < p.nloop;
                        break;
                    }
                    if (pattern == 0x413) {
                        const auto run = std::min(p.nloop - p.loop, (qwc - i) / 3);
                        const std::uint8_t *cur = at;
                        gs::State &s = gs::g_state;
                        std::uint32_t qbits;
                        std::memcpy(&qbits, &s.q, 4);
                        const std::uint64_t qhi = static_cast<std::uint64_t>(qbits) << 32;
                        for (std::uint32_t k = 0; k < run; ++k, cur += 48) {
                            std::uint32_t uv[2], col[4];
                            std::memcpy(uv, cur, 8);
                            std::memcpy(col, cur + 16, 16);
                            s.uv = (uv[0] & 0x3FFFu) | ((uv[1] & 0x3FFFu) << 16);
                            s.rgbaq =
                                (col[0] & 0xFFu) | ((col[1] & 0xFFu) << 8) | ((col[2] & 0xFFu) << 16) | ((col[3] & 0xFFu) << 24) | qhi;
                            Reg128 q;
                            std::memcpy(&q, cur + 32, 16);
                            gs::write_packed(0x4, q);
                        }
                        i += 3 * run - 1;
                        p.loop += run;
                        p.active = p.loop < p.nloop;
                        break;
                    }
                    if (pattern == 0x512) {
                        const auto run = std::min(p.nloop - p.loop, (qwc - i) / 3);
                        const std::uint8_t *cur = at;
                        gs::State &s = gs::g_state;
                        for (std::uint32_t k = 0; k < run; ++k, cur += 48) {
                            std::uint64_t st;
                            std::uint32_t qb, col[4];
                            std::memcpy(&st, cur, 8);
                            std::memcpy(&qb, cur + 8, 4);
                            std::memcpy(col, cur + 16, 16);
                            s.st = st;
                            std::memcpy(&s.q, &qb, 4);
                            s.rgbaq = (col[0] & 0xFFu) | ((col[1] & 0xFFu) << 8) | ((col[2] & 0xFFu) << 16) | ((col[3] & 0xFFu) << 24) |
                                      (static_cast<std::uint64_t>(qb) << 32);
                            Reg128 q;
                            std::memcpy(&q, cur + 32, 16);
                            gs::write_packed(0x5, q);
                        }
                        i += 3 * run - 1;
                        p.loop += run;
                        p.active = p.loop < p.nloop;
                        break;
                    }
                }
                if (p.nreg == 1 && (p.regs & 0xFu) == 0xEu) {
                    const auto run = std::min(p.nloop - p.loop, qwc - i);
                    const std::uint8_t *cur = at;
                    for (std::uint32_t k = 0; k < run; ++k, cur += 16) {
                        std::uint64_t lo, hi;
                        std::memcpy(&lo, cur, 8);
                        std::memcpy(&hi, cur + 8, 8);
                        gs::write(static_cast<std::uint32_t>(hi & 0xFFu), lo);
                    }
                    i += run - 1;
                    p.loop += run;
                    p.active = p.loop < p.nloop;
                    break;
                }
            }
            {
                Reg128 q;
                std::memcpy(&q, at, 16);
                sink.packed(static_cast<std::uint32_t>(p.regs >> (p.reg * 4)) & 0xFu, q);
            }
            if (++p.reg >= p.nreg) {
                p.reg = 0;
                if (++p.loop >= p.nloop) p.active = false;
            }
            break;
        case 1: {
            Reg128 q;
            std::memcpy(&q, at, 16);
            for (int half = 0; half < 2 && p.active; ++half) {
                sink.reglist(static_cast<std::uint32_t>(p.regs >> (p.reg * 4)) & 0xFu, q.d[half]);
                if (++p.reg >= p.nreg) {
                    p.reg = 0;
                    if (++p.loop >= p.nloop) p.active = false;
                }
            }
            break;
        }
        default: {
            const std::uint32_t run = std::min(qwc - i, p.nloop - p.loop);
            sink.image(at, run);
            p.loop += run;
            i += run - 1;
            if (p.loop >= p.nloop) p.active = false;
            break;
        }
        }
    }
}

struct GsSink {
    int path;
    void tag(const Path &p, const Reg128 &q) {
        if constexpr (kDiagnostics) ++g_tags[path][p.flg];
        gs::g_state.q = 1.0f;
        if (((q.d[0] >> 46) & 1u) && p.flg == 0) gs::write(0x00, (q.d[0] >> 47) & 0x7FFu);
    }
    void packed(std::uint32_t reg, const Reg128 &q) { gs::write_packed(reg, q); }
    void reglist(std::uint32_t reg, std::uint64_t value) { gs::write(reg, value); }
    void image(const std::uint8_t *data, std::uint32_t qwords) { gs::write_image(data, qwords); }
};

struct ProbeSink {
    void tag(const Path &, const Reg128 &) {}
    void packed(std::uint32_t, const Reg128 &) {}
    void reglist(std::uint32_t, std::uint64_t) {}
    void image(const std::uint8_t *, std::uint32_t) {}
};

// A packed tag has up to 16 four-bit register selectors. Reduce each
// selector's difference from A+D into its low bit, ignoring unused slots.
constexpr bool has_address_data(std::uint64_t regs, unsigned nreg) {
    auto different = regs ^ 0xeeeeeeeeeeeeeeeeull;
    different |= different >> 2;
    different |= different >> 1;
    const auto used = 0x1111111111111111ull >> (4 * (16 - nreg));
    return (~different & used) != 0;
}

template <bool StopAtEop = false> std::uint32_t scan(Path &p, const std::uint8_t *data, std::uint32_t qwc) {
    std::uint32_t i = 0;
    while (i < qwc) {
        // A prior transfer may already have ended at EOP. Consume at least
        // one word of this transfer before checking for its boundary.
        if constexpr (StopAtEop)
            if (i && !p.active && p.eop) return i;
        if (!p.active) {
            Reg128 q;
            std::memcpy(&q, data + static_cast<std::size_t>(i) * 16, 16);
            p.nloop = static_cast<std::uint32_t>(q.d[0]) & 0x7FFFu;
            p.eop = (q.d[0] >> 15) & 1u;
            p.flg = static_cast<std::uint32_t>(q.d[0] >> 58) & 3u;
            p.nreg = static_cast<std::uint32_t>(q.d[0] >> 60) & 0xFu;
            if (!p.nreg) p.nreg = 16;
            p.regs = q.d[1];
            p.loop = 0;
            p.reg = 0;
            p.address_data = p.flg == 0 && has_address_data(p.regs, p.nreg);
            p.active = p.nloop != 0;
            ++i;
            continue;
        }
        if (p.flg == 0 && p.address_data) {
            if (p.nreg == 1) {
                const auto run = std::min(p.nloop - p.loop, qwc - i);
                const std::uint8_t *at = data + static_cast<std::size_t>(i) * 16;
                for (std::uint32_t k = 0; k < run; ++k, at += 16) {
                    const std::uint8_t reg = at[8];
                    if (reg >= 0x60 && reg <= 0x62) {
                        std::uint64_t value;
                        std::memcpy(&value, at, 8);
                        gs::signal(reg, value);
                    }
                }
                i += run;
                p.loop += run;
                p.active = p.loop < p.nloop;
                continue;
            }
            for (; i < qwc && p.active; ++i) {
                const std::uint8_t *at = data + static_cast<std::size_t>(i) * 16;
                if (at[8] >= 0x60 && at[8] <= 0x62 && ((p.regs >> (p.reg * 4)) & 0xFu) == 0xEu) {
                    std::uint64_t value;
                    std::memcpy(&value, at, 8);
                    gs::signal(at[8], value);
                }
                if (++p.reg >= p.nreg) {
                    p.reg = 0;
                    if (++p.loop >= p.nloop) p.active = false;
                }
            }
            continue;
        }
        // NLOOP is 15 bits and NREG is at most 16. Complete packets
        // need no division. Only a split register list needs a cursor.
        const auto loops = p.nloop - p.loop;
        const auto left = p.flg >= 2 ? loops : loops * p.nreg - p.reg;
        const auto words = p.flg == 1 ? (left + 1) / 2 : left;
        if (words <= qwc - i) {
            i += words;
            p.loop = p.nloop;
            p.reg = 0;
            p.active = false;
            continue;
        }
        const auto remaining = qwc - i;
        if (p.flg >= 2) {
            p.loop += remaining;
        } else {
            const auto cursor = p.reg + (p.flg == 1 ? remaining * 2 : remaining);
            p.loop += cursor / p.nreg;
            p.reg = cursor % p.nreg;
        }
        return qwc;
    }
    return i;
}

Path g_scan[4];

} // namespace

void reset() {
    g_stat = 0;
    g_masked_path3.clear();
    g_masked_path3_begin = 0;
    if (gs::queue::active()) {
        for (Path &p : g_scan) p = Path{};
        gs::queue::post(gs::queue::kGifReset, 0, 0, nullptr, 0);
        return;
    }
    render_reset();
}

void render_reset() {
    for (Path &p : g_paths) p = Path{};
}

void render(int path, const std::uint8_t *data, std::uint32_t qwc) {
    GsSink sink{path};
    walk(g_paths[path], data, qwc, sink);
}

void transfer(int path, const std::uint8_t *data, std::uint32_t qwc) {
    if (path == 3 && ((g_stat & 2u) || !g_masked_path3.empty())) {
        // Reclaim consumed storage only after at least half has been read.
        // Moving the unread tail for every EOP made long streams quadratic.
        if (g_masked_path3_begin >= g_masked_path3.size() - g_masked_path3_begin) compact_masked_path3();
        g_masked_path3.insert(g_masked_path3.end(), data, data + static_cast<std::size_t>(qwc) * 16);
        return;
    }
    if (!gs::queue::active()) {
        render(path, data, qwc);
        return;
    }
    if (gs::queue::role() != gs::queue::Role::Vu) scan(g_scan[path], data, qwc);
    gs::queue::post(gs::queue::kGif, static_cast<std::uint32_t>(path), qwc, data, qwc * 16);
}

void scan_signals(int path, const std::uint8_t *data, std::uint32_t qwc) { scan(g_scan[path], data, qwc); }

bool busy(int path) { return g_paths[path].active; }

void stats() {
    if constexpr (kDiagnostics) {
        std::fprintf(stderr, "[gif] deferred PATH3: %zu bytes\n", g_masked_path3.size() - g_masked_path3_begin);
        for (int p = 1; p < 4; ++p)
            std::fprintf(stderr, "[gif] path %d tags: packed %llu reglist %llu image %llu\n", p,
                         static_cast<unsigned long long>(g_tags[p][0]), static_cast<unsigned long long>(g_tags[p][1]),
                         static_cast<unsigned long long>(g_tags[p][2] + g_tags[p][3]));
    }
}

std::uint32_t read(std::uint32_t a) {
    // While PATH3 is masked a real GIF holds the stalled channel 2 transfer in its FIFO, and
    // games wait for FQC to read non-zero before they touch the GS. Report the
    // stalled FIFO full while the mask holds deferred texture packets.
    if ((a & 0xF0u) == 0x20u) return g_stat | ((g_stat & 2u) ? 16u << 24 : 0u);
    return 0;
}

void write(std::uint32_t a, std::uint32_t v) {
    if ((a & 0xF0u) == 0x00u && (v & 1u)) reset();
    if ((a & 0xF0u) == 0x10u) g_stat = (g_stat & ~1u) | (v & 1u);
}

void set_path3_masked(bool masked) {
    if (gs::queue::role() == gs::queue::Role::Vu) return;
    g_stat = (g_stat & ~2u) | (masked ? 2u : 0u);
    if (!masked && !g_masked_path3.empty()) {
        // VIF can mask PATH3 again between texture packets. Releasing the
        // entire DMA chain here overwrites a streamed texture before PATH1
        // has used it. Advance through one EOP boundary at a time.
        const std::uint8_t *pending = g_masked_path3.data() + g_masked_path3_begin;
        const auto available = static_cast<std::uint32_t>((g_masked_path3.size() - g_masked_path3_begin) / 16);
        std::uint32_t words = 0;
        if (!gs::queue::active()) {
            Path probe = g_paths[3];
            ProbeSink sink;
            do {
                walk(probe, pending + static_cast<std::size_t>(words) * 16, 1, sink);
                ++words;
            } while (words < available && (probe.active || !probe.eop));
            render(3, pending, words);
        } else {
            // The signal scan already knows each tag's length. Stop it at
            // the first complete packet instead of probing every image word.
            words = scan<true>(g_scan[3], pending, available);
            // post copies the payload before returning; the backing storage
            // remains valid throughout delivery, including a queue wait.
            gs::queue::post(gs::queue::kGif, 3, words, pending, words * 16);
        }
        g_masked_path3_begin += static_cast<std::size_t>(words) * 16;
        if (g_masked_path3_begin == g_masked_path3.size()) {
            g_masked_path3.clear();
            g_masked_path3_begin = 0;
        }
    }
    static const bool trace = kDiagnostics && std::getenv("PS2_TRACE_PATH3") != nullptr;
    if (trace) std::fprintf(stderr, "[gif] path3 %s\n", masked ? "masked" : "unmasked");
}

} // namespace ps2::gif

namespace ps2::gif {

void state(ps2::state::Stream &s) {
    s.tag("gif");
    s.pod(g_paths);
    s.pod(g_stat);
    s.pod(g_tags);
    s.pod(g_scan);
    if (s.version() >= 5) {
        // Keep the version-5 layout: snapshots contain only unread bytes.
        if (s.saving())
            compact_masked_path3();
        else
            g_masked_path3_begin = 0;
        s.vec(g_masked_path3);
    } else if (s.loading()) {
        g_masked_path3.clear();
        g_masked_path3_begin = 0;
    }
}

} // namespace ps2::gif
