#pragma once

#include "cpu.hpp"

#include <cstdint>
#include <cstring>

namespace ps2 {

inline constexpr std::uint32_t kRamSize = 32u << 20;
inline constexpr std::uint32_t kScratchpadBase = 0x70000000u;
inline constexpr std::uint32_t kScratchpadSize = 16u << 10;

extern std::uint8_t g_ram[];
extern std::uint8_t g_spr[];

// Porting watchpoints must not add a flag check to every production guest store.
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
extern bool g_watch_on;
extern std::uint32_t g_watch_base, g_watch_end;
void watch_hit(std::uint32_t a, std::uint32_t v, const char *via);
void watch_span(std::uint32_t a, std::uint32_t n, const char *via);
void init_watch();
#else
inline constexpr bool g_watch_on = false;
inline constexpr std::uint32_t g_watch_base = 0, g_watch_end = 0;
inline void watch_hit(std::uint32_t, std::uint32_t, const char *) {}
inline void watch_span(std::uint32_t, std::uint32_t, const char *) {}
inline void init_watch() {}
#endif

template <typename T> inline bool watched(std::uint32_t a, std::uint32_t v) {
    if (g_watch_on && a >= g_watch_base && a < g_watch_end) [[unlikely]]
        watch_hit(a, v, "store");
    return false;
}

std::uint8_t slow_ld8(std::uint32_t a);
std::uint16_t slow_ld16(std::uint32_t a);
std::uint32_t slow_ld32(std::uint32_t a);
std::uint64_t slow_ld64(std::uint32_t a);
void slow_ld128(std::uint32_t a, Reg128 &out);
void slow_st8(std::uint32_t a, std::uint8_t v);
void slow_st16(std::uint32_t a, std::uint16_t v);
void slow_st32(std::uint32_t a, std::uint32_t v);
void slow_st64(std::uint32_t a, std::uint64_t v);
void slow_st128(std::uint32_t a, const Reg128 &v);

template <typename T, bool RamAliases = false> inline T *fast(std::uint32_t a) {
    if (a < kRamSize) [[likely]]
        return reinterpret_cast<T *>(g_ram + a);
#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
    // Large stores/loads dominate uncached RAM traffic; leave other helpers compact.
    if constexpr (RamAliases)
        if ((a & 0xE0000000u) == 0x20000000u) return reinterpret_cast<T *>(g_ram + (a & (kRamSize - 1)));
#endif
    if ((a & ~(kScratchpadSize - 1)) == kScratchpadBase) return reinterpret_cast<T *>(g_spr + (a & (kScratchpadSize - 1)));
    return nullptr;
}

template <typename T> inline T load(const void *p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

template <typename T> inline void store(void *p, T v) { std::memcpy(p, &v, sizeof v); }

#ifdef __EMSCRIPTEN__
#define PS2_MEM_HELPER __attribute__((noinline)) inline
#else
#define PS2_MEM_HELPER inline
#endif

// Only frequently executed guest blocks expand these checks in Wasm.
// Keep aliases, watchpoints and slow paths identical in both call paths.
namespace inline_mem {
[[gnu::always_inline]] inline std::uint8_t ld8(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t>(a)) return *p;
    return slow_ld8(a);
}

[[gnu::always_inline]] inline std::uint16_t ld16(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t>(a)) return load<std::uint16_t>(p);
    return slow_ld16(a);
}

[[gnu::always_inline]] inline std::uint32_t ld32(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t>(a)) return load<std::uint32_t>(p);
    return slow_ld32(a);
}

[[gnu::always_inline]] inline std::uint64_t ld64(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t, true>(a)) return load<std::uint64_t>(p);
    return slow_ld64(a);
}

[[gnu::always_inline]] inline void ld128(std::uint32_t a, Reg128 &out) {
    if (auto *p = fast<std::uint8_t, true>(a)) {
        std::memcpy(&out, p, 16);
        return;
    }
    slow_ld128(a, out);
}

[[gnu::always_inline]] inline void st8(std::uint32_t a, std::uint8_t v) {
    watched<std::uint8_t>(a, v);
    if (auto *p = fast<std::uint8_t>(a)) {
        *p = v;
        return;
    }
    slow_st8(a, v);
}

