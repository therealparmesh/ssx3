#include "ps2/vu_ops.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr std::uint32_t kMask = 16383u;
constexpr int kAcc = 32;

struct Program {
    std::uint64_t key;
    std::uint32_t entry;
    std::vector<std::uint8_t> code;
    std::vector<std::uint32_t> leaf{};
};

std::uint32_t load32(const std::uint8_t *src) {
    std::uint32_t v;
    std::memcpy(&v, src, 4);
    return v;
}

std::uint32_t word(const std::vector<std::uint8_t> &code, std::uint32_t at) { return load32(code.data() + (at & kMask)); }

std::string label(std::uint32_t pc) { return std::format("L_{:04X}", pc); }

bool lane(unsigned dest, int i) { return dest & (8u >> i); }

struct Upper {
    std::string pre, post;
    std::string product;
    bool accumulate = false;
    bool sets_flags = false;
    int target = -1;
    unsigned mask = 0;
    bool normalized = false;
    std::vector<int> shadow_reads;
};

std::string vf(unsigned i, int lane_index) {
    if (!i) return lane_index == 3 ? "0x3F800000u" : "0u";
    return std::format("r.vf[{}].w[{}]", i, lane_index);
}

std::string vreg(unsigned i) { return i ? std::format("vload(r.vf[{}])", i) : "v4u{0u, 0u, 0u, 0x3F800000u}"; }

std::string shadow(int reg) { return reg == kAcc ? "nacc" : std::format("n{}", reg); }
std::string raw(int reg) { return reg == kAcc ? "r.acc" : std::format("r.vf[{}]", reg); }

std::string lane_mask(unsigned d) {
    std::string mask = "v4u{";
    for (int i = 0; i < 4; ++i) mask += std::string(i ? ", " : "") + (lane(d, i) ? "0xFFFFFFFFu" : "0u");
    return mask + "}";
}

Upper upper(std::uint32_t hi, bool flags_live) {
    Upper u;
    const unsigned dest = (hi >> 21) & 15u, ft = (hi >> 16) & 31u, fs = (hi >> 11) & 31u, fd = (hi >> 6) & 31u, bc = hi & 3u;
    const unsigned funct = hi & 63u;
    enum Kind { Nop, Add, Sub, Madd, Msub, Max, Min, Mul, Abs, Ftoi, Itof, Clip, Opmula, Opmsub } kind = Nop;
    enum Src { Vec, Bc, Q, I } src = Vec;
    int target = -1;
    bool flags = false;
    int frac = 0;
    static const int kFrac[4] = {0, 4, 12, 15};
    const auto set = [&](Kind k, Src s, int t, bool f) {
        kind = k;
        src = s;
        target = t;
        flags = f;
    };
    if (funct < 0x3C) {
        switch (funct) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03: set(Add, Bc, fd, true); break;
        case 0x04:
        case 0x05:
        case 0x06:
        case 0x07: set(Sub, Bc, fd, true); break;
        case 0x08:
        case 0x09:
        case 0x0A:
        case 0x0B: set(Madd, Bc, fd, true); break;
        case 0x0C:
        case 0x0D:
        case 0x0E:
        case 0x0F: set(Msub, Bc, fd, true); break;
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13: set(Max, Bc, fd, false); break;
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17: set(Min, Bc, fd, false); break;
        case 0x18:
        case 0x19:
        case 0x1A:
        case 0x1B: set(Mul, Bc, fd, true); break;
        case 0x1C: set(Mul, Q, fd, true); break;
        case 0x1D: set(Max, I, fd, false); break;
        case 0x1E: set(Mul, I, fd, true); break;
        case 0x1F: set(Min, I, fd, false); break;
        case 0x20: set(Add, Q, fd, true); break;
        case 0x21: set(Madd, Q, fd, true); break;
        case 0x22: set(Add, I, fd, true); break;
        case 0x23: set(Madd, I, fd, true); break;
        case 0x24: set(Sub, Q, fd, true); break;
        case 0x25: set(Msub, Q, fd, true); break;
        case 0x26: set(Sub, I, fd, true); break;
        case 0x27: set(Msub, I, fd, true); break;
        case 0x28: set(Add, Vec, fd, true); break;
        case 0x29: set(Madd, Vec, fd, true); break;
        case 0x2A: set(Mul, Vec, fd, true); break;
        case 0x2B: set(Max, Vec, fd, false); break;
        case 0x2C: set(Sub, Vec, fd, true); break;
        case 0x2D: set(Msub, Vec, fd, true); break;
        case 0x2E: set(Opmsub, Vec, fd, true); break;
        case 0x2F: set(Min, Vec, fd, false); break;
        default: break;
        }
    } else {
        const unsigned index = ((hi >> 6) & 31u) * 4u + (funct & 3u);
        switch (index) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03: set(Add, Bc, kAcc, true); break;
        case 0x04:
        case 0x05:
        case 0x06:
        case 0x07: set(Sub, Bc, kAcc, true); break;
        case 0x08:
        case 0x09:
        case 0x0A:
        case 0x0B: set(Madd, Bc, kAcc, true); break;
        case 0x0C:
        case 0x0D:
        case 0x0E:
        case 0x0F: set(Msub, Bc, kAcc, true); break;
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            set(Itof, Vec, static_cast<int>(ft), false);
            frac = kFrac[index & 3u];
            break;
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
            set(Ftoi, Vec, static_cast<int>(ft), false);
            frac = kFrac[index & 3u];
            break;
        case 0x18:
        case 0x19:
        case 0x1A:
        case 0x1B: set(Mul, Bc, kAcc, true); break;
        case 0x1C: set(Mul, Q, kAcc, true); break;
        case 0x1D: set(Abs, Vec, static_cast<int>(ft), false); break;
        case 0x1E: set(Mul, I, kAcc, true); break;
        case 0x1F: set(Clip, Vec, -1, false); break;
        case 0x20: set(Add, Q, kAcc, true); break;
        case 0x21: set(Madd, Q, kAcc, true); break;
        case 0x22: set(Add, I, kAcc, true); break;
        case 0x23: set(Madd, I, kAcc, true); break;
        case 0x24: set(Sub, Q, kAcc, true); break;
        case 0x25: set(Msub, Q, kAcc, true); break;
        case 0x26: set(Sub, I, kAcc, true); break;
        case 0x27: set(Msub, I, kAcc, true); break;
        case 0x28: set(Add, Vec, kAcc, true); break;
        case 0x29: set(Madd, Vec, kAcc, true); break;
        case 0x2A: set(Mul, Vec, kAcc, true); break;
        case 0x2C: set(Sub, Vec, kAcc, true); break;
        case 0x2D: set(Msub, Vec, kAcc, true); break;
        case 0x2E: set(Opmula, Vec, kAcc, true); break;
        default: break;
        }
    }
    if (kind == Nop) return u;
    if (kind == Clip) {
        u.pre = std::format("const std::uint32_t uclip = clip_value(r, r.vf[{}], r.vf[{}].w[3]); ", fs, ft);
        u.post = "r.clip = uclip; fl.set_clip(uclip, fl.t); ";
        return u;
    }
    unsigned d = dest;
    if (kind == Opmula || kind == Opmsub) d = 0xE;
    if (d == 0 || (target == 0 && !(flags && flags_live))) return u;
    const std::string dst = target == kAcc ? "r.acc" : std::format("r.vf[{}]", target);
    const bool arithmetic = kind == Add || kind == Sub || kind == Mul || kind == Madd || kind == Msub || kind == Opmula || kind == Opmsub;
    if (target != 0) {
        u.target = target;
        u.mask = d;
        u.normalized = arithmetic;
    }
    if (arithmetic) {
        const auto operand = [&](unsigned reg) -> std::string {
            if (!reg) return vreg(0);
            u.shadow_reads.push_back(static_cast<int>(reg));
            return shadow(static_cast<int>(reg));
        };
        std::string nb;
        switch (src) {
        case Vec: nb = operand(ft); break;
        case Bc:
            if (ft) u.shadow_reads.push_back(static_cast<int>(ft));
            nb = ft ? std::format("vsplat(n{}[{}])", ft, bc) : std::format("vsplat({})", vf(0, static_cast<int>(bc)));
            break;
        case Q: nb = "vfix(vsplat(r.q))"; break;
        default: nb = "vfix(vsplat(r.i))"; break;
        }
        const std::string ns = operand(fs);
        if (kind == Madd || kind == Msub || kind == Opmsub) u.shadow_reads.push_back(kAcc);
        // VF00.w is +1. The shadow operand is already normalized, so
        // multiplying it by +1 preserves every bit, including negative zero.
        // Keep the usual delayed write, lane mask and flag updates below.
        const bool times_one = src == Bc && ft == 0 && bc == 3;
        // Only full accumulator writes with dead flags may be postponed.
        // MSUB negates the product (IEEE-754 sign flip is exact), reusing sum_products.
        if ((kind == Mul || kind == Madd || kind == Msub) && (target != kAcc || (!flags_live && d == 0xF))) {
            const std::string prod = times_one ? std::format("(v4f)({})", ns) : std::format("(v4f)({}) * (v4f)({})", ns, nb);
            u.product = kind == Msub ? std::format("-({})", prod) : prod;
            u.accumulate = kind != Mul;
        }
        std::string result;
        switch (kind) {
        case Add: result = std::format("vaddn({}, {})", ns, nb); break;
        case Sub: result = std::format("vsubn({}, {})", ns, nb); break;
        case Mul: result = times_one ? ns : std::format("vmuln({}, {})", ns, nb); break;
        case Madd: result = times_one ? std::format("vaddn(nacc, {})", ns) : std::format("vmaddn(nacc, {}, {})", ns, nb); break;
        case Msub: result = times_one ? std::format("vsubn(nacc, {})", ns) : std::format("vmsubn(nacc, {}, {})", ns, nb); break;
        // The outer product uses YZX and ZXY, respectively. Rotate the
        // normalized snapshots before the paired lower instruction runs.
        // The XYZ mask below preserves W and excludes it from MAC flags.
        case Opmula:
        case Opmsub: {
            const auto a = std::format("__builtin_shufflevector({0}, {0}, 1, 2, 0, 3)", ns);
            const auto b = std::format("__builtin_shufflevector({0}, {0}, 2, 0, 1, 3)", nb);
            result = kind == Opmula ? std::format("vmuln({}, {})", a, b) : std::format("vmsubn(nacc, {}, {})", a, b);
            break;
        }
        default: std::abort();
        }
        u.pre += std::format("const v4u uv = {}; ", result);
    } else {
        std::string vb;
        switch (src) {
        case Vec: vb = vreg(ft); break;
        case Bc: vb = std::format("vsplat({})", vf(ft, static_cast<int>(bc))); break;
        case Q: vb = "vsplat(r.q)"; break;
        default: vb = "vsplat(r.i)"; break;
        }
        const std::string vs = vreg(fs);
        std::string e;
        switch (kind) {
        case Max: e = std::format("vmax({}, {})", vs, vb); break;
        case Min: e = std::format("vmin({}, {})", vs, vb); break;
        case Abs: e = std::format("vabs({})", vs); break;
        case Ftoi: e = std::format("vftoi({}, {})", vs, frac); break;
        case Itof: e = std::format("vitof({}, {})", vs, frac); break;
        default: break;
        }
        u.pre = std::format("const v4u uv = {}; ", e);
    }
    if (target == 0) {
        u.post = std::format("{{ Reg128 uf; vstore(uf, uv); flags(r, uf, {}u); fl.set_mac(r.mac, r.status); }} ", d);
        u.sets_flags = true;
        return u;
    }
    if (d == 0xF)
        u.post += std::format("vstore({}, uv); ", dst);
    else
        u.post += std::format("vstore({0}, vsel(vload({0}), uv, {1})); ", dst, lane_mask(d));
    u.sets_flags = flags;
    if (flags && flags_live) u.post += std::format("flags(r, {}, {}u); fl.set_mac(r.mac, r.status); ", dst, d);
    return u;
}

