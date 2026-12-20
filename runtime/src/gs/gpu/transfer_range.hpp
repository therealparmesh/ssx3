#pragma once

#include "../gs.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace ps2::gs::gpu {

struct Range {
    std::uint64_t lo = ~0ull, hi = 0;
    bool overlaps(std::uint64_t a, std::uint64_t b) const { return lo < b && a < hi; }
    void add(std::uint64_t a, std::uint64_t b) {
        lo = std::min(lo, a);
        hi = std::max(hi, b);
    }
};

struct PageLayout {
    std::uint8_t x_shift, y_shift;
    std::uint32_t pages_per_row(std::uint32_t bw) const { return std::max(1u, (bw * 64u) >> x_shift); }
};

inline PageLayout page_layout(std::uint32_t psm) {
    static constexpr auto layouts = [] {
        std::array<PageLayout, 64> table{};
        table.fill({6, 5});
        for (auto format : {PSMCT16, PSMCT16S, PSMZ16, PSMZ16S}) table[format] = {6, 6};
        table[PSMT8] = {7, 6};
        table[PSMT4] = {7, 7};
        return table;
    }();
    return psm < layouts.size() ? layouts[psm] : PageLayout{6, 5};
}

// Keep the original start for circular dirty-page tracking. A linear
// overlap check must also cover the low pages aliased by a VRAM wrap.
struct PageSpan {
    std::uint64_t first = ~0ull, end = 0;
    Range hazards() const { return {end > kMemorySize ? 0 : first, end}; }
};

inline PageSpan page_span(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    const auto layout = page_layout(psm);
    const std::uint64_t per_row = layout.pages_per_row(bw);
    const auto page = [&](int x, int y) {
        const auto column = std::max(x, 0) >> layout.x_shift;
        const auto row = std::max(y, 0) >> layout.y_shift;
        return static_cast<std::uint64_t>(bp) * 256 + (column + row * per_row) * 8192;
    };
    // Transfers mask each coordinate to 11 bits. A rectangle crossing
    // either boundary can touch the first column or row as well.
    return {page(x1 >= 2048 ? 0 : x0, y1 >= 2048 ? 0 : y0), page(x1, y1) + 8192};
}

inline Range pages(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    return page_span(bp, bw, psm, x0, y0, x1, y1).hazards();
}

struct PreOp {
    bool clut = false;
    std::uint32_t rec[12] = {};
    Range range;
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, image = 0;
};

inline bool uploads_overlap(const PreOp &a, const PreOp &b) {
    if (!a.range.overlaps(b.range.lo, b.range.hi)) return false;
    if (a.rec[0] != b.rec[0] || a.rec[1] != b.rec[1] || a.rec[2] != b.rec[2]) return true;
    // Disjoint coordinates imply disjoint pixels only within a single
    // unwrapped view. An over-wide row can alias the next page row.
    const auto layout = page_layout(a.rec[2]);
    const auto width = std::min(2048u, layout.pages_per_row(a.rec[1]) << layout.x_shift);
    if (a.range.hi > kMemorySize || b.range.hi > kMemorySize || a.x1 >= width || b.x1 >= width || a.y1 >= 2048 || b.y1 >= 2048) return true;
    if (a.image && a.image == b.image) return false;
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

} // namespace ps2::gs::gpu
