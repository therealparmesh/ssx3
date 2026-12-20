#!/usr/bin/env python3
"""Check direct tile grids, packed lists and fallback at the 18-bit offset boundary."""

import argparse
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cxx", default="c++")
parser.add_argument("--sanitize", action="store_true")
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
source = (root / "runtime/src/gs/gpu/gpu.cpp").read_text()
start = source.index("    std::uint32_t *const tile_count =", source.index("RasterGrid build_grid("))
end = source.index("    return {tile_offset,", start)
grid_start = source.index("struct RasterGrid {")
grid_end = source.index("    g_touched.clear();", grid_start)
layout_start = source.index("constexpr std::uint32_t kPrimWords")
layout_end = source.index("constexpr std::uint32_t kSetupWords", layout_start)
fixture = (
    r"""
#include "gs/gpu/coverage.hpp"
#include <random>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <algorithm>
#include <vector>
"""
    + source[source.index("struct DispatchGrid {") : source.index("void dispatch_linear(")]
    + source[layout_start:layout_end]
    + r"""
namespace geometry {
"""
    + source[source.index("struct Arena {") : source.index("} g_arena;") + len("} g_arena;")]
    + source[source.index("struct PrimitiveRun {") : source.index("struct Batch {")]
    + r"""
void check() {
    PrimitiveRun run;
    std::array<std::uint32_t, kPrimWords> rec{};
    for (unsigned interrupt : {0u,1u,12345u,65536u}) {
        g_arena.clear();
        *g_arena.grow(1) = 77;
        for (unsigned n = 1; n <= 65536; ++n) {
            rec.fill(n);
            run.append(rec.data());
            if (interrupt && n % interrupt == 0) {
                run.before_upload();
                *g_arena.grow(1) = 88;
            }
            assert(run.data()[(n-1)*kPrimWords] == n);
        }
        // Pre-operations can allocate more arena space before sealing.
        *g_arena.grow(1) = 99;
        const unsigned offset = run.seal();
        assert(run.data() == g_arena.data()+offset);
        assert(g_arena[0] == 77);
        assert(g_arena.size() == run.size()+2+(interrupt ? 65536/interrupt : 0));
        if (interrupt) {
            assert(offset == 2+65536/interrupt);
            for (unsigned i=1; i+1<offset; ++i) assert(g_arena[i] == 88);
            assert(g_arena[offset-1] == 99);
        } else {
            assert(offset == 1 && g_arena[1+run.size()] == 99);
            assert(run.spill.capacity == 0);
        }
        for (unsigned i=0; i<run.size(); ++i) assert(run.data()[i] == i/kPrimWords+1);
        run.words = 0;
    }
}

void check_strips() {
    AttributeTable table;
    std::array<VertexAttributes,3> tri{};
    std::array<std::uint32_t,3> prev{};
    unsigned width = 0, count = 0;
    std::vector<std::uint32_t> expected;
    std::mt19937 rnd(0xA70);
    for (unsigned t=0;t<4000;++t) {
        const unsigned w = t%31 < 25 ? 4 : (t%2 ? 2 : 1);
        const unsigned n = t%13 ? 3 : 1+rnd()%2;
        tri[0]=tri[1]; tri[1]=tri[2];
        for(auto &a:tri[2]) a=rnd();
        if (t%5==0) tri[t%2][t%4]^=1;
        if (t%7==0) tri[2]=tri[t%2];
        if (t%11==0) tri[0]=tri[1];
        if (t%1000==0) { table.clear(); expected.clear(); count=0; }
        std::array<std::uint32_t,3> ids{};
        for (unsigned v=0;v<n;++v) {
            const auto match=[&](unsigned i) {
                return std::equal(tri[v].begin(),tri[v].begin()+w,expected.begin()+i);
            };
            auto idx=expected.size();
            if(width==w)
                for(unsigned j=0;j<count;++j)
                    if(match(prev[j])) { idx=prev[j]; break; }
            if(idx==expected.size())
                for(unsigned j=0;j<v;++j)
                    if(match(ids[j])) { idx=ids[j]; break; }
            if(idx==expected.size()) expected.insert(expected.end(),tri[v].begin(),tri[v].begin()+w);
            ids[v]=idx;
        }
        const auto actual=w==4?table.append<4>(tri.data(),n):w==2?table.append<2>(tri.data(),n):table.append<1>(tri.data(),n);
        assert(actual==ids && table.used==expected.size());
        for (unsigned j=0;j<n;++j) assert(std::equal(tri[j].begin(),tri[j].begin()+w,table.words.get()+ids[j]));
        prev=ids; width=w; count=n;
    }
}
}
struct Batch {
    std::array<unsigned, kPrimWords> prims;
    int minx, miny, maxx, maxy;
} g_batch;
unsigned g_scale;
"""
    + source[grid_start:grid_end]
    + r"""
    // Stand in for the general path, tested independently below.
    return {};
}

void check_grid() {
    for (g_scale = 1; g_scale <= 3; ++g_scale) {
        for (int lo : {0, 1, 5, 15, 16, 511, 1023, 2047}) {
            for (int hi : {lo, std::min(lo+15, 2047), std::min(lo+16, 2047), std::min(lo+32, 2047), 2047}) {
                for (unsigned kind : {0u, 1u, 2u, 3u}) {
                    g_batch = {{0, 0xffffffffu}, lo, 2047-hi, hi, 2047-lo};
                    g_batch.prims[11] = (kind << 24) | 0x1cabcdefu;
                    unsigned x = lo*g_scale/16, y = (2047-hi)*g_scale/16;
                    unsigned last_x = (hi*g_scale + g_scale-1)/16;
                    unsigned last_y = ((2047-lo)*g_scale + g_scale-1)/16;
                    for (unsigned n : {2u, 65536u}) {
                        auto batch = build_grid(n);
                        if (last_x == x && last_y == y) {
                            assert(batch.mode == 2 && batch.list == n);
                            assert(batch.tiles == 1 && batch.entries == n);
                            assert(batch.origin == (x | (y << 16)));
                        } else {
                            assert(batch.mode == 0);
                        }
                    }
                    auto grid = build_grid(1);
                    if (kind == 0 && last_x - x >= 2) {
                        assert(grid.mode == 0);
                        continue;
                    }
                    assert(grid.mode == 2 && grid.list == 1);
                    assert((grid.origin & 65535) == x && (grid.origin >> 16) == y);
                    assert(grid.width == last_x-x+1 && grid.height == last_y-y+1);
                    assert(grid.tiles == grid.width*grid.height && grid.entries == grid.tiles);
                }
            }
        }
    }
}

struct Arena {
    std::vector<std::uint32_t> words{1,2,3};
    auto size() const { return words.size(); }
    auto grow(std::size_t count) {
        auto pos = size();
        words.resize(pos + count, 0xdeadbeef);
        return words.data() + pos;
    }
};

void check_order() {
    // Include a full batch in a single tile, ties, and holes in the grid.
    unsigned counts[] = {0,8,2,0,65536,31,3,64,1,32,9,63};
    unsigned tiles[] = {10,5,4,2,9,6,11,8,1,7};
    unsigned next[12];
    order_tiles(tiles,10,counts,next);
    const unsigned expected[] = {4,7,9,11,5,10,1,2,6,8};
    assert(std::equal(std::begin(tiles),std::end(tiles),std::begin(expected)));
}

void check(unsigned stride, unsigned total) {
    Arena g_arena;
    int g_tiles_per_row = stride;
    std::vector<unsigned> g_tile_count(stride*stride), g_tile_fill(stride*stride), g_touched;
    struct Span { unsigned first, length; std::uint16_t primitive; };
    std::vector<Span> g_spans;
    // Nonlinear ordering, both grid corners and an unpaired final index.
    const unsigned ids[] = {stride*stride-1,0,stride-1,stride,1};
    for (unsigned i = 0; i < total; ++i) {
        unsigned id = ids[i%5];
        g_spans.push_back({id,1,static_cast<std::uint16_t>(i/5)});
    }
"""
    + source[start:end]
    + r"""
    bool packed = stride == 128 && total <= 262143;
    assert(compact == packed);
    assert(list_offset == 3 + (tiles+1)*(packed ? 1 : 2));
    assert(g_arena.size() == list_offset + (total+1)/2);
    unsigned offset=0;
    for(unsigned i=0;i<tiles;i++) {
        unsigned h=grown[i*(packed ? 1 : 2)];
        unsigned x=packed ? h&127 : h&65535;
        unsigned y=packed ? (h>>7)&127 : h>>16;
        unsigned first=packed ? h>>14 : grown[2*i+1];
        unsigned last=packed ? grown[i+1]>>14 : grown[2*i+3];
        assert(x==ids[i]%stride && y==ids[i]/stride);
        assert(first==offset && last==first+total/5+(i<total%5));
        for(unsigned j=first;j<last;j++) {
            auto word = g_arena.words[list_offset+j/2];
            assert(((word>>((j&1)*16))&65535)==j-first);
        }
        assert(g_tile_count[ids[i]]==0);
        offset=last;
    }
    assert(offset==total);
    if(total&1) assert((g_arena.words.back()>>16)==0);
}
struct Point { unsigned x, y; };

void check_coverage() {
    // Independent reference matching triangle_weights and edge_in. Test both
    // windings, fractional positions, exact edge ties and clipped rectangles.
    std::mt19937 random(123);
    for (unsigned trial = 0; trial < 200000; ++trial) {
        Point v[3];
        const unsigned quantum = trial % 3 == 0 ? 16 : 1;
        for (auto &p : v) p = {unsigned(64 + random()%129 / quantum * quantum),
                               unsigned(64 + random()%129 / quantum * quantum)};
        const auto cross = [](Point a, Point b, Point p) {
            return (float(a.x) - p.x) * (float(b.y) - p.y) - (float(a.y) - p.y) * (float(b.x) - p.x);
        };
        const float area = cross(v[0], v[1], v[2]);
        if (!area) continue;
        const unsigned w = 1 + random()%16, h = 1 + random()%(16/w);
        const unsigned x = 80 + random()%65, y = 80 + random()%65;
        bool hit = false;
        for (unsigned j = 0; j < h; ++j) for (unsigned i = 0; i < w; ++i) {
            bool inside = true;
            for (unsigned k = 0; k < 3; ++k) {
                const Point a = v[k], b = v[(k+1)%3];
                const bool inclusive = (a.y > b.y || (a.y == b.y && a.x < b.x)) != (area < 0);
                const float weight = cross(a, b, {x + i*16, y + j*16}) / area;
                inside &= weight > 0 || (inclusive && weight == 0);
            }
            hit |= inside;
        }
        assert(ps2::gs::gpu::covers_sample(v, area < 0, x, y, w, h) == hit);
    }
    Point large[] = {{65000, 0}, {65000, 1}, {65001, 1}};
    assert(ps2::gs::gpu::covers_sample(large, true, 0, 0, 1, 1));
}
void check_copy_bounds() {
    using ps2::gs::gpu::copy_texel_max;
    // Last covered row stays on the original page. A bilinear tap on the
    // last column, however, can still reach the next page.
    assert(copy_texel_max(-0.5f, 447, 446, 8, 7160, 512, true) == 447);
    assert(copy_texel_max(479.5f, 32, 511, 7680, 8192, 1024, true) == 512);
    assert(copy_texel_max(479.5f, 32, 511, 7680, 8192, 512, true) == 511);
    assert(copy_texel_max(0, 32, 31, 0, 1024, 512, false) == -1);
    assert(copy_texel_max(0, 0, 0, 0, 0, 512, true) == -1);
    std::mt19937 rng(279);
    for (unsigned i = 0; i < 50000; ++i) {
        int length = 16 + rng()%16368;
        int start = int(rng()%(16384-length));
        int x = int(rng()%32768) - length/2;
        int left = std::max(0,(x+15)>>4), right = std::min(2047,(x+length-1)>>4);
        if (right < left) continue;
        const int last = left + rng()%(right-left+1), extent = 1 << (rng()%11);
        const bool linear = i & 1;
        if (i & 2) {start += length; x += length; length = -length;}
        const float origin = x / 16.0f, span = length / 16.0f;
        const int bound = copy_texel_max(origin, span, last, start, start+length, extent, linear);
        for (int pixel = left; pixel <= last; ++pixel) {
            const float ratio = (float(pixel)-origin)/span;
            const float u = (float(start) + float(length)*ratio)/16.0f;
            const int high = int(std::floor(u - (linear ? 0.5f : 0.f))) + int(linear);
            assert(std::clamp(high,0,extent-1) <= bound && bound < extent);
        }
    }
}
int main() {
    check_order();
    check_copy_bounds();
    check_coverage();
    for (unsigned n : {0u, 1u, 1023u, 1024u, 1025u, 65535u, 65536u, 65537u, 262144u, 4194304u}) {
        auto grid = dispatch_grid(n);
        assert(grid.width <= 65535 && grid.height <= 65535);
        assert(grid.width * grid.height >= n);
        assert(n == 0 || grid.width * grid.height - n < grid.height);
    }
    geometry::check();
    geometry::check_strips();
    check_grid();
    for(auto stride : {128,256,384})
        for(auto total : {0,1,4,5,6,262142,262143,262144,262145}) check(stride,total);
}
"""
)
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "tiles.cpp"
    path.write_text(fixture)
    exe = path.with_suffix("")
    options = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] if args.sanitize else []
    subprocess.run(
        [
            args.cxx,
            "-std=c++20",
            "-O2",
            "-I" + str(root / "runtime/src"),
            *options,
            str(path),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
print(
    "PASS: sprite bounds, triangle coverage, direct grids and 27 tile list cases across three scales, including 18-bit overflow and odd list tails"
)
