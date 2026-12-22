#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include "binary_file.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace ps2 {

namespace {

// Index guest address ranges independently of the translator's choice of
// function boundaries. Each bucket starts at its first possible owner.
class UnitIndex {
  public:
    void reset(const UnitInfo *units, std::uint32_t count) {
        units_.clear();
        first_.clear();
        if (!count) return;
        units_.assign(units, units + count);
        std::sort(units_.begin(), units_.end(), [](const auto &a, const auto &b) { return a.base < b.base; });
        origin_ = units_.front().base;
        const auto &last = units_.back();
        const auto extent = last.base - origin_ + last.size - 1;
        // Round the mean span up to a power of two. Even a sparse image
        // needs at most one index entry per unit, regardless of alignment.
        shift_ = std::min(31u, static_cast<unsigned>(std::bit_width(extent / count)));
        first_.resize((extent >> shift_) + 1);
        std::uint32_t owner = 0;
        for (std::uint32_t i = 0; i < first_.size(); ++i) {
            const auto start = origin_ + (i << shift_);
            while (owner + 1 < count && start >= units_[owner].base && start - units_[owner].base >= units_[owner].size) ++owner;
            first_[i] = owner;
        }
    }

    const UnitInfo *find(std::uint32_t pc) const {
        const auto bucket = (pc - origin_) >> shift_;
        if (pc < origin_ || bucket >= first_.size()) return nullptr;
        for (auto i = first_[bucket]; i < units_.size() && units_[i].base <= pc; ++i)
            if (pc - units_[i].base < units_[i].size) return &units_[i];
        return nullptr;
    }