std::string lanes_copy(unsigned dest, const std::string &to, const std::string &from_qword) {
    if (dest == 0xF) return std::format("std::memcpy(&{}, {}, 16); ", to, from_qword);
    std::string s;
    for (int i = 0; i < 4; ++i)
        if (lane(dest, i)) s += std::format("std::memcpy(&{}.w[{}], {} + {}, 4); ", to, i, from_qword, i * 4);
    return s;
}

std::string lanes_store(unsigned dest, const std::string &qword_expr, const std::string &from) {
    if (dest == 0xF) return std::format("std::memcpy({}, &{}, 16); ", qword_expr, from);
    std::string s;
    for (int i = 0; i < 4; ++i)
        if (lane(dest, i)) s += std::format("std::memcpy({} + {}, &{}.w[{}], 4); ", qword_expr, i * 4, from, i);
    return s;
}

struct Lower {
    std::string code;
    int writes = -1;
    bool reads_flags = false, reads_status = false, reads_clip = false;
    bool branch = false, jump = false, kick = false;
    std::uint32_t target = 0;
    bool supported = true;
};

Lower lower(std::uint32_t w, std::uint32_t pc) {
    Lower l;
    const unsigned dest = (w >> 21) & 15u, it = (w >> 16) & 15u, is = (w >> 11) & 15u, id = (w >> 6) & 15u;
    const unsigned ft = (w >> 16) & 31u, fs = (w >> 11) & 31u;
    const std::int32_t imm11 = static_cast<std::int32_t>(w << 21) >> 21;
    std::string &c = l.code;
    if ((w >> 25) == 0x40u) {
        const unsigned funct = w & 63u;
        if (funct < 0x3C) {
            switch (funct) {
            case 0x30: c = std::format("set_vi(r, {}, r.vi[{}] + r.vi[{}]); ", id, is, it); break;
            case 0x31: c = std::format("set_vi(r, {}, r.vi[{}] - r.vi[{}]); ", id, is, it); break;
            case 0x32:
                c = std::format("set_vi(r, {}, r.vi[{}] + {}u); ", it, is,
                                static_cast<std::uint32_t>(static_cast<std::int32_t>(((w >> 6) & 31u) << 27) >> 27));
                break;
            case 0x34: c = std::format("set_vi(r, {}, r.vi[{}] & r.vi[{}]); ", id, is, it); break;
            case 0x35: c = std::format("set_vi(r, {}, r.vi[{}] | r.vi[{}]); ", id, is, it); break;
            default: l.supported = false; break;
            }
            return l;
        }
        const unsigned index = ((w >> 6) & 31u) * 4u + (funct & 3u);
        const unsigned fsf = (w >> 21) & 3u, ftf = (w >> 23) & 3u;
        switch (index) {
        case 0x30:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft)
                for (int i = 0; i < 4; ++i)
                    if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = r.vf[{}].w[{}]; ", ft, i, fs, i);
            break;
        case 0x31:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft) {
                c = std::format("{{ const Reg128 m = r.vf[{}]; ", fs);
                for (int i = 0; i < 4; ++i)
                    if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = m.w[{}]; ", ft, i, (i + 1) & 3);
                c += "} ";
            }
            break;
        case 0x34:
            if (ft) l.writes = static_cast<int>(ft);
            c = std::format("{{ const std::uint8_t *q = qword(mem, r.vi[{}]); ", is);
            if (ft) c += lanes_copy(dest, std::format("r.vf[{}]", ft), "q");
            c += std::format("set_vi(r, {}, r.vi[{}] + 1u); }} ", is, is);
            break;
        case 0x35:
            c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}]); ", it) + lanes_store(dest, "q", std::format("r.vf[{}]", fs)) +
                std::format("set_vi(r, {}, r.vi[{}] + 1u); }} ", it, it);
            break;
        case 0x36:
            if (ft) l.writes = static_cast<int>(ft);
            c = std::format("{{ set_vi(r, {}, r.vi[{}] - 1u); const std::uint8_t *q = qword(mem, r.vi[{}]); ", is, is, is);
            if (ft) c += lanes_copy(dest, std::format("r.vf[{}]", ft), "q");
            c += "} ";
            break;
        case 0x37:
            c = std::format("{{ set_vi(r, {}, r.vi[{}] - 1u); std::uint8_t *q = qword(mem, r.vi[{}]); ", it, it, it) +
                lanes_store(dest, "q", std::format("r.vf[{}]", fs)) + "} ";
            break;
        case 0x38:
            c = std::format(
                "{{ const std::uint32_t qb = fl.begin_q(r); vu::div(r, r.vf[{}].w[{}], r.vf[{}].w[{}]); fl.end_q(r, qb, 7u); }} ", fs, fsf,
                ft, ftf);
            break;
        case 0x39:
            c = std::format("{{ const std::uint32_t qb = fl.begin_q(r); vu::sqrt(r, r.vf[{}].w[{}]); fl.end_q(r, qb, 7u); }} ", ft, ftf);
            break;
        case 0x3A:
            c = std::format(
                "{{ const std::uint32_t qb = fl.begin_q(r); vu::rsqrt(r, r.vf[{}].w[{}], r.vf[{}].w[{}]); fl.end_q(r, qb, 13u); }} ", fs,
                fsf, ft, ftf);
            break;
        case 0x3B: c = "fl.flush_q(r); "; break;
        case 0x3C: c = std::format("set_vi(r, {}, r.vf[{}].w[{}]); ", it, fs, fsf); break;
        case 0x3D:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft) {
                c = std::format(
                    "{{ const std::uint32_t v = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(r.vi[{}]))); ",
                    is);
                for (int i = 0; i < 4; ++i)
                    if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = v; ", ft, i);
                c += "} ";
            }
            break;
        case 0x3E:
            for (int i = 0; i < 4; ++i)
                if (lane(dest, i)) {
                    c = std::format("{{ std::uint16_t v; std::memcpy(&v, qword(mem, r.vi[{}]) + {}, 2); set_vi(r, {}, v); }} ", is, i * 4,
                                    it);
                    break;
                }
            break;
        case 0x3F:
            c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}]); const std::uint32_t v = r.vi[{}]; ", is, it);
            for (int i = 0; i < 4; ++i)
                if (lane(dest, i)) c += std::format("std::memcpy(q + {}, &v, 4); ", i * 4);
            c += "} ";
            break;
        case 0x40:
            if (ft) l.writes = static_cast<int>(ft);
            c = "r.r = vu::rand_next(r.r); ";
            if (ft)
                for (int i = 0; i < 4; ++i)
                    if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = r.r | fp::kOne; ", ft, i);
            break;
        case 0x41:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft)
                for (int i = 0; i < 4; ++i)
                    if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = (r.r & 0x7FFFFFu) | fp::kOne; ", ft, i);
            break;
        case 0x42: c = std::format("r.r = r.vf[{}].w[{}] & 0x7FFFFFu; ", fs, fsf); break;
        case 0x43: c = std::format("r.r = (r.r ^ r.vf[{}].w[{}]) & 0x7FFFFFu; ", fs, fsf); break;
        case 0x64:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft)
                for (int i = 0; i < 4; ++i)
                    if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = r.p; ", ft, i);
            break;
        case 0x68: c = std::format("set_vi(r, {}, vu::top()); ", it); break;
        case 0x69: c = std::format("set_vi(r, {}, vu::itop()); ", it); break;
        case 0x6C:
            l.kick = true;
            c = std::format("vu::kick(1, r.vi[{}]); ", is);
            break;
        case 0x70:
        case 0x71:
        case 0x72:
        case 0x73:
        case 0x74:
        case 0x75:
        case 0x76:
        case 0x78:
        case 0x79:
        case 0x7A:
        case 0x7C:
        case 0x7D:
        case 0x7E: c = std::format("efu(r, {}u, {}u, {}u); ", index, fs, fsf); break;
        case 0x7B: break;
        default: l.supported = false; break;
        }
        return l;
    }
    const std::uint32_t imm15 = ((w >> 10) & 0x7800u) | (w & 0x7FFu);
    const std::uint32_t imm12 = ((w >> 10) & 0x800u) | (w & 0x7FFu);
    const std::uint32_t target = (pc + 8u + static_cast<std::uint32_t>(imm11) * 8u) & kMask;
    switch (w >> 25) {
    case 0x00:
        if (ft) l.writes = static_cast<int>(ft);
        c = std::format("{{ const std::uint8_t *q = qword(mem, r.vi[{}] + {}u); ", is, static_cast<std::uint32_t>(imm11));
        if (ft) c += lanes_copy(dest, std::format("r.vf[{}]", ft), "q");
        c += "} ";
        break;
    case 0x01:
        c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}] + {}u); ", it, static_cast<std::uint32_t>(imm11)) +
            lanes_store(dest, "q", std::format("r.vf[{}]", fs)) + "} ";
        break;
    case 0x04:
        for (int i = 0; i < 4; ++i)
            if (lane(dest, i)) {
                c = std::format("{{ std::uint16_t v; std::memcpy(&v, qword(mem, r.vi[{}] + {}u) + {}, 2); set_vi(r, {}, v); }} ", is,
                                static_cast<std::uint32_t>(imm11), i * 4, it);
                break;
            }
        break;
    case 0x05:
        c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}] + {}u); const std::uint32_t v = r.vi[{}]; ", is,
                        static_cast<std::uint32_t>(imm11), it);
        for (int i = 0; i < 4; ++i)
            if (lane(dest, i)) c += std::format("std::memcpy(q + {}, &v, 4); ", i * 4);
        c += "} ";
        break;
    case 0x08: c = std::format("set_vi(r, {}, r.vi[{}] + {}u); ", it, is, imm15); break;
    case 0x09: c = std::format("set_vi(r, {}, r.vi[{}] - {}u); ", it, is, imm15); break;
    case 0x10:
        c = std::format("set_vi(r, 1, (fl.clip() & 0xFFFFFFu) == {}u ? 1u : 0u); ", w & 0xFFFFFFu);
        l.reads_clip = true;
        break;
    case 0x11: c = std::format("r.clip = {}u; fl.set_clip(r.clip, fl.t - 4u); ", w & 0xFFFFFFu); break;
    case 0x12:
        c = std::format("set_vi(r, 1, (fl.clip() & {}u) ? 1u : 0u); ", w & 0xFFFFFFu);
        l.reads_clip = true;
        break;
    case 0x13:
        c = std::format("set_vi(r, 1, ((fl.clip() | {}u) & 0xFFFFFFu) == 0xFFFFFFu ? 1u : 0u); ", w & 0xFFFFFFu);
        l.reads_clip = true;
        break;
    case 0x14:
        c = std::format("set_vi(r, {}, (fl.status() & 0xFFFu) == {}u ? 1u : 0u); ", it, imm12);
        l.reads_flags = l.reads_status = true;
        break;
    case 0x15:
        c = std::format("r.status = (fl.status() & 0x3Fu) | ({}u & 0xFC0u); fl.force_mac(r.mac, r.status); ", imm12);
        l.reads_flags = l.reads_status = true;
        break;
    case 0x16:
        c = std::format("set_vi(r, {}, fl.status() & {}u); ", it, imm12);
        l.reads_flags = l.reads_status = true;
        break;
    case 0x17:
        c = std::format("set_vi(r, {}, ((fl.status() | {}u) & 0xFFFu) == 0xFFFu ? 1u : 0u); ", it, imm12);
        l.reads_flags = l.reads_status = true;
        break;
    case 0x18:
        c = std::format("set_vi(r, {}, (fl.mac() & 0xFFFFu) == r.vi[{}] ? 1u : 0u); ", it, is);
        l.reads_flags = true;
        break;
    case 0x1A:
        c = std::format("set_vi(r, {}, fl.mac() & r.vi[{}]); ", it, is);
        l.reads_flags = true;
        break;
    case 0x1B:
        c = std::format("set_vi(r, {}, ((fl.mac() | r.vi[{}]) & 0xFFFFu) == 0xFFFFu ? 1u : 0u); ", it, is);
        l.reads_flags = true;
        break;
    case 0x1C:
        c = std::format("set_vi(r, {}, fl.clip() & 0xFFFu); ", it);
        l.reads_clip = true;
        break;
    case 0x20:
        c = "pend = true; ";
        l.branch = true;
        l.target = target;
        break;
    case 0x21:
        c = std::format("set_vi(r, {}, {}u); pend = true; ", it, (pc + 16u) / 8u);
        l.branch = true;
        l.target = target;
        break;
    case 0x24:
        c = std::format("jpc = (static_cast<std::uint32_t>(r.vi[{}]) * 8u) & {}u; pendj = true; ", is, kMask);
        l.jump = true;
        break;
    case 0x25:
        c = std::format("jpc = (static_cast<std::uint32_t>(r.vi[{}]) * 8u) & {}u; set_vi(r, {}, {}u); pendj = true; ", is, kMask, it,
                        (pc + 16u) / 8u);
        l.jump = true;
        break;
    case 0x28:
        c = std::format("pend = r.vi[{}] == r.vi[{}]; ", is, it);
        l.branch = true;
        l.target = target;
        break;
    case 0x29:
        c = std::format("pend = r.vi[{}] != r.vi[{}]; ", is, it);
        l.branch = true;
        l.target = target;
        break;
    case 0x2C:
        c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) < 0; ", is);
        l.branch = true;
        l.target = target;
        break;
    case 0x2D:
        c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) > 0; ", is);
        l.branch = true;
        l.target = target;
        break;
    case 0x2E:
        c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) <= 0; ", is);
        l.branch = true;
        l.target = target;
        break;
    case 0x2F:
        c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) >= 0; ", is);
        l.branch = true;
        l.target = target;
        break;
    default: l.supported = false; break;
    }
    return l;
}