[[gnu::always_inline]] inline void st16(std::uint32_t a, std::uint16_t v) {
    watched<std::uint16_t>(a, v);
    if (auto *p = fast<std::uint8_t>(a)) {
        store(p, v);
        return;
    }
    slow_st16(a, v);
}

[[gnu::always_inline]] inline void st32(std::uint32_t a, std::uint32_t v) {
    watched<std::uint32_t>(a, v);
    if (auto *p = fast<std::uint8_t>(a)) {
        store(p, v);
        return;
    }
    slow_st32(a, v);
}

[[gnu::always_inline]] inline void st64(std::uint32_t a, std::uint64_t v) {
    watched<std::uint32_t>(a, static_cast<std::uint32_t>(v));
    if (auto *p = fast<std::uint8_t, true>(a)) {
        store(p, v);
        return;
    }
    slow_st64(a, v);
}

[[gnu::always_inline]] inline void st128(std::uint32_t a, const Reg128 &v) {
    watched<std::uint32_t>(a, v.w[0]);
    if (auto *p = fast<std::uint8_t, true>(a)) {
        std::memcpy(p, &v, 16);
        return;
    }
    slow_st128(a, v);
}
} // namespace inline_mem

PS2_MEM_HELPER std::uint8_t ld8(std::uint32_t a) { return inline_mem::ld8(a); }
PS2_MEM_HELPER std::uint16_t ld16(std::uint32_t a) { return inline_mem::ld16(a); }
PS2_MEM_HELPER std::uint32_t ld32(std::uint32_t a) { return inline_mem::ld32(a); }
PS2_MEM_HELPER std::uint64_t ld64(std::uint32_t a) { return inline_mem::ld64(a); }
PS2_MEM_HELPER void ld128(std::uint32_t a, Reg128 &out) { inline_mem::ld128(a, out); }
PS2_MEM_HELPER void st8(std::uint32_t a, std::uint8_t v) { inline_mem::st8(a, v); }
PS2_MEM_HELPER void st16(std::uint32_t a, std::uint16_t v) { inline_mem::st16(a, v); }
PS2_MEM_HELPER void st32(std::uint32_t a, std::uint32_t v) { inline_mem::st32(a, v); }
PS2_MEM_HELPER void st64(std::uint32_t a, std::uint64_t v) { inline_mem::st64(a, v); }
PS2_MEM_HELPER void st128(std::uint32_t a, const Reg128 &v) { inline_mem::st128(a, v); }
#undef PS2_MEM_HELPER

inline std::uint64_t mask_below(std::uint32_t bits) { return bits >= 64 ? ~0ull : (1ull << bits) - 1; }

__attribute__((noinline)) inline void lwl(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (3u - (a & 3u)) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    const std::uint32_t v = (mem << shift) | (rt.w[0] & static_cast<std::uint32_t>(mask_below(shift)));
    rt.sd[0] = static_cast<std::int32_t>(v);
}

__attribute__((noinline)) inline void lwr(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 3u) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    const std::uint32_t v = (mem >> shift) | (rt.w[0] & ~static_cast<std::uint32_t>(mask_below(32 - shift)));
    if (shift == 0)
        rt.sd[0] = static_cast<std::int32_t>(v);
    else
        rt.w[0] = v;
}

__attribute__((noinline)) inline void ldl(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (7u - (a & 7u)) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    rt.d[0] = (mem << shift) | (rt.d[0] & mask_below(shift));
}

__attribute__((noinline)) inline void ldr(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 7u) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    rt.d[0] = (mem >> shift) | (rt.d[0] & ~mask_below(64 - shift));
}

__attribute__((noinline)) inline void swl(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (3u - (a & 3u)) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    st32(a & ~3u, (rt.w[0] >> shift) | (mem & ~static_cast<std::uint32_t>(mask_below(32 - shift))));
}

__attribute__((noinline)) inline void swr(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 3u) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    st32(a & ~3u, (rt.w[0] << shift) | (mem & static_cast<std::uint32_t>(mask_below(shift))));
}

__attribute__((noinline)) inline void sdl(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (7u - (a & 7u)) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    st64(a & ~7u, (rt.d[0] >> shift) | (mem & ~mask_below(64 - shift)));
}

__attribute__((noinline)) inline void sdr(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 7u) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    st64(a & ~7u, (rt.d[0] << shift) | (mem & mask_below(shift)));
}

} // namespace ps2