  private:
    std::vector<UnitInfo> units_;
    std::vector<std::uint32_t> first_;
    std::uint32_t origin_ = 0;
    unsigned shift_ = 0;
};

UnitIndex g_units;
struct StaticCacheEntry {
    std::uint32_t pc = ~0u;
    UnitFn function = nullptr;
    std::uint16_t entry = 0;
};
struct StaticCacheSet {
    StaticCacheEntry ways[2];
};
constexpr std::uint32_t kStaticCacheMask = 4095u;
StaticCacheSet g_static_cache[kStaticCacheMask + 1];
struct ModuleCacheEntry {
    std::uint32_t pc = ~0u;
    UnitFn function = nullptr;
    std::uint32_t base = 0;
    const ModuleInfo *module = nullptr;
    std::uint16_t entry = 0;
    std::uint16_t spot = 0;
};
constexpr std::uint32_t kModuleCacheMask = 1023u;
ModuleCacheEntry g_module_cache[kModuleCacheMask + 1];
std::vector<UnitIndex> g_module_indices;
std::set<std::uint32_t> g_misses;
std::set<std::string> g_module_misses;

constexpr std::uint32_t kModuleMagic = 0x32524E53u;

struct Instance {
    std::uint32_t base;
    const ModuleInfo *module;
    mutable std::uint32_t spot = 0;
};

const ModuleInfo *g_modules = nullptr;
std::uint32_t g_module_count = 0;
std::uint32_t g_module_span = 0;
std::vector<Instance> g_instances;

inline std::uint32_t read_code32(std::uint32_t a) {
    if (a <= kRamSize - 4) [[likely]]
        return load<std::uint32_t>(g_ram + a);
    return ld32(a);
}

bool loaded_at(const ModuleInfo &m, std::uint32_t base) {
    if (m.fixed_base) {
        if (base != m.fixed_base) return false;
    } else if (read_code32(base + 0x2Cu) != m.size) {
        return false;
    }
    for (std::uint32_t k = 0; k < m.check_count; ++k)
        if (read_code32(base + m.checks[2 * k]) != m.checks[2 * k + 1]) return false;
    return true;
}

// The word a call checks turns with each call, so every translated code word
// is proven again within check_count calls: one word per call keeps calls
// cheap while even a one word change of the image is caught in time.
template <typename Cursor> bool in_place(std::uint32_t base, const ModuleInfo &m, Cursor &cursor) {
#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
    constexpr bool full = false;
#else
    static const bool full = std::getenv("PS2_WINDOW_FULL") != nullptr;
#endif
    if (full) return loaded_at(m, base);
    if (!m.fixed_base && (read_code32(base) != kModuleMagic || read_code32(base + 0x2Cu) != m.size)) return false;
    if (!m.check_count) return true;
    std::uint32_t c = cursor;
    if (c >= m.check_count) c = 0;
    cursor = static_cast<Cursor>(c + 1 < m.check_count ? c + 1 : 0);
    return read_code32(base + m.checks[2 * c]) == m.checks[2 * c + 1];
}

Instance make_instance(std::uint32_t base, const ModuleInfo *m) { return {base, m, 0}; }

const Instance *instance_for(std::uint32_t pc) {
    for (std::size_t k = 0; k < g_instances.size(); ++k) {
        const Instance &i = g_instances[k];
        if (pc - i.base >= i.module->size) continue;
        if (in_place(i.base, *i.module, i.spot)) return &i;
        g_instances.erase(g_instances.begin() + static_cast<std::ptrdiff_t>(k));
        break;
    }
    if (!g_module_count || pc >= kRamSize) return nullptr;
    // A code window rewritten by the game holds fixed base modules, each an
    // image of one content. The one whose check words are in place serves it.
    for (std::uint32_t k = 0; k < g_module_count; ++k) {
        const ModuleInfo &m = g_modules[k];
        if (m.fixed_base && pc - m.fixed_base < m.size && loaded_at(m, m.fixed_base)) {
            g_instances.push_back(make_instance(m.fixed_base, &m));
            return &g_instances.back();
        }
    }
    for (std::uint32_t at = pc & ~15u; pc - at < g_module_span; at -= 16) {
        if (read_code32(at) == kModuleMagic) {
            for (std::uint32_t k = 0; k < g_module_count; ++k)
                if (pc - at < g_modules[k].size && loaded_at(g_modules[k], at)) {
                    g_instances.push_back(make_instance(at, &g_modules[k]));
                    return &g_instances.back();
                }
            return nullptr;
        }
        if (at < 16) break;
    }
    return nullptr;
}

const UnitInfo *module_unit(const ModuleInfo &m, std::uint32_t offset) {
    if (g_modules && &m >= g_modules && static_cast<std::size_t>(&m - g_modules) < g_module_indices.size())
        return g_module_indices[static_cast<std::size_t>(&m - g_modules)].find(offset);
    for (std::uint32_t k = 0; k < m.count; ++k)
        if (offset - m.units[k].base < m.units[k].size) return &m.units[k];
    return nullptr;
}

struct Target {
    UnitFn function = nullptr;
    std::uint16_t entry = 0;
    bool has_module = false;
    std::uint32_t base = 0;
};

inline std::uint16_t lookup_entry(const UnitInfo &unit, std::uint32_t word_offset) {
    if (!unit.entries) return 0;
    if (unit.entry_count == 0) return unit.entries[word_offset];
    return find_entry(unit.entries, unit.entry_count, word_offset);
}

Target resolve(std::uint32_t pc) {
    StaticCacheSet &set = g_static_cache[(pc >> 2) & kStaticCacheMask];
    if (set.ways[0].pc == pc) return {set.ways[0].function, set.ways[0].entry};
    if (set.ways[1].pc == pc) {
        std::swap(set.ways[0], set.ways[1]);
        return {set.ways[0].function, set.ways[0].entry};
    }
    ModuleCacheEntry &mslot = g_module_cache[(pc >> 2) & kModuleCacheMask];
    if (mslot.pc == pc) {
        if (in_place(mslot.base, *mslot.module, mslot.spot)) return {mslot.function, mslot.entry, true, mslot.base};
        mslot.pc = ~0u;
    }
    if (const auto *unit = g_units.find(pc)) {
        const auto entry = lookup_entry(*unit, (pc - unit->base) >> 2);
        if (entry) {
            set.ways[1] = set.ways[0];
            set.ways[0] = {pc, unit->function, entry};
            return {unit->function, entry};
        }
    }
    if (const auto *instance = instance_for(pc)) {
        const auto offset = pc - instance->base;
        if (const auto *unit = module_unit(*instance->module, offset)) {
            const auto entry = lookup_entry(*unit, (offset - unit->base) >> 2);
            if (entry) {
                mslot = {pc, unit->function, instance->base, instance->module, entry, 0};
                return {unit->function, entry, true, instance->base};
            }
        }
    }
    return {};
}

void record_miss(std::uint32_t pc) {
    if (const Instance *m = instance_for(pc)) {
        char token[96];
        std::snprintf(token, sizeof token, "%s:%x", m->module->name, pc - m->base);
        if (!g_module_misses.insert(token).second || g_options.misses_path.empty()) return;
        if (auto out = file::open(g_options.misses_path, "a")) std::fprintf(out.get(), "%s\n", token);
        return;
    }
    if (!g_misses.insert(pc).second || g_options.misses_path.empty()) return;
    if (auto out = file::open(g_options.misses_path, "a")) std::fprintf(out.get(), "%x\n", pc);
}

} // namespace