bool upper_sets_flags(std::uint32_t hi) { return upper(hi, true).sets_flags; }

void replace_all(std::string &s, const std::string &from, const std::string &to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
}

std::string local_vi(std::string o) {
    std::string declare, sync;
    replace_all(o, "set_vi(r, 0, ", "drop_vi(");
    replace_all(o, "r.vi[0]", "0u");
    for (int n = 1; n < 16; ++n) {
        const std::string set = std::format("set_vi(r, {}, ", n), get = std::format("r.vi[{}]", n);
        const bool written = o.find(set) != std::string::npos;
        if (!written && o.find(get) == std::string::npos) continue;
        replace_all(o, set, std::format("set_vi(i{}, ", n));
        replace_all(o, get, std::format("i{}", n));
        declare += std::format("    std::uint16_t i{} = r.vi[{}];\n", n, n);
        if (written) sync += std::format("r.vi[{}] = i{}; ", n, n);
    }
    const std::size_t body = o.find("    goto L_");
    o.insert(body, declare);
    if (!sync.empty()) {
        replace_all(o, "vu::interpret(", sync + "vu::interpret(");
        replace_all(o, "vu::resume_vu0(", sync + "vu::resume_vu0(");
        replace_all(o, "r.tpc = ", sync + "r.tpc = ");
    }
    return o;
}

// The integer register a lower instruction's code writes, or -1.
int vi_written(const std::string &code) {
    const std::size_t at = code.find("set_vi(r, ");
    if (at == std::string::npos) return -1;
    return std::atoi(code.c_str() + at + 10);
}

// MULA, MADDA ... MADD form an ordered sum. Capture each product before
// its paired lower instruction can overwrite a source. Delay only the
// unobservable ACC writes, never a memory access, flag update or branch.
struct ProductChain {
    std::vector<Upper *> terms;
    unsigned temporaries = 0;

    void append(Upper &u) {
        if (u.product.empty()) {
            if (u.target == kAcc || std::find(u.shadow_reads.begin(), u.shadow_reads.end(), kAcc) != u.shadow_reads.end()) terms.clear();
            return;
        }
        if (!u.accumulate) terms.clear();
        if (u.target == kAcc) {
            terms.push_back(&u);
            return;
        }
        if (terms.empty()) return;

        // The first MADDA may read an accumulator produced outside this
        // straight-line region. Limit live temporaries for long reductions.
        const bool initial = terms.front()->accumulate;
        const unsigned count = static_cast<unsigned>(terms.size()) + 1;
        if (count + initial >= 3 && count + initial <= 10) {
            temporaries = std::max(temporaries, count);
            std::string args = initial ? ", (v4f)nacc" : "";
            for (unsigned i = 0; i < count; ++i) {
                Upper &term = i < terms.size() ? *terms[i] : u;
                term.pre = std::format("product{} = {}; ", i, term.product);
                args += std::format(", product{}", i);
                if (term.target == kAcc) {
                    term.post.clear();
                    term.target = -1;
                }
            }
            u.pre += std::format("const v4u uv = sum_products(nacc{}); vstore(r.acc, nacc); ", args);
        }
        terms.clear();
    }
};