std::uint16_t find_entry(const std::uint16_t *entries, std::uint16_t count, std::uint32_t word_offset) {
    if (!entries || count == 0 || word_offset > 0xFFFFu) return 0;
    const auto target = static_cast<std::uint16_t>(word_offset);
    const auto *end = entries + count;
    const auto *it = std::lower_bound(entries, end, target);
    return (it != end && *it == target) ? static_cast<std::uint16_t>((it - entries) + 1u) : 0u;
}

void register_units(const UnitInfo *units, std::uint32_t count) {
    g_units.reset(units, count);
    for (auto &slot : g_static_cache) slot = {};
    for (auto &slot : g_module_cache) slot = {};
}

void register_modules(const ModuleInfo *modules, std::uint32_t count) {
    g_modules = modules;
    g_module_count = count;
    g_instances.clear();
    for (auto &slot : g_module_cache) slot = {};
    g_module_indices.clear();
    g_module_indices.resize(count);
    g_module_span = 0;
    for (std::uint32_t k = 0; k < count; ++k) {
        g_module_span = std::max(g_module_span, modules[k].size);
        g_module_indices[k].reset(modules[k].units, modules[k].count);
    }
}

bool has_code(std::uint32_t pc) { return resolve(pc).entry != 0; }

void dispatch(Cpu &c, std::uint32_t, std::uint32_t depth) {
    const std::uint32_t pc = c.pc;
    if (pc & kUnwind) return;
    if (pc == kHandlerReturn || pc == kIdle) return;
    const auto target = resolve(pc);
    if (!target.entry) {
        record_miss(pc);
        char reason[64];
        std::snprintf(reason, sizeof reason, "missing code at 0x%08X (ra 0x%08X)", pc, c.r[31].w[0]);
        std::fprintf(stderr, "[ee] no translated code at 0x%08X (ra 0x%08X)\n", pc, c.r[31].w[0]);
        for (int i = 1; i < 32; i += 4)
            std::fprintf(stderr, "[ee]   r%-2d %08X %08X %08X %08X\n", i, c.r[i].w[0], c.r[i + 1].w[0], c.r[i + 2].w[0],
                         i + 3 < 32 ? c.r[i + 3].w[0] : 0u);
        halt(reason);
        c.pc = pc | kUnwind;
        return;
    }
    if (target.has_module) c.base = target.base;
    // Generated tail jumps can re-enter dispatch indefinitely. Require the
    // same stack guarantee here. Asyncify uses the outer trampoline instead.
#if defined(__clang__) && (!defined(__wasm__) || defined(__wasm_tail_call__))
    [[clang::musttail]]
#endif
    return target.function(c, target.entry, depth);
}

void call(Cpu &c, std::uint32_t target, std::uint32_t depth) {
    c.pc = target;
    if (depth >= kMaxDepth) return;
    dispatch(c, 0, depth);
}

void bad_entry(Cpu &c, std::uint32_t unit_base) {
    std::fprintf(stderr, "[ee] bad entry into unit 0x%08X for pc 0x%08X\n", unit_base, c.pc);
    halt("bad entry");
    c.pc |= kUnwind;
}

void stop(Cpu &c, std::uint32_t pc, const char *what) {
    std::fprintf(stderr, "[ee] stopped at 0x%08X: %s\n", pc, what);
    halt(what);
    c.pc = pc | kUnwind;
}

void probe(Cpu &c, std::uint32_t pc) {
    std::fprintf(stderr, "[probe] 0x%08X a0 %08X a1 %08X a2 %08X a3 %08X ra %08X v0 %08X\n", pc, c.r[4].w[0], c.r[5].w[0], c.r[6].w[0],
                 c.r[7].w[0], c.r[31].w[0], c.r[2].w[0]);
}

void breakpoint(Cpu &c, std::uint32_t pc) { std::fprintf(stderr, "[ee] break at 0x%08X (ra 0x%08X)\n", pc, c.r[31].w[0]); }

void trap(Cpu &c, std::uint32_t pc) { std::fprintf(stderr, "[ee] trap at 0x%08X (ra 0x%08X)\n", pc, c.r[31].w[0]); }

} // namespace ps2