std::string generate(const Program &p, std::string &name, bool vu0 = false, std::vector<std::uint32_t> pcs = {}) {
    const std::uint32_t mask = vu0 ? 4095u : kMask;
    bool image_flags = false;
    if (vu0)
        for (std::uint32_t pc = 0; pc <= mask; pc += 8) {
            const auto lo = word(p.code, pc), hi = word(p.code, pc + 4);
            if (hi & 0x80000000u) continue;
            switch (lo >> 25) {
            case 0x14:
            case 0x15:
            case 0x16:
            case 0x17:
            case 0x18:
            case 0x1A:
            case 0x1B: image_flags = true; break;
            default: break;
            }
        }
    const bool leaf = vu0 && !pcs.empty();
    std::set<unsigned> returns;
    if (pcs.empty()) pcs = ps2::vu::reachable(p.code.data(), mask, p.entry);
    std::set<std::uint32_t> in(pcs.begin(), pcs.end());
    std::map<std::uint32_t, Lower> lowers;
    bool any_status = false, any_flags = false, any_clip = false, any_q = false;
    for (std::uint32_t pc : pcs) {
        const std::uint32_t lo = word(p.code, pc), hi = word(p.code, pc + 4);
        Lower l;
        if (!(hi & 0x80000000u)) l = lower(lo, pc);
        for (const std::uint32_t latency : {7u, 13u})
            replace_all(l.code, std::format("fl.end_q(r, qb, {}u)", latency),
                        std::format("fl.end_q(r, qb, {}u)", ps2::vu::q_delay(p.code.data(), mask, pc, latency)));
        any_status = any_status || l.reads_status;
        any_flags = any_flags || l.reads_flags;
        any_clip = any_clip || l.reads_clip;
        any_q = any_q || l.code.find("fl.end_q(") != std::string::npos;
        lowers[pc] = l;
        // A verified VU0 caller stays compiled across a local JR. Keep
        // all return addresses in the data flow and branch-delay analyses.
        if (vu0 && !leaf && l.branch && (lo >> 25) == 0x21) returns.insert(pc + 16);
    }
    std::map<std::uint32_t, bool> live_in;
    const auto successors = [&](std::uint32_t pc) {
        std::vector<std::int64_t> s{static_cast<std::int64_t>((pc + 8u) & mask)};
        const std::uint32_t prev = (pc - 8u) & mask;
        if (in.count(prev)) {
            const Lower &pl = lowers[prev];
            const std::uint32_t phi = word(p.code, prev + 4);
            if (pl.branch) s.push_back(pl.target);
            if (pl.jump) s.insert(s.end(), returns.begin(), returns.end());
            if ((pl.jump && returns.empty()) || (phi & 0x40000000u)) s.push_back(-1);
        }
        return s;
    };
    for (std::uint32_t pc : pcs) live_in[pc] = false;
    for (bool changed = true; changed;) {
        changed = false;
        for (auto it = pcs.rbegin(); it != pcs.rend(); ++it) {
            const std::uint32_t pc = *it;
            bool out = false;
            for (std::int64_t s : successors(pc))
                out = out || s < 0 || !in.count(static_cast<std::uint32_t>(s)) || live_in[static_cast<std::uint32_t>(s)];
            const std::uint32_t hi = word(p.code, pc + 4);
            const bool kills = upper_sets_flags(hi) && !ps2::vu::may_read_previous_flags(lowers, pc, mask);
            const bool v = lowers[pc].reads_flags || (!kills && out);
            if (v != live_in[pc]) {
                live_in[pc] = v;
                changed = true;
            }
        }
    }
    std::map<std::uint32_t, int> def;
    std::map<std::uint32_t, std::vector<std::uint32_t>> preds;
    std::set<std::uint32_t> targets = returns;
    for (std::uint32_t pc : pcs) {
        const std::uint32_t lo = word(p.code, pc), hi = word(p.code, pc + 4);
        def[pc] = (hi & 0x80000000u) || ps2::vu::branch_delay_exempt(lo) ? -1 : vi_written(lowers[pc].code);
        if (lowers[pc].branch) targets.insert(lowers[pc].target & mask);
        for (std::int64_t s : successors(pc))
            if (s >= 0 && in.count(static_cast<std::uint32_t>(s))) preds[static_cast<std::uint32_t>(s)].push_back(pc);
    }
    std::map<std::uint32_t, int> delay;
    std::set<std::uint32_t> keep_bk, set_bi;
    for (std::uint32_t pc : pcs) {
        if (!lowers[pc].branch) continue;
        const std::uint32_t lo = word(p.code, pc), op = lo >> 25, it = (lo >> 16) & 15u, is = (lo >> 11) & 15u;
        std::uint32_t reads = 0;
        if (op == 0x28 || op == 0x29)
            reads = (1u << is) | (1u << it);
        else if (op >= 0x2C && op <= 0x2F)
            reads = 1u << is;
        reads &= ~1u;
        bool hit = false;
        for (std::uint32_t q : preds[pc]) hit = hit || (def[q] > 0 && ((reads >> def[q]) & 1u));
        if (!hit) continue;
        const bool dynamic = pc == (p.entry & mask) || targets.count(pc) || !in.count((pc - 8u) & mask);
        delay[pc] = dynamic ? 2 : 1;
        for (std::uint32_t q : preds[pc]) {
            if (def[q] > 0) keep_bk.insert(q);
            if (dynamic) set_bi.insert(q);
        }
    }
    std::set<int> shadowed;
    // Normalized shadows are local temporaries. The architectural register
    // writes remain visible at every exit, including interpreter fallbacks.
    // Propagate reads backwards over the same delay-slot edges as flag analysis.
    const auto bit = [](int reg) { return std::uint64_t{1} << reg; };
    std::map<std::uint32_t, std::uint64_t> needed, defined, used_after;
    std::map<std::uint32_t, Upper> uppers;
    ProductChain products;
    for (std::uint32_t pc : pcs) {
        const auto hi = word(p.code, pc + 4);
        const auto next = successors(pc);
        bool out_live = false;
        for (std::int64_t s : next)
            out_live = out_live || s < 0 || !in.count(static_cast<std::uint32_t>(s)) || live_in[static_cast<std::uint32_t>(s)];
        auto &u = uppers[pc] = upper(hi, vu0 ? image_flags : (any_status || (any_flags && out_live)));
        for (int reg : u.shadow_reads) {
            shadowed.insert(reg);
            needed[pc] |= bit(reg);
        }
        // A lower write refreshes the entire shadow from architectural state.
        // Masked arithmetic instead merges with the previous shadow.
        if (lowers[pc].supported && lowers[pc].writes >= 0) defined[pc] |= bit(lowers[pc].writes);
        if (u.target >= 0 && (!u.normalized || u.mask == 0xF)) defined[pc] |= bit(u.target);

        // A branch target can enter midway through a chain. Keep both the
        // control transfer and its delay slot outside the folded region.
        if (pc == (p.entry & mask) || targets.count(pc) || !in.count((pc - 8u) & mask)) products.terms.clear();
        const auto &l = lowers[pc];
        if (!l.supported || l.branch || l.jump || l.kick || (hi & 0x40000000u) || next.size() != 1)
            products.terms.clear();
        else
            products.append(u);
    }
    auto work = pcs;
    while (!work.empty()) {
        const auto pc = work.back();
        work.pop_back();
        for (auto prev : preds[pc]) {
            used_after[prev] |= needed[pc];
            const auto extra = needed[pc] & ~defined[prev] & ~needed[prev];
            if (extra) {
                needed[prev] |= extra;
                work.push_back(prev);
            }
        }
    }
    const bool track_mac = vu0 ? image_flags : (any_flags || any_status);
    const bool need_flag_start = track_mac || any_clip;
    const bool need_clock = need_flag_start || any_q || !returns.empty();
    name = std::format("vu{}_{:016X}", vu0 ? 0 : 1, p.key);
    std::string o = std::format(
        "void {}(Vu0Regs &r, std::uint8_t *mem) {{\n    if (!mem) return; // compilation warm-up, before any guest state access\n    "
        "FlagPipe fl;\n{}    bool pend = false, pendj = false, ending = false;\n    std::uint32_t jpc = 0;\n    (void)fl;\n    (void)pend;\n    "
        "(void)pendj;\n    (void)ending;\n    (void)jpc;\n",
        name, need_flag_start ? "    fl.start(r);\n" : "");
    if (!delay.empty())
        o += "    std::uint16_t bk = 0, next_bk = 0;\n    unsigned bi = 0;\n    (void)bk;\n    (void)next_bk;\n    (void)bi;\n";
    for (int reg : shadowed) {
        if (needed[p.entry & mask] & bit(reg))
            o += std::format("    v4u {} = vfix(vload({}));\n", shadow(reg), raw(reg));
        else
            o += std::format("    v4u {};\n", shadow(reg));
    }
    for (unsigned i = 0; i < products.temporaries; ++i) o += std::format("    v4f product{};\n", i);
    o += std::format("    goto {};\n", label(p.entry & mask));
    for (std::uint32_t pc : pcs) {
        const std::uint32_t lo = word(p.code, pc), hi = word(p.code, pc + 4);
        const auto &u = uppers[pc];
        const Lower &l = lowers[pc];
        std::string body;
        if (keep_bk.count(pc)) body += std::format("next_bk = r.vi[{}]; ", def[pc]);
        body += u.pre;
        std::string lcode = l.code;
        if (const auto d = delay.find(pc); d != delay.end()) {
            for (int reg = 1; reg < 16; ++reg) {
                if (d->second == 2)
                    replace_all(lcode, std::format("r.vi[{}]", reg), std::format("(bi == {} ? bk : r.vi[{}])", reg, reg));
                else if (reg == def[(pc - 8u) & mask])
                    replace_all(lcode, std::format("r.vi[{}]", reg), "bk");
            }
        }
        if (hi & 0x80000000u)
            body += std::format("r.i = {}u; ", lo);
        else if (!l.supported)
            body += std::format("vu::interpret({}, {}u); return; ", vu0 ? 0 : 1, pc);
        else
            body += lcode;
        if (keep_bk.count(pc)) body += "bk = next_bk; ";
        if (set_bi.count(pc)) body += std::format("bi = {}u; ", std::max(def[pc], 0));
        body += u.post;
        o += std::format("{}: {{ ", label(pc));
        if (!any_clip) {
            replace_all(body, "fl.set_clip(uclip, fl.t); ", "");
            replace_all(body, "fl.set_clip(r.clip, fl.t - 4u); ", "");
        }
        if (need_clock) {
            if (!returns.empty()) o += "if (fl.t == FlagPipe::kInitialTime + vu::kIssueLimit) goto budget; ";
            o += "++fl.t; ";
        }
        if (any_q && ps2::vu::reads_q(hi)) {
            const ps2::vu::QRead kind = ps2::vu::q_read_kind(p.code.data(), mask, pc);
            if (kind == ps2::vu::kQNew)
                o += "fl.flush_q(r); ";
            else if (kind == ps2::vu::kQDynamic)
                o += "fl.sync_q(r); ";
        }
        o += body;
        const int lower_write = (hi & 0x80000000u) || !l.supported ? -1 : l.writes;
        if (lower_write >= 0 && (used_after[pc] & bit(lower_write)))
            o += std::format("{} = vfix(vload({})); ", shadow(lower_write), raw(lower_write));
        if (u.target >= 0 && u.target != lower_write && (used_after[pc] & bit(u.target))) {
            if (!u.normalized)
                o += std::format("{} = vfix(vload({})); ", shadow(u.target), raw(u.target));
            else if (u.mask == 0xF)
                o += std::format("{} = uv; ", shadow(u.target));
            else
                o += std::format("{0} = vsel({0}, uv, {1}); ", shadow(u.target), lane_mask(u.mask));
        }
        if (hi & 0x40000000u) o += "ending = true; ";
        o += "}\n";
        const std::uint32_t prev = (pc - 8u) & mask;
        if (in.count(prev)) {
            const Lower &pl = lowers[prev];
            const std::uint32_t phi = word(p.code, prev + 4);
            if (phi & 0x40000000u) {
                const std::string after = std::format("{}u", (pc + 8u) & mask);
                const std::string tpc = pl.branch ? std::format("pend ? {}u : {}", pl.target & mask, after)
                                        : pl.jump ? "pendj ? jpc : " + after
                                                  : after;
                o += std::format("    if (ending) {{ r.tpc = {}; return; }}\n", tpc);
            }
            if (pl.branch) o += std::format("    if (pend) {{ pend = false; goto {}; }}\n", label(pl.target));
            if (pl.jump) o += "    if (pendj) { pendj = false; goto dispatch; }\n";
        }
        const std::uint32_t next = (pc + 8u) & mask;
        if (!in.count(next)) o += std::format("    vu::interpret({}, {}u);\n    return;\n", vu0 ? 0 : 1, next);
    }
    if (!returns.empty()) {
        // Commit localized VI registers before reporting budget exhaustion.
        o += "budget:\n    vu::resume_vu0(" + std::to_string(p.entry) + "u, vu::kIssueLimit); return;\n";
        o += "dispatch:\n    switch (jpc) {\n";
        for (auto target : returns) o += std::format("    case {}u: goto {};\n", target, label(target));
        o += "    default: vu::resume_vu0(jpc, fl.t - FlagPipe::kInitialTime); return;\n    }\n}\n\n";
    } else if (leaf)
        o += std::format("dispatch:\n    vu::resume_vu0(jpc, {}u);\n    return;\n}}\n\n", pcs.size());
    else
        o += std::format("dispatch:\n    vu::interpret({}, jpc);\n    return;\n}}\n\n", vu0 ? 0 : 1);
    if (any_q) {
        replace_all(o, "vu::interpret(", "fl.flush_q(r); vu::interpret(");
        replace_all(o, "r.tpc = ", "fl.flush_q(r); r.tpc = ");
    }
    if (vu0) replace_all(o, "qword(mem, ", "qword<256>(mem, ");
    return local_vi(o);
}

// Accept one IBGTZ loop only when its trip count is fixed by the program.
// The counter is initialized before the loop and decremented exactly once,
// outside the VI delay window. Include the branch delay slot in the proof.
bool counted_loop(const Program &p, unsigned pc, unsigned target, unsigned counter) {
    if (!counter || target <= p.entry || target >= pc || pc + 8 >= 4096) return false;
    bool initialized = false, decremented = false;
    for (unsigned at = p.entry; at <= pc + 8; at += 8) {
        if (word(p.code, at + 4) & 0x80000000u) continue;
        const unsigned lo = word(p.code, at);
        if (vi_written(lower(lo, at).code) != static_cast<int>(counter)) continue;
        const unsigned imm = ((lo >> 10) & 0x7800u) | (lo & 0x7FFu);
        const unsigned source = (lo >> 11) & 15u;
        if (at < target) {
            // Even a full 512-instruction image stays below the interpreter limit.
            initialized = (lo >> 25) == 0x08 && source == 0 && imm && imm <= 1024;
        } else {
            if (decremented || at + 8 >= pc || (lo >> 25) != 0x09 || source != counter || imm != 1) return false;
            decremented = true;
        }
    }
    return initialized && decremented;
}

// A forward comparison can return a constant through an E pair. Check both
// instructions independently of the fall-through path, including the slot.
bool constant_exit(const Program &p, unsigned pc) {
    if (pc > 4096 - 16) return false;
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned lo = word(p.code, pc + 8 * i);
        if (word(p.code, pc + 8 * i + 4) != (i ? 0x2FFu : 0x400002FFu)) return false;
        if (lo != 0x8000033Cu && ((lo >> 25) != 8 || ((lo >> 11) & 15u))) return false;
    }
    return true;
}

bool vu0_upper_supported(unsigned hi, bool q = false) {
    const unsigned f = hi & 63u;
    if (!q && ps2::vu::reads_q(hi)) return false;
    if (f < 0x3C) {
        if (f > 0x2F) return false;
    } else {
        const unsigned op = ((hi >> 6) & 31u) * 4u + (f & 3u);
        if (op > 0x2F || op == 0x2B) return false;
        if (op == 0x2F && (hi & 0x7FFu) != 0x2FFu) return false;
    }
    return true;
}

// Straight-line, counted-loop and constant-exit programs need no issue counter.
bool vu0_bounded(const Program &p) {
    if (p.entry >= 4096 || (p.entry & 7u)) return false;
    bool ending = false;
    unsigned delay_slot = 0, first_exit = 4096;
    for (std::uint32_t pc = p.entry; pc < 4096; pc += 8) {
        const auto lo = word(p.code, pc), hi = word(p.code, pc + 4);
        if (!vu0_upper_supported(hi)) return false;
        if (!(hi & 0x80000000u)) {
            const unsigned major = lo >> 25, lf = lo & 63u;
            const unsigned op = ((lo >> 6) & 31u) * 4u + (lf & 3u);
            const bool integer = major == 0x40 && lf < 0x3C && (lf == 0x30 || lf == 0x31 || lf == 0x32 || lf == 0x34 || lf == 0x35);
            const bool move = major == 0x40 && lf >= 0x3C && (op == 0x30 || op == 0x31);
            const bool memory = major == 0 || (major == 0x40 && lf >= 0x3C && (op == 0x34 || op == 0x35));
            if (!(integer || move || memory || major == 0x08 || major == 0x09 || major == 0x1C || major == 0x1A || major == 0x28 ||
                  major == 0x2D))
                return false;
            const auto l = lower(lo, pc);
            if (!l.supported || l.jump) return false;
            if (l.branch) {
                if (ending || (delay_slot && pc <= delay_slot)) return false;
                if (major == 0x28) {
                    if ((delay_slot && first_exit == 4096) || l.target <= pc + 8 || !constant_exit(p, l.target)) return false;
                    first_exit = std::min(first_exit, l.target);
                } else if (delay_slot || !counted_loop(p, pc, l.target, (lo >> 11) & 15u)) {
                    return false;
                }
                delay_slot = pc + 8;
            }
        }
        if (delay_slot && pc <= delay_slot && (hi & 0x40000000u)) return false;
        // Leave tiny programs in the interpreter.
        if (ending) return pc < first_exit && pc - p.entry + 8 >= 16 * 8;
        ending = hi & 0x40000000u;
    }
    return false;
}

// Compile a straight-line caller and one leaf up to its return. A clean
// pipeline boundary lets the ordinary interpreter resume at the link address.
std::vector<unsigned> vu0_leaf(const Program &p) {
    if (p.entry >= 4096 || (p.entry & 7u)) return {};
    std::vector<unsigned> pcs;
    unsigned link = 0, start = 0;
    for (unsigned pc = p.entry; pc < 4096;) {
        const auto lo = word(p.code, pc), hi = word(p.code, pc + 4);
        const unsigned major = lo >> 25;
        if (hi & 0xC0000000u) return {};
        pcs.push_back(pc);
        if (major == 0x21 && !link) {
            link = (lo >> 16) & 15u;
            start = lower(lo, pc).target;
            if (!link || start >= p.entry || pc + 16 >= 4096 || hi != 0x2FFu || word(p.code, pc + 8) != 0x8000033Cu ||
                word(p.code, pc + 12) != 0x2FFu)
                return {};
            pcs.push_back(pc + 8);
            pc = start;
            continue;
        }
        if (link && pc + 8 >= p.entry) return {};
        if (link && major == 0x24) {
            if (((lo >> 11) & 15u) != link || pc < start + 24 || pcs.size() < 16 || hi != 0x2FFu || word(p.code, pc + 8) != 0x8000033Cu ||
                word(p.code, pc + 12) != 0x2FFu)
                return {};
            // No outstanding delayed flags, VI write or pending Q at return.
            for (unsigned j = 1; j <= 3; ++j)
                if (word(p.code, pc + 4 - j * 8) != 0x2FFu) return {};
            pcs.push_back(pc + 8);
            std::sort(pcs.begin(), pcs.end());
            return pcs;
        }
        const unsigned op = ((lo >> 6) & 31u) * 4u + (lo & 3u);
        const bool integer = major == 0x40 && ((lo & 63u) == 0x34 || (lo & 63u) == 0x35);
        const bool move = major == 0x40 && (lo & 63u) >= 0x3Cu && op == 0x30;
        if (!(move || integer || major == 0 || major == 8 || major == 0x1C)) return {};
        if (link && vi_written(lower(lo, pc).code) == static_cast<int>(link)) return {};
        if (!vu0_upper_supported(hi)) return {};
        pc += 8;
    }
    return {};
}

// A complete forward path can keep a division in the ordinary Q pipeline.
// Require a single producer before the first branch and a common clean exit.
// A loop or a hand-off with a pending value would invalidate that proof.
bool vu0_division(const Program &p) {
    if (p.entry >= 4096 || (p.entry & 7u)) return false;
    bool divided = false;
    unsigned exit = 4096, delay = 0;
    for (unsigned pc = p.entry; pc < 4088; pc += 8) {
        const auto lo = word(p.code, pc), hi = word(p.code, pc + 4);
        if (!vu0_upper_supported(hi, true)) return false;
        if (hi & 0x40000000u) return divided && pc == exit && pc - p.entry >= 14 * 8 && constant_exit(p, pc);
        if (hi & 0x80000000u) continue;
        const auto op = lo >> 25;
        const auto l = lower(lo, pc);
        if (!l.supported) return false;
        if (op == 0x40) {
            const auto f = lo & 63u;
            if (f == 0x30 || f == 0x31 || f == 0x32 || f == 0x34 || f == 0x35 || (lo & 0x7ffu) == 0x33cu) continue;
            if ((lo & 0x7ffu) != 0x3bcu || divided || exit != 4096) return false;
            divided = true;
        } else if (op == 0x28 || op == 0x29) {
            if ((delay && pc <= delay) || l.target <= pc + 8 || l.target >= 4088 || (exit != 4096 && exit != l.target)) return false;
            delay = pc + 8;
            exit = l.target;
        } else if (op != 0x12 && op != 0x16 && op != 8 && op != 9)
            return false;
    }
    return false;
}

// Subroutines live below the caller entry. Only BAL crosses into them,
// only JR crosses back, and a single preserved VI register links the two.
// Conditional loops retain the interpreter's instruction limit.
bool vu0_calls(const Program &p, const std::vector<std::uint32_t> &pcs) {
    if (p.entry >= 4096 || (p.entry & 7u) || pcs.size() < 16) return false;
    std::set<unsigned> targets{p.entry}, slots;
    unsigned link = 0, written = 0, returned = 0;
    for (auto pc : pcs) {
        const auto lo = word(p.code, pc), hi = word(p.code, pc + 4);
        if (hi & 0x80000000u || !vu0_upper_supported(hi)) return false;
        const auto l = lower(lo, pc);
        if (!l.supported) return false;
        const auto op = lo >> 25;
        const bool callee = pc < p.entry;
        const bool end = hi & 0x40000000u;
        if (end && (callee || l.branch || l.jump)) return false;
        if (l.branch || l.jump || end) {
            if (pc + 8 >= 4096 || slots.contains(pc)) return false;
            slots.insert(pc + 8);
        }
        if (op == 0x21) {
            const auto reg = (lo >> 16) & 15u;
            if (callee || !reg || (link && link != reg) || l.target >= p.entry || pc + 16 >= 4096) return false;
            link = reg;
            targets.insert(pc + 16);
        } else if (op == 0x24) {
            if (!callee || word(p.code, pc + 8) != 0x8000033Cu || word(p.code, pc + 12) != 0x2FFu) return false;
            returned |= 1u << ((lo >> 11) & 15u);
        } else {
            if (op != 0x28 && op != 0x29 && op != 0 && op != 8 && op != 0x1A && op != 0x1C &&
                !(op == 0x40 && ((lo & 0x7FFu) == 0x33Cu || (lo & 63u) < 0x3Cu)))
                return false;
            if (const int reg = vi_written(l.code); reg > 0) written |= 1u << reg;
        }
        if (l.branch) {
            if (l.target >= 4096 || (op != 0x21 && (l.target < p.entry) != callee)) return false;
            targets.insert(l.target);
        }
        // No fallthrough from the subroutines to the caller, or past the image.
        if (pc + 8 == p.entry || pc + 8 == 4096) {
            if (!slots.contains(pc)) return false;
            if ((word(p.code, pc - 8) >> 25) != 0x24 && !(word(p.code, pc - 4) & 0x40000000u)) return false;
        }
    }
    if (!link || returned != (1u << link) || (written & returned)) return false;
    for (auto target : targets)
        if (slots.contains(target)) return false;
    return true;
}

// Both recorders save whole code images. Validate before walking the code,
// and choose a single file per entry when a directory contains case variants.
std::vector<Program> read_programs(const fs::path &input, bool vu0) {
    const unsigned size = vu0 ? 4096u : kMask + 1;
    std::set<fs::path> inputs;
    for (const auto &e : fs::directory_iterator(input))
        if (e.path().extension() == ".bin") inputs.insert(e.path());
    std::vector<Program> programs;
    std::set<std::uint64_t> keys;
    for (const auto &path : inputs) {
        unsigned long long key = 0;
        unsigned entry = 0;
        if (std::sscanf(path.stem().string().c_str(), "%llx_%x", &key, &entry) != 2 || entry >= size || (entry & 7u)) continue;
        Program p{key, entry, std::vector<std::uint8_t>(size)};
        std::ifstream f(path, std::ios::binary);
        f.read(reinterpret_cast<char *>(p.code.data()), size);
        if (f.gcount() != size || f.peek() != std::char_traits<char>::eof()) continue;
        const auto pcs = ps2::vu::reachable(p.code.data(), size - 1, entry);
        if (ps2::vu::program_key(p.code.data(), pcs, entry) != key) {
            std::fprintf(stderr, "%s: key mismatch, skipped\n", path.filename().c_str());
            continue;
        }
        if (vu0 && !vu0_bounded(p) && !vu0_division(p) && !vu0_calls(p, pcs)) {
            p.leaf = vu0_leaf(p);
            if (p.leaf.empty()) continue;
        }
        if (keys.insert(key).second) programs.push_back(std::move(p));
    }
    return programs;
}

void generate_vu0(const fs::path &input, const fs::path &output) {
    auto programs = read_programs(input, true);
    std::sort(programs.begin(), programs.end(), [](const Program &a, const Program &b) { return a.key < b.key; });
    std::string text =
        "#include \"ps2/vu_ops.hpp\"\n#include \"ps2/warmup.hpp\"\nnamespace gen {\nusing namespace ps2;using namespace ps2::vuops;\n";
    std::vector<std::string> names;
    for (std::size_t i = 0; i < programs.size(); ++i) {
        std::string name;
        text += generate(programs[i], name, true, std::move(programs[i].leaf));
        names.push_back(name);
        text += std::format("alignas(16) const std::uint8_t vu0_image_{}[4096] = {{", i);
        for (auto byte : programs[i].code) text += std::format("{},", byte);
        text += "};\n";
    }
    text += "}\nnamespace ps2::vu {\nProgramFn match_generated_vu0(const std::uint8_t *code,std::uint32_t address){\n";
    for (std::size_t i = 0; i < programs.size(); ++i)
        text +=
            std::format("if(address=={}u && vu0_code_matches(code,gen::vu0_image_{}))return gen::{};\n", programs[i].entry, i, names[i]);
    text += "return nullptr;\n}\n}\nnamespace gen {\nvoid warm_vu0(unsigned count){ps2::Vu0Regs r{};\n";
    for (const auto &name : names) text += std::format("for(unsigned i=0;i<count;++i){}(r,nullptr);\n", name);
    text += "}\n}\nvoid register_generated_vu0(){ps2::register_batched_warmup(gen::warm_vu0); }\n";
    std::ofstream(output / "vu0_table.cpp") << text;
    std::printf("%zu bounded VU0 programs\n", programs.size());
}

// A full inline VIF upload may contain entry points the recorded route never
// reached. First mark instructions accounted for by known programs. Accept
// the remaining ranges only when every one is self-contained. The runtime
// still matches the actual instruction bytes before calling generated code.
void accept_upload(const std::vector<std::uint8_t> &code, unsigned length, std::vector<Program> &programs, std::set<std::uint64_t> &keys) {
    std::array<bool, (kMask + 1) / 8> covered{};
    for (const Program &p : programs) {
        if (p.entry >= length) continue;
        const auto pcs = ps2::vu::reachable(code.data(), kMask, p.entry);
        if (pcs.back() < length && ps2::vu::program_key(code.data(), pcs, p.entry) == p.key)
            for (const auto pc : pcs) covered[pc / 8] = true;
    }

    std::vector<std::pair<std::uint64_t, unsigned>> found;
    for (unsigned entry = 0; entry < length; entry += 8) {
        if (covered[entry / 8]) continue;
        const auto pcs = ps2::vu::reachable(code.data(), kMask, entry);
        if (pcs.front() != entry || pcs.back() >= length || pcs.back() - entry + 8 != pcs.size() * 8) return;
        bool ends = false;
        for (const auto pc : pcs) {
            if (covered[pc / 8]) return;
            if (pc < pcs.back() && (word(code, pc + 4) & 0x40000000u)) ends = true;
        }
        if (!ends) return;
        found.emplace_back(ps2::vu::program_key(code.data(), pcs, entry), entry);
        entry = pcs.back();
    }
    for (const auto &[key, entry] : found)
        if (keys.insert(key).second) programs.push_back({key, entry, code});
}

// Recognize aligned NOP/MPG packets starting at micro address zero, followed
// by consecutive 256-pair packets and a final short packet. Ignore fragments,
// gaps, interrupted transfers and writes that would wrap micro memory.
bool add_uploads(const fs::path &file, std::vector<Program> &programs, std::set<std::uint64_t> &keys) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return false;
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(input), {}};
    if (input.bad()) return false;
    const auto packet = [&](std::size_t at, unsigned address) {
        return at + 8 <= data.size() && data[at + 7] == 0x4a && load32(data.data() + at) == 0 &&
               (load32(data.data() + at + 4) & 0xffffu) == address;
    };
    for (std::size_t start = 0; start + 8 <= data.size(); start += 8) {
        if (!packet(start, 0) || data[start + 6]) continue;
        std::vector<std::uint8_t> code(kMask + 1);
        unsigned bytes = 0;
        for (std::size_t pos = start; packet(pos, bytes / 8);) {
            const unsigned count = data[pos + 6];
            const unsigned size = (count ? count : 256u) * 8;
            pos += 8;
            if (pos + size > data.size() || bytes + size > code.size()) break;
            std::memcpy(code.data() + bytes, data.data() + pos, size);
            bytes += size;
            pos += size;
            if (count) {
                accept_upload(code, bytes, programs, keys);
                break;
            }
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    const char *vu0 = nullptr, *uploads = nullptr;
    auto usage = [] {
        std::fprintf(stderr,
                     "usage: vurecomp <VU1 programs dir> <out dir> [--vu0-straightline <VU0 programs dir>] [--vu1-uploads <executable>]\n");
        return 1;
    };
    if (argc < 3 || argc % 2 == 0) return usage();
    for (int i = 3; i < argc; i += 2) {
        if (!vu0 && std::strcmp(argv[i], "--vu0-straightline") == 0)
            vu0 = argv[i + 1];
        else if (!uploads && std::strcmp(argv[i], "--vu1-uploads") == 0)
            uploads = argv[i + 1];
        else
            return usage();
    }
    const fs::path in_dir = argv[1], out_dir = argv[2];
    auto programs = read_programs(in_dir, false);
    std::set<std::uint64_t> keys;
    for (const Program &p : programs) keys.insert(p.key);
    const std::size_t recorded = programs.size();
    // With complete upload images and a recording of register jumps we no
    // longer need to guess jump addresses from arbitrary integer constants.
    if (uploads && !add_uploads(uploads, programs, keys)) {
        std::fprintf(stderr, "cannot read VU1 uploads from %s\n", uploads);
        return 1;
    }
    for (std::size_t i = 0; !uploads && i < recorded; ++i) {
        std::set<std::uint32_t> targets;
        for (std::uint32_t pc : ps2::vu::reachable(programs[i].code.data(), kMask, programs[i].entry)) {
            const std::uint32_t lo = word(programs[i].code, pc), hi = word(programs[i].code, pc + 4);
            if (hi & 0x80000000u) continue;
            const std::uint32_t op = lo >> 25;
            if (op == 0x21 || op == 0x25) targets.insert((pc + 16u) & kMask);
            if (op == 0x08 && ((lo >> 11) & 15u) == 0) targets.insert(((((lo >> 10) & 0x7800u) | (lo & 0x7FFu)) * 8u) & kMask);
        }
        for (std::uint32_t target : targets) {
            const std::uint64_t key =
                ps2::vu::program_key(programs[i].code.data(), ps2::vu::reachable(programs[i].code.data(), kMask, target), target);
            if (keys.insert(key).second) programs.push_back(Program{key, target, programs[i].code});
        }
    }
    std::sort(programs.begin(), programs.end(), [](const Program &a, const Program &b) { return a.key < b.key; });
    fs::create_directories(out_dir);
    for (const auto &e : fs::directory_iterator(out_dir))
        if (e.path().filename().string().rfind("vu1_", 0) == 0) fs::remove(e.path());
    const std::size_t per_file = 16;
    std::vector<std::string> names;
    for (std::size_t first = 0; first < programs.size(); first += per_file) {
        std::string text = "#include \"ps2/vu_ops.hpp\"\n\nnamespace gen {\n\nusing namespace ps2;\nusing namespace ps2::vuops;\n\n";
        for (std::size_t i = first; i < std::min(programs.size(), first + per_file); ++i) {
            std::string name;
            text += generate(programs[i], name);
            names.push_back(name);
        }
        text += "}\n";
        std::ofstream(out_dir / std::format("vu1_{:03}.cpp", first / per_file)) << text;
    }
    std::string table = "#include \"ps2/vu_ops.hpp\"\n#include \"ps2/warmup.hpp\"\n\nnamespace gen {\n";
    for (const auto &n : names) table += std::format("void {}(ps2::Vu0Regs &r, std::uint8_t *mem);\n", n);
    table += "\nconst ps2::vu::Program kVuPrograms[] = {\n";
    for (std::size_t i = 0; i < programs.size(); ++i) table += std::format("    {{0x{:016X}ull, {}}},\n", programs[i].key, names[i]);
    if (programs.empty()) table += "    {0, nullptr},\n";
    table += "};\n\nvoid warm_vu(unsigned count) {\n    ps2::Vu0Regs registers{};\n"
             "    for (const auto &program : kVuPrograms)\n"
             "        if (const auto fn = program.function)\n"
             "            for (unsigned i = 0; i < count; ++i) fn(registers, nullptr);\n}\n\n}\n\n";
    if (vu0) {
        generate_vu0(vu0, out_dir);
        table += "void register_generated_vu0();\n";
    } else {
        fs::remove(out_dir / "vu0_table.cpp");
    }
    table += "void register_generated_vu() { ";
    if (vu0) table += "register_generated_vu0(); ";
    table +=
        std::format("ps2::vu::register_programs(gen::kVuPrograms, {}u); ps2::register_batched_warmup(gen::warm_vu); }}\n", programs.size());
    std::ofstream(out_dir / "vu1_table.cpp") << table;
    std::printf("%zu VU1 programs, %zu from %s\n", programs.size(), programs.size() - recorded,
                uploads ? "inline uploads" : "jump targets");
    return 0;
}
