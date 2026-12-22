#include "ps2/system.hpp"
#include "gs/gpu/gpu.hpp"
#include <emscripten.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace {
using ps2::gs::gpu::DisplaySource;
std::uint32_t pixel(std::uint32_t seed, std::uint32_t index) {
    return 0xff000000u | seed | (((index * 7 + seed * 3) & 255u) << 8) | (((index * 11 + seed * 5) & 255u) << 16);
}
void check(bool ok, const char *what) {
    if (!ok) {
        std::fprintf(stderr, "PROBE_FAIL: %s\n", what);
        std::abort();
    }
}
DisplaySource source(std::uint32_t seed) {
    const std::uint32_t widths[] = {32, 64, 128, 64}, heights[] = {16, 32, 64, 16};
    return {0, (widths[(seed - 1) % 4] + 63) / 64, ps2::gs::PSMCT32, 0, 0, widths[(seed - 1) % 4], heights[(seed - 1) % 4], false};
}

constexpr DisplaySource color_source{0, 1, ps2::gs::PSMCT32, 0, 0, 32, 16, false};
void fill_color(std::uint32_t rgba) {
    const std::vector<std::uint32_t> input(color_source.width * color_source.height, rgba);
    ps2::gs::State transfer{};
    transfer.bitbltbuf = static_cast<std::uint64_t>(color_source.fbw) << 48;
    transfer.trxreg = color_source.width | (static_cast<std::uint64_t>(color_source.height) << 32);
    ps2::gs::gpu::image_begin(transfer);
    ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
}
void color_rectangle(bool textured, std::uint32_t rgba) {
    ps2::gs::State state{};
    state.prim = 6u | (textured ? 0x110u : 0x40u);
    state.prmodecont = 1;
    state.colclamp = 1;
    auto &context = state.ctx[0];
    context.frame = static_cast<std::uint64_t>(color_source.fbw) << 16;
    context.zbuf = 1ull << 32;
    context.scissor =
        (static_cast<std::uint64_t>(color_source.width - 1) << 16) | (static_cast<std::uint64_t>(color_source.height - 1) << 48);
    // PSMCT32, 32x16 texture, neutral alpha, MODULATE. Reading and writing
    // the same framebuffer follows the game's final color-pass path.
    context.tex0 = (1ull << 14) | (5ull << 26) | (4ull << 30) | (1ull << 34);
    context.clamp = 1u | (1u << 2);
    context.alpha = 0x44; // (source - destination) * source alpha / 128 + destination
    ps2::gs::Vertex vertices[2]{};
    for (auto &vertex : vertices) {
        vertex.r = rgba & 255u;
        vertex.g = (rgba >> 8) & 255u;
        vertex.b = (rgba >> 16) & 255u;
        vertex.a = rgba >> 24;
        vertex.q = 1;
    }
    vertices[1].x = vertices[1].u = color_source.width * 16;
    vertices[1].y = vertices[1].v = color_source.height * 16;
    ps2::gs::gpu::draw(state, vertices, 2);
}
void expect_color(std::uint32_t rgb, std::uint32_t scale) {
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Color fixture readback");
    check(width == color_source.width * scale && height == color_source.height * scale, "Color fixture scaled dimensions");
    check(output.size() == static_cast<std::size_t>(width) * height, "Color fixture pixel count");
    for (auto value : output) check((value & 0xFFFFFFu) == rgb, "GS fade and modulation pixels");
}
void check_constant_alpha(std::uint32_t scale) {
    fill_color(0x802814c8u);
    ps2::gs::State state{};
    state.prim = 3u | 8u | 64u;
    state.prmodecont = state.colclamp = 1;
    auto &context = state.ctx[0];
    context.frame = (1ull << 16) | (0xff000000ull << 32);
    context.zbuf = 1ull << 32;
    context.scissor = (31ull << 16) | (15ull << 48);
    context.alpha = 0x81; // Black at alpha 128 leaves destination RGB unchanged.
    ps2::gs::Vertex vertices[3]{};
    const float xy[3][2] = {{1.125f, 1.0625f}, {30.875f, 3.1875f}, {6.4375f, 15.3125f}};
    for (unsigned i = 0; i < 3; ++i) {
        vertices[i].x = unsigned(xy[i][0] * 16);
        vertices[i].y = unsigned(xy[i][1] * 16);
        vertices[i].a = 128;
        vertices[i].q = 1;
    }
    ps2::gs::gpu::draw(state, vertices, 3);
    expect_color(0x2814c8u, scale);
}
void check_varying_color(std::uint32_t scale) {
    fill_color(0x802814c8u);
    ps2::gs::State state{};
    state.prim = 3u | 8u;
    state.prmodecont = state.colclamp = 1;
    auto &context = state.ctx[0];
    context.frame = 1ull << 16;
    context.zbuf = 1ull << 32;
    context.scissor = (31ull << 16) | (15ull << 48);
    ps2::gs::Vertex vertices[3]{};
    const unsigned xy[3][2] = {{1, 1}, {29, 1}, {1, 15}};
    const unsigned red[3] = {0, 128, 255};
    for (unsigned i = 0; i < 3; ++i) {
        vertices[i].x = xy[i][0] * 16;
        vertices[i].y = xy[i][1] * 16;
        vertices[i].r = red[i];
        vertices[i].g = vertices[i].b = vertices[i].a = 128;
        vertices[i].q = 1;
    }
    ps2::gs::gpu::draw(state, vertices, 3);
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Varying-color readback");
    check(width == color_source.width * scale && height == color_source.height * scale, "Varying-color scaled dimensions");
    // Independent GS sample coordinates: R=floor(128*(x-1)/28+255*(y-1)/14).
    // Every selected value is away from an integer boundary. Green/blue stay 128.
    const unsigned samples[3][3] = {{4, 4, 68}, {18, 2, 95}, {2, 10, 168}};
    for (const auto &sample : samples)
        check((output[sample[1] * scale * width + sample[0] * scale] & 0xffffffu) == (0x808000u | sample[2]),
              "Varying red and constant green/blue remain exact");
}
void check_varying_line_color(std::uint32_t scale) {
    fill_color(0x80123456u);
    ps2::gs::State state{};
    state.prim = 1u | 8u;
    state.prmodecont = state.colclamp = 1;
    state.ctx[0].frame = 1ull << 16;
    state.ctx[0].zbuf = 1ull << 32;
    state.ctx[0].scissor = (31ull << 16) | (15ull << 48);
    ps2::gs::Vertex vertices[2]{};
    vertices[0].x = 2 * 16;
    vertices[1].x = 30 * 16;
    for (auto &v : vertices) {
        v.y = 3 * 16;
        v.g = v.b = v.a = 128;
        v.q = 1;
    }
    vertices[1].r = 128;
    ps2::gs::gpu::draw(state, vertices, 2);
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Varying line readback");
    check(width == 32 * scale && height == 16 * scale, "Varying line dimensions");
    // Independent samples away from integer boundaries: R=floor(128*(x-2)/28).
    // Green/blue remain128. The x=9 rounding-boundary discrepancy is tracked separately.
    const unsigned samples[][2] = {{8, 27}, {19, 77}, {27, 114}};
    for (const auto &sample : samples) {
        const auto actual = output[3 * scale * width + sample[0] * scale] & 0xffffffu;
        const auto expected = 0x808000u | sample[1];
        if (actual != expected)
            std::fprintf(stderr, "PROBE_LINE_DETAILS x=%u scale=%u actual=%06x expected=%06x\n", sample[0], scale, actual, expected);
        check(actual == expected, "Varying line red and constant green/blue remain exact");
    }
}
unsigned check_triangle_coverage(std::uint32_t scale, bool fractional, bool reversed, bool clip_left = false) {
    fill_color(0x80123456u);
    ps2::gs::State state{};
    state.prim = 3u | 8u;
    state.prmodecont = state.colclamp = 1;
    state.ctx[0].frame = 1ull << 16;
    state.ctx[0].zbuf = 1ull << 32;
    state.ctx[0].scissor = (31ull << 16) | (15ull << 48);
    ps2::gs::Vertex vertices[3]{};
    // Cover a fractional tile boundary at 2x and 3x. In the extra case
    // also clip the left edge so X subtraction cannot borrow from Y.
    const int left = clip_left ? -3 : (fractional ? 7 * 16 + 5 : 16);
    const int top = fractional ? -3 : 16;
    // Cross the sign bit on Y in the clipped case. X and Y have distinct
    // high-bit origins to catch swapped halves and signed decoding.
    const int ox = fractional ? 0xf000 : 32;
    const int oy = fractional ? 0x8000 : 32;
    state.ctx[0].xyoffset = ox | (static_cast<std::uint64_t>(oy) << 32);
    for (unsigned i = 0; i < 3; ++i) {
        vertices[i].x = ox + left + (i == 1 ? 28 * 16 : 0);
        vertices[i].y = oy + top + (i == 2 ? 14 * 16 : 0);
        vertices[i].r = 17;
        vertices[i].g = 90;
        vertices[i].b = 165;
        vertices[i].a = 128;
        vertices[i].q = 1;
    }
    if (reversed) std::swap(vertices[1], vertices[2]);
    ps2::gs::gpu::draw(state, vertices, 3);
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Triangle coverage readback");
    check(width == 32 * scale && height == 16 * scale, "Triangle coverage dimensions");
    // Integer-coordinate oracle: left/top edges included, diagonal excluded.
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            const int dx = static_cast<int>(16 * x) - left * static_cast<int>(scale);
            const int dy = static_cast<int>(16 * y) - top * static_cast<int>(scale);
            const bool inside = dx >= 0 && dy >= 0 && dx + 2 * dy < 28 * 16 * static_cast<int>(scale);
            const unsigned expected = inside ? 0xa55a11u : 0x123456u;
            check((output[y * width + x] & 0xffffffu) == expected, "Exact triangle coverage and untouched pixels");
        }
    return width * height;
}
void check_dense_coverage(std::uint32_t scale) {
    fill_color(0x80000000u);
    ps2::gs::State state{};
    state.prim = 3u | 0x40u;
    state.prmodecont = state.colclamp = state.pabe = 1; // Keep dense-coverage check on the compute rasterizer.
    auto &c = state.ctx[0];
    c.frame = 1ull << 16;
    c.zbuf = 1ull << 32;
    c.scissor = (31ull << 16) | (15ull << 48);
    // Use both halves of the same bounding box, including shared-edge
    // samples, the high bit of a full chunk and a partial third chunk.
    unsigned expected[2]{};
    for (unsigned i = 0; i < 67; ++i) {
        const bool far = (i % 3) == 1;
        const bool replace = i == 29 || i == 34;
        c.alpha = replace ? 0x44 : 0x48; // Replace or add at unit alpha.
        ++ps2::gs::g_setup_generation;
        auto &color = expected[far];
        if (replace) color = 0;
        const unsigned amount = 1u + (i % 4);
        color += amount;
        ps2::gs::Vertex v[3]{};
        for (unsigned j = 0; j < 3; ++j) {
            v[j].x = ((j == 1) != far) ? 32 * 16 : 0;
            v[j].y = ((j == 2) != far) ? 16 * 16 : 0;
            v[j].r = amount;
            v[j].a = 128;
            v[j].q = 1;
        }
        ps2::gs::gpu::draw(state, v, 3);
    }
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint32_t> output;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Dense coverage readback");
    check(width == 32 * scale && height == 16 * scale, "Dense coverage dimensions");
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x)
            check((output[y * width + x] & 0xffffffu) == expected[x + 2 * y >= width], "Ordered dense triangle coverage");
    if (scale != 1) return;
    std::vector<std::uint8_t> vram(ps2::gs::kMemorySize);
    ps2::gs::gpu::download(vram.data(), 0, 8192, 0);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            std::uint32_t word = 0;
            std::memcpy(&word, vram.data() + ps2::gs::address32(0, 1, x, y), 4);
            check(word == (0x80000000u | expected[x + 2 * y >= width]), "Dense triangle VRAM and alpha");
        }
}

void check_alpha_modes(std::uint32_t scale) {
    fill_color(0x80000000u);
    ps2::gs::State state{};
    state.prim = 6;
    state.prmodecont = state.colclamp = 1;
    auto &context = state.ctx[0];
    context.frame = 1ull << 16;
    context.zbuf = 4;
    ps2::gs::Vertex vertices[2]{};
    vertices[1].x = 32 * 16;
    vertices[1].y = 16 * 16;
    const auto draw = [&](unsigned test, unsigned z, unsigned red, unsigned alpha) {
        context.test = test;
        ++ps2::gs::g_setup_generation;
        vertices[1].z = z;
        vertices[1].r = red;
        vertices[1].a = alpha;
        ps2::gs::gpu::draw(state, vertices, 2);
    };
    context.scissor = (31ull << 16) | (15ull << 48);
    draw(3u << 16, 10, 0, 128);
    // Eight comparisons across, four failure actions per comparison.
    // Use two extra rows to probe depth and the destination alpha bit.
    for (unsigned x = 0; x < 32; ++x)
        for (unsigned row = 0; row < 3; ++row) {
            const auto rows = [&](unsigned first, unsigned last) {
                context.scissor =
                    x | (std::uint64_t(x) << 16) | (std::uint64_t(row * 3 + first) << 32) | (std::uint64_t(row * 3 + last) << 48);
            };
            rows(0, 2);
            draw((3u << 16) | 1u | ((x / 4) << 1) | (64u << 4) | ((x % 4) << 12), 90, 100, 63 + row);
            rows(1, 1);
            draw(7u << 16, 50, 200, 128);
            rows(2, 2);
            draw(3u << 14, 0, 250, 128);
        }
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Alpha mode readback");
    check(width == 32 * scale && height == 16 * scale, "Alpha mode dimensions");
    for (unsigned y = 0; y < 9 * scale; ++y)
        for (unsigned x = 0; x < width; ++x) {
            const unsigned col = x / scale, row = y / scale, a = 63 + row / 3;
            const bool passes[] = {false, true, a < 64, a <= 64, a == 64, a >= 64, a > 64, a != 64};
            const bool pass = passes[col / 4];
            const unsigned fail = col % 4;
            unsigned red = pass || (fail & 1) ? 100 : 0;
            if (row % 3 == 1 && !pass && fail != 2) red = 200;
            if (row % 3 == 2 && !pass && fail != 1) red = 250;
            check((output[y * width + x] & 0xffffffu) == red, "Alpha comparison and failure action");
        }
}
void check_clipped_depth(std::uint32_t scale) {
    fill_color(0x80000000u);
    ps2::gs::State state{};
    state.prim = 6;
    state.prmodecont = state.colclamp = 1;
    auto &context = state.ctx[0];
    context.frame = 1ull << 16;
    ps2::gs::Vertex vertices[2]{};
    vertices[1].x = 32 * 16;
    vertices[1].y = 16 * 16;
    const auto draw = [&](unsigned page, unsigned test, unsigned z, unsigned red, unsigned left, unsigned right) {
        context.zbuf = page;
        context.test = (1u << 16) | (test << 17);
        context.scissor = left | (std::uint64_t(right) << 16) | (3ull << 32) | (11ull << 48);
        ++ps2::gs::g_setup_generation;
        vertices[1].z = z;
        vertices[1].r = red;
        ps2::gs::gpu::draw(state, vertices, 2);
    };
    // Initialize two independent depth pages. Reuse the first page across
    // several setups, with a one-pixel strip at the tile boundary.
    draw(4, 1, 90, 10, 2, 28);
    draw(5, 1, 20, 20, 2, 28);
    draw(4, 3, 80, 30, 2, 28);
    draw(4, 3, 100, 40, 15, 15);
    draw(4, 3, 95, 50, 15, 24);
    draw(5, 3, 25, 60, 16, 16);
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Clipped depth readback");
    check(width == 32 * scale && height == 16 * scale, "Clipped depth dimensions");
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            const unsigned u = x / scale, v = y / scale;
            unsigned red = 0;
            if (u >= 2 && u <= 28 && v >= 3 && v <= 11) {
                red = 20;
                if (u == 15) red = 40;
                if (u == 16) red = 60;
                if (u > 16 && u <= 24) red = 50;
            }
            check((output[y * width + x] & 0xffffffu) == red, "Scissor bounds and depth page changes remain exact");
        }
}
void check_disjoint_setups(std::uint32_t scale) {
    fill_color(0x80123456u);
    ps2::gs::State state{};
    state.prim = 3u | 8u;
    state.prmodecont = state.colclamp = 1;
    state.ctx[0].zbuf = 1ull << 32;
    state.ctx[0].scissor = (31ull << 16) | (15ull << 48);
    const unsigned origins[3][2] = {{0, 0}, {4, 0}, {0, 0}};
    const unsigned masks[3] = {0x00ffff00u, 0x00ff00ffu, 0x00ff00ffu};
    for (unsigned n = 0; n < 3; ++n) {
        state.ctx[0].frame = (1ull << 16) | (static_cast<std::uint64_t>(masks[n]) << 32);
        ++ps2::gs::g_setup_generation;
        ps2::gs::Vertex vertices[3]{};
        for (auto &v : vertices) {
            v.r = v.g = v.b = 255;
            v.a = 128;
            v.q = 1;
        }
        vertices[0].x = vertices[2].x = origins[n][0] * 16;
        vertices[0].y = vertices[1].y = origins[n][1] * 16;
        vertices[1].x = (origins[n][0] + 3) * 16;
        vertices[2].y = (origins[n][1] + 3) * 16;
        ps2::gs::gpu::draw(state, vertices, 3);
    }
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Disjoint setup readback");
    check(width == 32 * scale && height == 16 * scale, "Disjoint setup dimensions");
    // All triangles share a tile. The missed middle triangle introduces the
    // green mask reused by the last triangle. The visible triangle must
    // use that mask even when the pixel skipped the middle triangle.
    const unsigned samples[][3] = {{1, 1, 0x12ffffu}, {5, 1, 0x12ff56u}, {1, 5, 0x123456u},
                                   {2, 2, 0x123456u}, {6, 2, 0x123456u}, {7, 7, 0x123456u}};
    for (const auto &sample : samples)
        check((output[sample[1] * scale * width + sample[0] * scale] & 0xffffffu) == sample[2],
              "Disjoint triangle setups and untouched pixels remain exact");
}
void check_fade_and_modulation(std::uint32_t scale) {
    // Fixed expected colors, independent of the renderer's shader helpers.
    const std::uint32_t cases[][3] = {
        {0x80FFFFFFu, 0x80808080u, 0xFFFFFFu},
        {0x80FFFFFFu, 0x807F5279u, 0xFDA3F1u}, // White -> RGB241/163/253 in the captured final tint pass.
        {0x80C08040u, 0x807F5279u, 0xBE523Cu},
        {0x806496C8u, 0x80FFFFFFu, 0xC7FFFFu},
    };
    for (const auto &sample : cases) {
        fill_color(sample[0]);
        color_rectangle(true, sample[1]);
        expect_color(sample[2], scale);
    }
    const std::uint32_t fades[][2] = {
        {0, 0x4B1F11u},
        {64, 0xA58F88u},
        {128, 0xFFFFFFu},
    };
    for (const auto &sample : fades) {
        fill_color(0x804B1F11u);
        color_rectangle(false, 0xFFFFFFu | (sample[0] << 24));
        expect_color(sample[1], scale);
    }
    fill_color(0x804B1F11u);
    color_rectangle(false, 0x80FFFFFFu);
    color_rectangle(true, 0x807F5279u);
    expect_color(0xFDA3F1u, scale);
}
void check_sprite_feedback() {
    // The texture covers two rows of GS pages. Its lower half is also
    // the render target. First copy the upper half in disjoint strips.
    std::vector<std::uint32_t> input(128 * 64, 0x80FF0000u);
    for (unsigned i = 0; i < 128 * 32; ++i) input[i] = i / 128 == 31 ? 0x80002040u : 0x80E02040u;
    ps2::gs::State state{};
    state.bitbltbuf = 2ull << 48;
    state.trxreg = 128ull | (64ull << 32);
    ps2::gs::gpu::image_begin(state);
    ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
    state.prim = 6u | 0x110u;
    state.prmodecont = state.colclamp = 1;
    auto &ctx = state.ctx[0];
    ctx.frame = 2u | (2ull << 16);
    ctx.zbuf = 1ull << 32;
    ctx.scissor = (127ull << 16) | (31ull << 48);
    ctx.tex0 = (2ull << 14) | (7ull << 26) | (6ull << 30) | (1ull << 34);
    ctx.tex1 = 1u << 5;
    ctx.clamp = 5;
    ++ps2::gs::g_setup_generation;
    const auto strip = [&](unsigned left, unsigned right, unsigned top, unsigned bottom, unsigned offset) {
        ps2::gs::Vertex v[2]{};
        v[0].x = left * 16;
        v[1].x = right * 16;
        v[0].y = top * 16;
        v[1].y = bottom * 16;
        for (auto &vertex : v) {
            vertex.rgba = 0x80808080u;
            vertex.u = vertex.x + 8;
            vertex.v = vertex.y + offset;
        }
        ps2::gs::gpu::draw(state, v, 2);
    };
    for (unsigned x = 0; x < 128; x += 32) strip(x, x + 32, 0, 31, 8);
    // The high bilinear tap now samples row 32, written by the strips.
    // A missing barrier would allow the original destination color.
    strip(0, 128, 31, 32, 16);
    const DisplaySource dst{64, 2, ps2::gs::PSMCT32, 0, 0, 128, 32, false};
    std::vector<std::uint32_t> output;
    std::uint32_t width, height;
    check(ps2::gs::gpu::display(dst, output, width, height), "Sprite copy readback");
    check(width == 128 && height == 32, "Sprite copy dimensions");
    for (unsigned i = 0; i < width * height; ++i)
        check((output[i] & 0xffffffu) == (i / width == 31 ? 0x702040u : 0xE02040u), "Bilinear copy across a page boundary");
}
void check_palette_chain() {
    namespace gpu = ps2::gs::gpu;
    constexpr unsigned ramp = 1024, tile = 4096, unrelated = 8192;
    auto upload = [](unsigned base, unsigned width, unsigned height, unsigned seed, unsigned x = 0, unsigned y = 0) {
        std::vector<std::uint32_t> input(width * height);
        for (unsigned i = 0; i < input.size(); ++i) input[i] = pixel(seed, i);
        ps2::gs::State state{};
        state.bitbltbuf = (std::uint64_t(base) << 32) | (std::uint64_t((width + 63) / 64) << 48);
        state.trxpos = (std::uint64_t(x) << 32) | (std::uint64_t(y) << 48);
        state.trxreg = width | (std::uint64_t(height) << 32);
        gpu::image_begin(state);
        gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
    };
    auto load = [](unsigned base, bool linear, bool eight, unsigned bank) {
        const auto format = eight ? ps2::gs::PSMT8 : ps2::gs::PSMT4;
        gpu::load_clut(
            (std::uint64_t(format) << 20) | (std::uint64_t(base) << 37) | (std::uint64_t(linear) << 55) | (std::uint64_t(bank) << 56), 4);
    };
    std::vector<std::uint32_t> vram, clut, expected(512);
    std::uint32_t scale;
    upload(ramp, 256, 1, 1);
    upload(tile, 16, 16, 2);
    load(ramp, true, true, 16);
    load(tile, false, true, 0);
    for (unsigned i = 0; i < 256; ++i) {
        expected[i + 256] = pixel(1, i);
        expected[i] = pixel(2, (i & ~24u) | ((i & 8u) << 1) | ((i & 16u) >> 1));
    }
    // Keep old colors in bank 18 when the source for bank 19 is overwritten.
    load(ramp, true, false, 18);
    upload(ramp, 256, 1, 3);
    load(ramp, true, false, 19);
    for (unsigned i = 0; i < 16; ++i) {
        expected[18 * 16 + i] = pixel(1, i);
        expected[19 * 16 + i] = pixel(3, i);
    }
    gpu::read_state(vram, scale, clut);
    check(clut == expected, "Palette load order across overlapping uploads");

    // Exercise wrapping, nonconsecutive records, and more than one dispatch.
    load(ramp, true, true, 31);
    for (unsigned i = 0; i < 256; ++i) expected[(31 * 16 + i) % 512] = pixel(3, i);
    for (unsigned n = 0; n < 37; ++n) {
        upload(unrelated, 8, 2, n);
        const unsigned bank = 16 + n % 7;
        load(tile, false, false, bank);
        for (unsigned i = 0; i < 16; ++i) expected[(bank - 16) * 16 + i] = pixel(2, (i / 8) * 16 + i % 8);
    }
    gpu::read_state(vram, scale, clut);
    check(clut == expected, "Wrapped palette and partial updates across unrelated uploads");

    // The second pixel goes to (0,0) in both transfers. Neither load may
    // move ahead of the write, even though its first pixel is far away.
    load(ramp, true, false, 16);
    upload(ramp, 2, 1, 4, 2047);
    load(ramp, true, false, 17);
    upload(ramp, 1, 2, 5, 0, 2047);
    load(ramp, true, false, 18);
    gpu::read_state(vram, scale, clut);
    check(vram[ramp * 64] == pixel(5, 1), "Wrapped transfer reached the palette source");
    check(clut[16 * 16] == pixel(3, 0) && clut[17 * 16] == pixel(4, 1) && clut[18 * 16] == pixel(5, 1),
          "Palette loads respect 11-bit coordinate wrap");

    // The page following the last VRAM page aliases the first. This load
    // repeats identical TEX0 parameters, but the palette has changed.
    upload(0, 16, 1, 6);
    load(0, true, false, 20);
    upload(16352, 16, 1, 7, 64);
    load(0, true, false, 20);
    gpu::read_state(vram, scale, clut);
    for (unsigned i = 0; i < 16; ++i) check(clut[20 * 16 + i] == pixel(7, i), "Palette reload after VRAM wrap");
}

void check_decoded_textures(std::uint32_t scale) {
    const unsigned widths[] = {16, 64, 128}, heights[] = {16, 32, 64};
    const unsigned tw[] = {4, 6, 7}, th[] = {4, 5, 6};
    for (unsigned test = 0; test < 3; ++test) {
        const unsigned across = widths[test], down = heights[test], bw = (across + 63) / 64;
        std::vector<std::uint32_t> input(across * down);
        for (unsigned i = 0; i < input.size(); ++i) input[i] = pixel(test + 1, i);
        ps2::gs::State state{};
        // Keep texture storage away from the destination so all 65 sprites
        // remain in one batch and enter the actual decoded-texture path.
        state.bitbltbuf = (8192ull << 32) | (std::uint64_t(bw) << 48);
        state.trxreg = across | (std::uint64_t(down) << 32);
        ps2::gs::gpu::image_begin(state);
        ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
        const bool perspective = test == 2;
        state.prim = 6u | 0x10u | (perspective ? 0u : 0x100u);
        state.prmodecont = state.colclamp = 1;
        auto &context = state.ctx[0];
        context.frame = std::uint64_t(bw) << 16;
        context.zbuf = 1ull << 32;
        context.scissor = (std::uint64_t(across - 1) << 16) | (std::uint64_t(down - 1) << 48);
        context.tex0 =
            8192ull | (std::uint64_t(bw) << 14) | (std::uint64_t(tw[test]) << 26) | (std::uint64_t(th[test]) << 30) | (1ull << 34);
        context.clamp = 5;
        ++ps2::gs::g_setup_generation;
        ps2::gs::Vertex vertices[2]{};
        for (auto &vertex : vertices) {
            vertex.r = vertex.g = vertex.b = vertex.a = 128;
            vertex.q = perspective ? 2 : 1;
        }
        vertices[1].x = vertices[1].u = across * 16;
        vertices[1].y = vertices[1].v = down * 16;
        // A non-unit Q must recover the same gradient as fixed UV.
        vertices[1].s = vertices[1].t = 2;
        for (unsigned primitive = 0; primitive < 65; ++primitive) ps2::gs::gpu::draw(state, vertices, 2);
        std::vector<std::uint32_t> output;
        std::uint32_t width = 0, height = 0;
        const DisplaySource src{0, bw, ps2::gs::PSMCT32, 0, 0, across, down, false};
        check(ps2::gs::gpu::display(src, output, width, height), "Decoded texture readback");
        check(width == across * scale && height == down * scale, "Decoded texture dimensions");
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x)
                check((output[y * width + x] & 0xffffffu) == (input[(y / scale) * across + x / scale] & 0xffffffu),
                      "Decoded texture pixels remain exact");
    }
    // The second sprite shares a texture key but clamps to column 16,
    // outside the declared 16-wide decode. It must read the original VRAM.
    {
        ps2::gs::State state{};
        std::vector<std::uint32_t> input(32 * 16, 0xff445566u);
        input[16] = 0xff123456u;
        state.bitbltbuf = (8192ull << 32) | (1ull << 48);
        state.trxreg = 32ull | (16ull << 32);
        ps2::gs::gpu::image_begin(state);
        ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
        state.prim = 6u | 0x110u;
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = 1ull << 16;
        ctx.zbuf = 1ull << 32;
        ctx.scissor = (31ull << 16) | (15ull << 48);
        ctx.tex0 = 8192ull | (1ull << 14) | (4ull << 26) | (4ull << 30) | (1ull << 34);
        ps2::gs::Vertex vertices[2]{};
        for (auto &vertex : vertices) {
            vertex.r = vertex.g = vertex.b = vertex.a = 128;
            vertex.q = 1;
        }
        vertices[1].y = 16;
        for (unsigned col = 0; col < 3; ++col) {
            ctx.clamp = col == 1 ? 6u | (16u << 4) | (16u << 14) : 5u;
            ++ps2::gs::g_setup_generation;
            vertices[0].x = col * 16;
            vertices[1].x = (col + 1) * 16;
            for (unsigned i = 0; i < 24; ++i) ps2::gs::gpu::draw(state, vertices, 2);
        }
        std::vector<std::uint32_t> output;
        std::uint32_t width = 0, height = 0;
        const DisplaySource src{0, 1, ps2::gs::PSMCT32, 0, 0, 3, 1, false};
        check(ps2::gs::gpu::display(src, output, width, height), "Mixed clamp readback");
        check(width == 3 * scale && height == scale, "Mixed clamp dimensions");
        for (unsigned i = 0; i < width * height; ++i)
            check((output[i] & 0xffffffu) == ((i % width) / scale == 1 ? 0x123456u : 0x445566u), "Mixed clamp pixels");
    }
    // Four different setup keys fill the original 16 MiB decoded budget; a
    // fifth keeps the existing direct-sampling fallback. All samples read a
    // separate, constant-color part of the wrapped texture.
    std::vector<std::uint32_t> input(1024 * 1024, 0xff123456u);
    ps2::gs::State state{};
    state.bitbltbuf = (8192ull << 32) | (16ull << 48);
    state.trxreg = 1024ull | (1024ull << 32);
    ps2::gs::gpu::image_begin(state);
    ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
    state.prim = 6u | 0x110u;
    state.prmodecont = state.colclamp = 1;
    state.ctx[0].frame = 1ull << 16;
    state.ctx[0].zbuf = 1ull << 32;
    state.ctx[0].scissor = (31ull << 16) | (15ull << 48);
    state.ctx[0].tex0 = 8192ull | (16ull << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34);
    state.ctx[0].clamp = 5;
    ps2::gs::Vertex vertices[2]{};
    for (auto &vertex : vertices) {
        vertex.r = vertex.g = vertex.b = vertex.a = 128;
        vertex.q = 1;
    }
    vertices[1].x = vertices[1].u = vertices[1].y = vertices[1].v = 32;
    for (unsigned setup = 1; setup <= 5; ++setup) {
        state.texa = setup;
        vertices[0].x = (setup - 1) * 32;
        vertices[1].x = setup * 32;
        ++ps2::gs::g_setup_generation;
        for (unsigned primitive = 0; primitive < 65; ++primitive) ps2::gs::gpu::draw(state, vertices, 2);
    }
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    const DisplaySource src{0, 1, ps2::gs::PSMCT32, 0, 0, 10, 2, false};
    check(ps2::gs::gpu::display(src, output, width, height), "Decoded capacity readback");
    check(output.size() == 20 * scale * scale, "Decoded capacity dimensions");
    for (auto value : output) check((value & 0xffffffu) == 0x123456u, "Decoded capacity and fallback pixels remain exact");
}
void check_texture_overwrite(bool lose_device) {
    // Reuse the same texture registers and address while replacing the
    // pixels. The last stripe takes the direct path in the same raster pass.
    ps2::gs::State state{};
    state.bitbltbuf = (8192ull << 32) | (1ull << 48);
    state.trxreg = 64ull | (32ull << 32);
    state.prim = 6u | 0x110u;
    state.prmodecont = state.colclamp = 1;
    auto &ctx = state.ctx[0];
    ctx.frame = 1ull << 16;
    ctx.zbuf = 32u | (1u << 24) | (1ull << 32);
    ctx.test = (1u << 16) | (1u << 17);
    ctx.scissor = (31ull << 16) | (15ull << 48);
    ctx.tex0 = 8192ull | (1ull << 14) | (6ull << 26) | (5ull << 30) | (1ull << 34);
    ctx.clamp = 5;
    ++ps2::gs::g_setup_generation;
    ps2::gs::Vertex v[2]{};
    for (auto &vertex : v) vertex.rgba = 0x80808080u;
    v[1].y = v[1].v = 16 * 16;
    v[1].u = 8 * 16;
    const std::uint32_t colors[] = {0x80112233u, 0x80776655u, 0x80445566u, 0x80112233u};
    EM_ASM({ window.qaHwLossPhase = 'textureOverwrite'; });
    for (unsigned i = 0; i < 4; ++i) {
        const std::vector<std::uint32_t> texture(64 * 32, colors[i]);
        ps2::gs::gpu::image_begin(state);
        ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(texture.data()), texture.size() * 4);
        v[0].x = i * 8 * 16;
        v[1].x = v[0].x + 8 * 16;
        for (unsigned n = 0; n < (i == 3 ? 1u : 65u); ++n) ps2::gs::gpu::draw(state, v, 2);
        if (lose_device && i == 1) {
            // One texture already has a decoded offset in the unsubmitted
            // batch. The next decode needs a different offset after recovery.
            EM_ASM({ qaDevice.lost.then(() => { window.qaLost = true; }); qaDevice.destroy(); });
            for (unsigned j = 0; j < 200 && !EM_ASM_INT({ return !!window.qaLost; }); ++j) emscripten_sleep(10);
            check(EM_ASM_INT({ return !!window.qaLost; }), "Pending texture loss notification");
            ps2::gs::gpu::service_recovery();
        }
    }
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "Reused texture readback");
    EM_ASM({ window.qaHwLossPhase = null; });
    check(width == 32 && height == 16, "Reused texture dimensions");
    std::vector<std::uint8_t> vram(ps2::gs::kMemorySize);
    ps2::gs::gpu::download(vram.data(), 0, 8192, 0);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            std::uint32_t word;
            std::memcpy(&word, vram.data() + ps2::gs::address32(0, 1, x, y), 4);
            check((output[y * width + x] & 0xffffffu) == (colors[x / 8] & 0xffffffu), "Preserved texture pixels");
            check(word == colors[x / 8], "Preserved texture VRAM and alpha");
        }
}

void check_hw_triangles(std::uint32_t scale) {
    fill_color(0x80302010u);
    // Upload a 16x16 PSMCT32 texture at tbp=8192: left half 0x8060c0e0, right half 0x80c08040.
    std::vector<std::uint32_t> tex(16 * 16);
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x) tex[y * 16 + x] = x < 8 ? 0x8060c0e0u : 0x80c08040u;
    {
        ps2::gs::State xfer{};
        xfer.bitbltbuf = (8192ull << 32) | (1ull << 48);
        xfer.trxreg = 16ull | (16ull << 32);
        ps2::gs::gpu::image_begin(xfer);
        ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(tex.data()), tex.size() * 4);
    }
    // Initialize PSMZ24 depth buffer at page 4 (zbp=128) to z=100 via a compute sprite.
    {
        ps2::gs::State state{};
        state.prim = 6u;
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = (1ull << 16) | (0xffffffffull << 32); // Mask color writes, write Z only.
        ctx.zbuf = 4ull | (1ull << 24);                   // PSMZ24 at page 4.
        ctx.test = (1u << 16) | (1u << 17);               // ZTE=1, ZTST=ALWAYS.
        ctx.scissor = (31ull << 16) | (15ull << 48);
        ++ps2::gs::g_setup_generation;
        ps2::gs::Vertex v[2]{};
        v[1].x = 32 * 16;
        v[1].y = 16 * 16;
        v[1].z = 100;
        ps2::gs::gpu::draw(state, v, 2);
    }
    // Draw 38 opaque Gouraud + textured + depth-tested triangles in one batch (hits HW render pipeline).
    {
        ps2::gs::State state{};
        state.prim = 3u | 8u | 16u | 256u; // Triangle, IIP=1, TME=1, FST=1, ABE=0.
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = 1ull << 16;             // PSMCT32 at fbp=0, fbmsk=0.
        ctx.zbuf = 4ull | (1ull << 24);     // PSMZ24 at page 4.
        ctx.test = (1u << 16) | (3u << 17); // ZTE=1, ZTST=GREATER.
        ctx.scissor = (31ull << 16) | (15ull << 48);
        ctx.tex0 = 8192ull | (1ull << 14) | (4ull << 26) | (4ull << 30) | (1ull << 34);
        ctx.clamp = 5;
        ++ps2::gs::g_setup_generation;
        auto emit_quad = [&](unsigned x0, unsigned y0, unsigned x1, unsigned y1, unsigned u0, unsigned u1, unsigned z, unsigned r,
                             unsigned g, unsigned b) {
            ps2::gs::Vertex q[4]{};
            const unsigned xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1}, us[4] = {u0, u1, u1, u0}, vs[4] = {0, 0, 15, 15};
            for (int i = 0; i < 4; ++i) {
                q[i].x = xs[i] * 16;
                q[i].y = ys[i] * 16;
                q[i].u = us[i] * 16;
                q[i].v = vs[i] * 16;
                q[i].z = z;
                q[i].r = r;
                q[i].g = g;
                q[i].b = b;
                q[i].a = 128;
                q[i].q = 1;
            }
            const ps2::gs::Vertex t0[3] = {q[0], q[1], q[2]};
            const ps2::gs::Vertex t1[3] = {q[0], q[2], q[3]};
            ps2::gs::gpu::draw(state, t0, 3);
            ps2::gs::gpu::draw(state, t1, 3);
        };
        // 18 triangles in [2..14) x [2..14) at z=200 (pass z > 100), sampling left half of texture.
        for (int i = 0; i < 9; ++i) emit_quad(2, 2, 14, 14, 1, 6, 200, 128, 128, 128);
        // 18 triangles in [2..14) x [2..14) at z=150 (must fail HW depth test against z=200!).
        for (int i = 0; i < 9; ++i) emit_quad(2, 2, 14, 14, 1, 6, 150, 255, 0, 0);
        // 2 triangles in [18..30) x [2..14) at z=300 (pass z > 100), sampling right half with r=64 modulation.
        emit_quad(18, 2, 30, 14, 9, 14, 300, 64, 128, 128);
    }
    // Subsequent compute draws to verify RT -> VRAM coherency for both color and depth:
    // 1) Compute depth-tested sprite at z=180 over [4..10) x [4..10) must FAIL against HW-written z=200.
    {
        ps2::gs::State state{};
        state.prim = 6u;
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = 1ull << 16;
        ctx.zbuf = 4ull | (1ull << 24);
        ctx.test = (1u << 16) | (3u << 17); // ZTE=1, ZTST=GREATER.
        ctx.scissor = (31ull << 16) | (15ull << 48);
        ++ps2::gs::g_setup_generation;
        ps2::gs::Vertex v[2]{};
        v[0].x = 4 * 16;
        v[0].y = 4 * 16;
        v[1].x = 10 * 16;
        v[1].y = 10 * 16;
        v[1].z = 180;
        v[1].r = 255;
        v[1].a = 128;
        ps2::gs::gpu::draw(state, v, 2);
    }
    // 2) Compute alpha-blended sprite over [24..30) x [4..12) halves HW-rendered 0xc08020 -> 0x604010.
    {
        ps2::gs::State state{};
        state.prim = 6u | 0x40u; // Sprite, ABE=1.
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = 1ull << 16;
        ctx.zbuf = 1ull << 32;
        ctx.alpha = 0x44;
        ctx.scissor = (31ull << 16) | (15ull << 48);
        ++ps2::gs::g_setup_generation;
        ps2::gs::Vertex v[2]{};
        v[0].x = 24 * 16;
        v[0].y = 4 * 16;
        v[1].x = 30 * 16;
        v[1].y = 12 * 16;
        v[1].a = 64;
        ps2::gs::gpu::draw(state, v, 2);
    }
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "HW triangles readback");
    check(width == 32 * scale && height == 16 * scale, "HW triangles dimensions");
    const unsigned samples[][3] = {
        {0, 0, 0x302010u},  // Untouched background
        {6, 6, 0x60c0e0u},  // HW textured + HW depth + RT->VRAM depth sync to compute
        {20, 6, 0xc08020u}, // HW textured + modulate
        {26, 6, 0x604010u}, // RT->VRAM color sync to compute alpha blend
    };
    for (const auto &s : samples) {
        for (unsigned dy = 0; dy < scale; ++dy)
            for (unsigned dx = 0; dx < scale; ++dx) {
                const auto actual = output[(s[1] * scale + dy) * width + (s[0] * scale + dx)] & 0xffffffu;
                check(actual == s[2], "HW triangle rasterizer and RT-VRAM coherency remain exact");
            }
    }
}
void check_hw_direct_display(std::uint32_t scale) {
    fill_color(0x80302010u);
    {
        ps2::gs::State state{};
        state.prim = 3u | 8u; // Triangle, IIP=1, ABE=0.
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = 1ull << 16; // PSMCT32 at fbp=0, fbmsk=0.
        ctx.zbuf = 1ull << 32;  // ZMSK=1 (no depth writes).
        ctx.scissor = (31ull << 16) | (15ull << 48);
        ++ps2::gs::g_setup_generation;
        auto emit_quad = [&](unsigned x0, unsigned y0, unsigned x1, unsigned y1, unsigned r, unsigned g, unsigned b, unsigned a) {
            ps2::gs::Vertex q[4]{};
            const unsigned xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
            for (int i = 0; i < 4; ++i) {
                q[i].x = xs[i] * 16;
                q[i].y = ys[i] * 16;
                q[i].r = r;
                q[i].g = g;
                q[i].b = b;
                q[i].a = a;
                q[i].q = 1;
            }
            const ps2::gs::Vertex t0[3] = {q[0], q[1], q[2]};
            const ps2::gs::Vertex t1[3] = {q[0], q[2], q[3]};
            ps2::gs::gpu::draw(state, t0, 3);
            ps2::gs::gpu::draw(state, t1, 3);
        };
        // Start with 18 triangles sharing one setup, then change scissor and mask.
        for (int i = 0; i < 8; ++i) emit_quad(2, 2, 14, 14, 0x40, 0x80, 0xc0, 0x80);
        emit_quad(18, 2, 30, 14, 0xe0, 0x50, 0x20, 0x40);
        ctx.scissor = 4ull | (11ull << 16) | (1ull << 48);
        ++ps2::gs::g_setup_generation;
        emit_quad(0, 0, 32, 2, 0x11, 0x22, 0x33, 0x80);
        ctx.scissor = 8ull | (15ull << 16) | (1ull << 48);
        ctx.frame |= 0xffull << 32; // Preserve red from the previous run or background.
        ++ps2::gs::g_setup_generation;
        emit_quad(0, 0, 32, 2, 0x44, 0x55, 0x66, 0x80);
    }
    // Immediately call display_async() without any intervening compute draw or download:
    // this hits kHwDisplay directly from the resident HW color texture without rt_to_vram.
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    ps2::gs::gpu::display_async(color_source, output, width, height);
    ps2::gs::gpu::wait_idle();
    ps2::gs::gpu::service_recovery();
    bool halved = true;
    check(ps2::gs::gpu::take_ready_display(output, width, height, halved), "HW direct display_async readback");
    check(!halved, "HW direct display_async field mode");
    check(width == 32 * scale && height == 16 * scale, "HW direct display_async dimensions");
    check(output.size() == static_cast<std::size_t>(width) * height, "HW direct display_async pixel count");
    const unsigned samples[][3] = {
        {0, 0, 0xff302010u},  // Untouched background (alpha forced to 0xFF)
        {5, 1, 0xff332211u},  // First clipped run
        {9, 1, 0xff665511u},  // Both runs, red preserved
        {13, 1, 0xff665510u}, // Second run over background
        {17, 1, 0xff302010u}, // Outside both scissors
        {6, 6, 0xffc08040u},  // Left HW quad (alpha forced to 0xFF)
        {16, 6, 0xff302010u}, // Gap between quads
        {22, 6, 0xff2050e0u}, // Right HW quad (alpha 0x40 forced to 0xFF)
    };
    for (const auto &s : samples) {
        for (unsigned dy = 0; dy < scale; ++dy)
            for (unsigned dx = 0; dx < scale; ++dx)
                check(output[(s[1] * scale + dy) * width + (s[0] * scale + dx)] == s[2], "HW direct display_async exact RGBA pixels");
    }
    // Verify compact halved display_async + nonzero (dbx, dby) origin still hits kHwDisplay.
    const DisplaySource sub_halved{0, 1, ps2::gs::PSMCT32, 2, 2, 28, 12, true};
    bool compact = false;
    ps2::gs::gpu::display_async(sub_halved, output, width, height, &compact);
    ps2::gs::gpu::wait_idle();
    ps2::gs::gpu::service_recovery();
    check(ps2::gs::gpu::take_ready_display(output, width, height, halved, &compact), "HW direct halved compact readback");
    check(halved && compact, "HW direct halved compact flags");
    check(width == 28 * scale && height == 12 * scale, "HW direct halved compact dimensions");
    check(output.size() == static_cast<std::size_t>(width) * (6 * scale), "HW direct halved compact row count");
    for (unsigned dy = 0; dy < scale; ++dy)
        for (unsigned dx = 0; dx < scale; ++dx) {
            check(output[(2 * scale + dy) * width + (4 * scale + dx)] == 0xffc08040u, "HW direct halved compact left quad");
            check(output[(2 * scale + dy) * width + (14 * scale + dx)] == 0xff302010u, "HW direct halved compact gap");
            check(output[(2 * scale + dy) * width + (20 * scale + dx)] == 0xff2050e0u, "HW direct halved compact right quad");
        }
    // Verify synchronous halved display() (mode_h == 1 row doubling) from resident HW color texture.
    check(ps2::gs::gpu::display(sub_halved, output, width, height), "HW direct halved sync display");
    check(width == 28 * scale && height == 12 * scale, "HW direct halved sync dimensions");
    check(output.size() == static_cast<std::size_t>(width) * height, "HW direct halved sync pixel count");
    const std::uint32_t row_even = (2 * scale) * 2u;
    check(output[row_even * width + 4 * scale] == 0xffc08040u && output[(row_even + 1u) * width + 4 * scale] == 0xffc08040u,
          "HW direct halved sync row doubling left quad");
    check(output[row_even * width + 20 * scale] == 0xff2050e0u && output[(row_even + 1u) * width + 20 * scale] == 0xff2050e0u,
          "HW direct halved sync row doubling right quad");
    // Verify fb_dirty was kept intact across kHwDisplay so download() still exports HW RT to VRAM cleanly.
    std::vector<std::uint8_t> vram(ps2::gs::kMemorySize);
    const auto off = ps2::gs::address32(0, 1, 6, 6);
    ps2::gs::gpu::download(vram.data(), off, 4, off);
    std::uint32_t vram_word = 0;
    std::memcpy(&vram_word, vram.data() + off, 4);
    check(vram_word == 0x80c08040u, "HW direct display preserves fb_dirty for subsequent VRAM export");

    // Exercise !b.zte -> b.zte HW target reuse on the same (fbp, fbw, fpsm, zbp, zpsm):
    // Batch 1 activates HwTarget with ZTE=0; Batch 2 enables ZTE=1 and writes depth 0x00400000;
    // a subsequent compute depth-tested sprite verifies t.z_range was initialized and exported.
    {
        ps2::gs::State s_noz{};
        s_noz.prmodecont = s_noz.colclamp = 1;
        s_noz.prim = 3u | 8u;
        s_noz.ctx[0].frame = 1ull << 16;
        s_noz.ctx[0].zbuf = 4ull | (1ull << 24); // PSMZ24 at page 4 (non-overlapping with fbp=0)
        s_noz.ctx[0].scissor = (31ull << 16) | (15ull << 48);
        s_noz.ctx[0].test = 0; // ZTE=0
        ++ps2::gs::g_setup_generation;
        auto emit_z_quad = [&](ps2::gs::State &st, int x0, int y0, int x1, int y1, std::uint32_t z, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b, std::uint8_t a) {
            ps2::gs::Vertex q[4]{};
            const int xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
            for (int i = 0; i < 4; ++i) {
                q[i].x = xs[i] << 4;
                q[i].y = ys[i] << 4;
                q[i].z = z;
                q[i].r = r;
                q[i].g = g;
                q[i].b = b;
                q[i].a = a;
                q[i].q = 1;
            }
            const ps2::gs::Vertex t0[3] = {q[0], q[1], q[2]};
            const ps2::gs::Vertex t1[3] = {q[0], q[2], q[3]};
            ps2::gs::gpu::draw(st, t0, 3);
            ps2::gs::gpu::draw(st, t1, 3);
        };
        for (int i = 0; i < 8; ++i) emit_z_quad(s_noz, 0, 0, 32, 16, 0x00100000u, 0x10, 0x20, 0x30, 0x80);
        // Flush Batch 1 (!b.zte) via kHwDisplay so HwTarget is active with empty z_range.
        ps2::gs::gpu::display_async(color_source, output, width, height);
        ps2::gs::gpu::wait_idle();
        ps2::gs::gpu::service_recovery();
        check(ps2::gs::gpu::take_ready_display(output, width, height, halved), "HW !zte batch flush");

        ps2::gs::State s_z = s_noz;
        s_z.ctx[0].test = (1ull << 16) | (1ull << 17); // ZTE=1, ZTST=ALWAYS
        ++ps2::gs::g_setup_generation;
        for (int i = 0; i < 8; ++i) emit_z_quad(s_z, 2, 2, 14, 14, 0x00400000u, 0x20, 0xa0, 0x40, 0x80);
        // Compute depth-tested sprite at z=0x00200000 (must fail ZTST=GREATER against 0x00400000).
        ps2::gs::State s_comp = s_z;
        s_comp.prim = 6u;                                 // Sprite -> compute
        s_comp.ctx[0].test = (1ull << 16) | (3ull << 17); // ZTE=1, ZTST=GREATER
        ++ps2::gs::g_setup_generation;
        ps2::gs::Vertex sv[2]{};
        sv[0].x = 4 << 4;
        sv[0].y = 4 << 4;
        sv[1].x = 12 << 4;
        sv[1].y = 12 << 4;
        sv[1].z = 0x00200000u;
        sv[1].r = 0xff;
        sv[1].g = 0x00;
        sv[1].b = 0x00;
        sv[1].a = 0x80;
        ps2::gs::gpu::draw(s_comp, sv, 2);
        // Compute depth-tested sprite at z=0x00600000 (must pass ZTST=GREATER against 0x00400000).
        sv[0].x = 8 << 4;
        sv[0].y = 4 << 4;
        sv[1].x = 12 << 4;
        sv[1].y = 12 << 4;
        sv[1].z = 0x00600000u;
        sv[1].r = 0x00;
        sv[1].g = 0x00;
        sv[1].b = 0xff;
        sv[1].a = 0x80;
        ps2::gs::gpu::draw(s_comp, sv, 2);
        ps2::gs::gpu::download(vram.data(), 0, 8192, 0);
        std::uint32_t fail_px = 0, pass_px = 0;
        std::memcpy(&fail_px, vram.data() + ps2::gs::address32(0, 1, 6, 6), 4);
        std::memcpy(&pass_px, vram.data() + ps2::gs::address32(0, 1, 10, 6), 4);
        check(fail_px == 0x8040a020u, "HW !zte->zte transition exports depth to reject nearer compute sprite");
        check(pass_px == 0x80ff0000u, "HW !zte->zte transition exports depth to accept farther compute sprite");
    }
}

void check_hw_device_loss(std::uint32_t scale) {
    const DisplaySource color_source{0, 1, ps2::gs::PSMCT32, 0, 0, 32, 16, false};
    std::vector<std::uint32_t> bg(32 * 16, 0x80112233u);
    ps2::gs::State transfer{};
    transfer.bitbltbuf = 1ull << 48;
    transfer.trxreg = 32 | (16ull << 32);
    ps2::gs::gpu::image_begin(transfer);
    ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(bg.data()), bg.size() * 4);
    // Clear Z buffer at page 4 (PSMZ24) to 0x00100000.
    std::vector<std::uint32_t> zbg(32 * 16, 0x00100000u);
    transfer.bitbltbuf = (4ull << 32) | (1ull << 48) | (static_cast<std::uint64_t>(ps2::gs::PSMZ24) << 56);
    ps2::gs::gpu::image_begin(transfer);
    ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(zbg.data()), zbg.size() * 4);

    ps2::gs::State state{};
    state.prmodecont = state.colclamp = 1;
    state.prim = 3u | 8u;
    state.ctx[0].frame = 1ull << 16;
    state.ctx[0].zbuf = 4ull | (1ull << 24);
    state.ctx[0].scissor = (31ull << 16) | (15ull << 48);
    state.ctx[0].test = (1ull << 16) | (2ull << 17); // ZTE=1, ZTST=GEQUAL
    ++ps2::gs::g_setup_generation;
    auto emit_quad = [&](int x0, int y0, int x1, int y1, std::uint32_t z, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
        ps2::gs::Vertex q[4]{};
        const int xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
        for (int i = 0; i < 4; ++i) {
            q[i].x = xs[i] << 4;
            q[i].y = ys[i] << 4;
            q[i].z = z;
            q[i].r = r;
            q[i].g = g;
            q[i].b = b;
            q[i].a = a;
            q[i].q = 1;
        }
        const ps2::gs::Vertex t0[3] = {q[0], q[1], q[2]};
        const ps2::gs::Vertex t1[3] = {q[0], q[2], q[3]};
        ps2::gs::gpu::draw(state, t0, 3);
        ps2::gs::gpu::draw(state, t1, 3);
    };
    // Batch 1 (submitted via kHwDisplay): 18 opaque depth-tested triangles on left half,
    // leaving HwTarget active with fb_dirty=true and z_dirty=true (no kHwExport yet).
    EM_ASM({ window.qaHwLossPhase = 'beforeLoss'; });
    for (int i = 0; i < 9; ++i) emit_quad(2, 2, 14, 14, 0x00500000u, 0x44, 0x88, 0xcc, 0x80);
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    ps2::gs::gpu::display_async(color_source, output, width, height);
    ps2::gs::gpu::wait_idle();
    ps2::gs::gpu::service_recovery();
    bool halved = true;
    check(ps2::gs::gpu::take_ready_display(output, width, height, halved), "Pre-loss HW direct display_async");
    check(output[(6 * scale) * width + 6 * scale] == 0xffcc8844u, "Pre-loss HW left quad pixel");

    // Queue a pending second HW batch on the right half, then destroy the WebGPU device
    // while HwTarget is active, dirty, and has pending HW commands.
    for (int i = 0; i < 9; ++i) emit_quad(18, 2, 30, 14, 0x00600000u, 0xee, 0x55, 0x22, 0x80);
    EM_ASM({ window.qaLost = false; qaDevice.lost.then(() => { window.qaLost = true; }); qaDevice.destroy(); });
    for (unsigned i = 0; i < 200 && !EM_ASM_INT({ return !!window.qaLost; }); ++i) emscripten_sleep(10);
    check(EM_ASM_INT({ return !!window.qaLost; }), "HW device loss notification");

    // 1. Direct HW display after recovery must show both the replayed left quad and pending right quad.
    EM_ASM({ window.qaHwLossPhase = 'recoveredDisplay'; });
    ps2::gs::gpu::display_async(color_source, output, width, height);
    ps2::gs::gpu::wait_idle();
    ps2::gs::gpu::service_recovery();
    check(ps2::gs::gpu::take_ready_display(output, width, height, halved), "Post-loss HW direct display_async");
    check(output[(0 * scale) * width + 0 * scale] == 0xff112233u, "Post-loss HW background pixel");
    check(output[(6 * scale) * width + 6 * scale] == 0xffcc8844u, "Post-loss replayed HW left quad pixel");
    check(output[(6 * scale) * width + 22 * scale] == 0xff2255eeu, "Post-loss pending HW right quad pixel");

    // 2. HW -> compute depth transition after recovery: must export recovered dirty HW depth to VRAM.
    EM_ASM({ window.qaHwLossPhase = 'computeTransition'; });
    ps2::gs::State comp = state;
    comp.prim = 6u;                                 // Sprite -> compute
    comp.ctx[0].test = (1ull << 16) | (3ull << 17); // ZTE=1, ZTST=GREATER
    ++ps2::gs::g_setup_generation;
    ps2::gs::Vertex sv[2]{};
    // Lower Z (0x00300000 < 0x00500000) must be rejected on left quad.
    sv[0].x = 4 << 4;
    sv[0].y = 4 << 4;
    sv[1].x = 8 << 4;
    sv[1].y = 8 << 4;
    sv[1].z = 0x00300000u;
    sv[1].r = 0xff;
    sv[1].g = 0x00;
    sv[1].b = 0x00;
    sv[1].a = 0x80;
    ps2::gs::gpu::draw(comp, sv, 2);
    // Higher Z (0x00700000 > 0x00600000) must pass on right quad.
    sv[0].x = 20 << 4;
    sv[0].y = 4 << 4;
    sv[1].x = 24 << 4;
    sv[1].y = 8 << 4;
    sv[1].z = 0x00700000u;
    sv[1].r = 0x10;
    sv[1].g = 0xf0;
    sv[1].b = 0x30;
    sv[1].a = 0x80;
    ps2::gs::gpu::draw(comp, sv, 2);

    // 3. Synchronous VRAM download after recovery + compute transition.
    std::vector<std::uint8_t> vram(ps2::gs::kMemorySize);
    ps2::gs::gpu::download(vram.data(), 0, 8192, 0);
    std::uint32_t left_px = 0, right_comp_px = 0, right_hw_px = 0;
    std::memcpy(&left_px, vram.data() + ps2::gs::address32(0, 1, 6, 6), 4);
    std::memcpy(&right_comp_px, vram.data() + ps2::gs::address32(0, 1, 22, 6), 4);
    std::memcpy(&right_hw_px, vram.data() + ps2::gs::address32(0, 1, 28, 10), 4);
    check(left_px == 0x80cc8844u, "Post-loss VRAM preserves replayed HW color and rejects nearer compute sprite");
    check(right_comp_px == 0x8030f010u, "Post-loss compute sprite passes farther depth over recovered HW RT");
    check(right_hw_px == 0x802255eeu, "Post-loss VRAM preserves pending HW right quad outside compute sprite");
    EM_ASM({ window.qaHwLossPhase = null; });
}

void check_hw_fix_blends_and_dirty_export(std::uint32_t scale) {
    // Background: R=0x20, G=0x40, B=0x80, A=0x80 (ABGR word 0x80804020).
    fill_color(0x80804020u);
    {
        ps2::gs::State state{};
        state.prim = 3u | 8u | 0x40u; // Triangle, IIP=1, ABE=1.
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = 1ull << 16; // PSMCT32 at fbp=0, fbmsk=0.
        ctx.zbuf = 1ull << 32;  // ZMSK=1.
        auto emit_quad = [&](int x0, int y0, int x1, int y1, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
            ps2::gs::Vertex q[4]{};
            const int xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
            for (int i = 0; i < 4; ++i) {
                q[i].x = xs[i] << 4;
                q[i].y = ys[i] << 4;
                q[i].r = r;
                q[i].g = g;
                q[i].b = b;
                q[i].a = a;
                q[i].q = 1;
            }
            const ps2::gs::Vertex t0[3] = {q[0], q[1], q[2]};
            const ps2::gs::Vertex t1[3] = {q[0], q[2], q[3]};
            ps2::gs::gpu::draw(state, t0, 3);
            ps2::gs::gpu::draw(state, t1, 3);
        };
        auto set_alpha = [&](std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t fix, std::uint64_t sx0,
                             std::uint64_t sx1) {
            ctx.alpha = a | (b << 2) | (c << 4) | (d << 6) | (fix << 32);
            ctx.scissor = sx0 | (sx1 << 16) | (15ull << 48);
            ++ps2::gs::g_setup_generation;
        };
        // Emit >= 16 triangles in one batch with non-zero scissor origin (x >= 8) to exercise
        // HW FIX blend pipelines and dirty-rect kHwExport. Keep test row y=6 blended once.
        // 1. bm=1: (Cs - Cd) * 0x40/128 + Cd => (0xA0,0x80,0x40) over (0x20,0x40,0x80) = (0x60,0x60,0x60)
        set_alpha(0, 1, 2, 1, 0x40, 8, 12);
        emit_quad(8, 4, 12, 12, 0xA0, 0x80, 0x40, 0x55);
        for (int i = 0; i < 7; ++i) emit_quad(8, 0, 10, 2, 0xA0, 0x80, 0x40, 0x55);
        // 2. bm=1 reversed: (Cd - Cs) * 0x40/128 + Cs => same (0x60,0x60,0x60)
        set_alpha(1, 0, 2, 0, 0x40, 13, 17);
        emit_quad(13, 4, 17, 12, 0xA0, 0x80, 0x40, 0x66);
        // 3. bm=2: Cs * 0x40/128 + Cd => (0x40*0.5+0x20, 0x40*0.5+0x40, 0x80*0.5+0x80) = (0x40,0x60,0xC0)
        set_alpha(0, 2, 2, 1, 0x40, 18, 22);
        emit_quad(18, 4, 22, 12, 0x40, 0x40, 0x80, 0x77);
        // 4. bm=3: Cd - Cs * 0x40/128 => (0x20-0x10, 0x40-0x20, 0x80-0x40) = (0x10,0x20,0x40)
        set_alpha(2, 0, 2, 1, 0x40, 23, 26);
        emit_quad(23, 4, 26, 12, 0x20, 0x40, 0x80, 0x44);
        // 5. bm=4: Cs * 0x40/128 => (0x50,0x40,0x20)
        set_alpha(0, 2, 2, 2, 0x40, 27, 30);
        emit_quad(27, 4, 30, 12, 0xA0, 0x80, 0x40, 0x33);
    }
    // Force dirty-rect kHwExport to VRAM via download().
    std::vector<std::uint8_t> vram(ps2::gs::kMemorySize);
    ps2::gs::gpu::download(vram.data(), 0, 8192, 0);
    // Also verify scaled output via display() (reuses exported VRAM cleanly).
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "HW FIX blend display");
    auto near = [](std::uint32_t actual, std::uint32_t expected) {
        for (int s = 0; s < 32; s += 8) {
            const int a = static_cast<int>((actual >> s) & 0xFFu);
            const int e = static_cast<int>((expected >> s) & 0xFFu);
            if (std::abs(a - e) > 1) return false;
        }
        return true;
    };
    const struct {
        unsigned x, y;
        std::uint32_t abgr;
        const char *label;
    } samples[] = {
        {2, 6, 0x80804020u, "Untouched background outside dirty-rect kHwExport"}, {10, 6, 0x55606060u, "HW FIX blend mode 1 (Cs-Cd)*f+Cd"},
        {15, 6, 0x66606060u, "HW FIX blend mode 1 reversed (Cd-Cs)*f+Cs"},        {20, 6, 0x77C06040u, "HW FIX blend mode 2 Cs*f+Cd"},
        {24, 6, 0x44402010u, "HW FIX blend mode 3 Cd-Cs*f (ReverseSubtract)"},    {28, 6, 0x33204050u, "HW FIX blend mode 4 Cs*f"},
    };
    for (const auto &s : samples) {
        std::uint32_t vpx = 0;
        std::memcpy(&vpx, vram.data() + ps2::gs::address32(0, 1, s.x, s.y), 4);
        check(near(vpx, s.abgr), s.label);
        for (unsigned dy = 0; dy < scale; ++dy)
            for (unsigned dx = 0; dx < scale; ++dx) {
                const auto dpx = output[(s.y * scale + dy) * width + (s.x * scale + dx)] & 0xFFFFFFu;
                check(near(dpx, s.abgr & 0xFFFFFFu), s.label);
            }
    }
}

void check_hw_as_blends(std::uint32_t scale) {
    // Background: R=0x20, G=0x40, B=0x80, A=0x80 (ABGR word 0x80804020).
    fill_color(0x80804020u);
    {
        ps2::gs::State state{};
        state.prim = 3u | 8u | 0x40u; // Triangle, IIP=1, ABE=1.
        state.prmodecont = state.colclamp = 1;
        auto &ctx = state.ctx[0];
        ctx.frame = 1ull << 16; // PSMCT32 at fbp=0, fbmsk=0.
        ctx.zbuf = 1ull << 32;  // ZMSK=1.
        auto emit_quad = [&](int x0, int y0, int x1, int y1, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
            ps2::gs::Vertex q[4]{};
            const int xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
            for (int i = 0; i < 4; ++i) {
                q[i].x = xs[i] << 4;
                q[i].y = ys[i] << 4;
                q[i].r = r;
                q[i].g = g;
                q[i].b = b;
                q[i].a = a;
                q[i].q = 1;
            }
            const ps2::gs::Vertex t0[3] = {q[0], q[1], q[2]};
            const ps2::gs::Vertex t1[3] = {q[0], q[2], q[3]};
            ps2::gs::gpu::draw(state, t0, 3);
            ps2::gs::gpu::draw(state, t1, 3);
        };
        auto set_mode = [&](std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d, std::uint64_t fix, std::uint64_t fbmsk,
                            std::uint64_t test, std::uint64_t zbuf, std::uint64_t sx0, std::uint64_t sx1) {
            ctx.alpha = a | (b << 2) | (c << 4) | (d << 6) | (fix << 32);
            ctx.frame = (1ull << 16) | (fbmsk << 32);
            ctx.test = test;
            ctx.zbuf = zbuf;
            ctx.scissor = sx0 | (sx1 << 16) | (15ull << 48);
            ++ps2::gs::g_setup_generation;
        };
        // 1. bm=0 degenerate (2,2,2,0,fix=0) + ATE=1, ATST=ALWAYS(1), AFAIL=FB_ONLY(1), ZMSK=0
        set_mode(2, 2, 2, 0, 0, 0, 1ull | (1ull << 1) | (1ull << 12), 0, 4, 8);
        emit_quad(4, 4, 8, 12, 0xB0, 0x70, 0x30, 0x44);
        for (int i = 0; i < 7; ++i) emit_quad(4, 0, 6, 2, 0xB0, 0x70, 0x30, 0x44);
        // 2. bm=5 As add (0,2,0,1) with As=0xC0 (>128, exact shader premul)
        set_mode(0, 2, 0, 1, 0, 0, 0, 1ull << 32, 9, 13);
        emit_quad(9, 4, 13, 12, 0x40, 0x20, 0x60, 0xC0);
        // 3. bm=6 As rev-sub (1,0,0,2) with alpha masked (fbmsk=0xFF000000)
        set_mode(1, 0, 0, 2, 0, 0xFF000000ull, 0, 1ull << 32, 14, 18);
        emit_quad(14, 4, 18, 12, 0x10, 0x20, 0x40, 0x40);
        // 4. bm=7 As lerp (0,1,0,1) with aWrite (dual-source when available, compute fallback otherwise)
        set_mode(0, 1, 0, 1, 0, 0, 0, 1ull << 32, 19, 23);
        emit_quad(19, 4, 23, 12, 0xA0, 0x80, 0x40, 0x40);
        // 5. bm=8 As lerp reversed (1,0,0,0) with As=0x20 and aWrite
        set_mode(1, 0, 0, 0, 0, 0, 0, 1ull << 32, 24, 28);
        emit_quad(24, 4, 28, 12, 0xA0, 0x80, 0x40, 0x20);
    }
    std::vector<std::uint8_t> vram(ps2::gs::kMemorySize);
    ps2::gs::gpu::download(vram.data(), 0, 8192, 0);
    std::vector<std::uint32_t> output;
    std::uint32_t width = 0, height = 0;
    check(ps2::gs::gpu::display(color_source, output, width, height), "HW As blend display");
    auto near = [](std::uint32_t actual, std::uint32_t expected) {
        for (int s = 0; s < 32; s += 8) {
            const int a = static_cast<int>((actual >> s) & 0xFFu);
            const int e = static_cast<int>((expected >> s) & 0xFFu);
            if (std::abs(a - e) > 1) return false;
        }
        return true;
    };
    const struct {
        unsigned x, y;
        std::uint32_t abgr;
        const char *label;
    } samples[] = {
        {1, 6, 0x80804020u, "Untouched background outside HW As blends"},
        {6, 6, 0x443070B0u, "HW degenerate (2,2,2,0) + ATST=ALWAYS opaque"},
        {11, 6, 0xC0FF7080u, "HW As add bm=5 with As=0xC0 (>128)"},
        {16, 6, 0x80201008u, "HW As rev-sub bm=6 with alpha masked"},
        {21, 6, 0x40606060u, "HW As lerp bm=7 with aWrite"},
        {26, 6, 0x20507080u, "HW As lerp rev bm=8 with As=0x20 and aWrite"},
    };
    for (const auto &s : samples) {
        std::uint32_t vpx = 0;
        std::memcpy(&vpx, vram.data() + ps2::gs::address32(0, 1, s.x, s.y), 4);
        check(near(vpx, s.abgr), s.label);
        for (unsigned dy = 0; dy < scale; ++dy)
            for (unsigned dx = 0; dx < scale; ++dx) {
                const auto dpx = output[(s.y * scale + dy) * width + (s.x * scale + dx)] & 0xFFFFFFu;
                check(near(dpx, s.abgr & 0xFFFFFFu), s.label);
            }
    }
}

} // namespace
int main() {
    const bool loss = EM_ASM_INT({ return !!window.qaTestDeviceLoss; });
    const bool hw_loss = EM_ASM_INT({ return !!window.qaTestHwDeviceLoss; });
    const bool texture_loss = EM_ASM_INT({ return !!window.qaTestTextureLoss; });
    if (loss || hw_loss || texture_loss) EM_ASM({ Module.transferFrame = function(){}; });
    ps2::gs::init();
    check(ps2::gs::gpu::mode() == ps2::gs::gpu::Mode::primary, "Actual GS GPU initialization");
    const std::uint32_t scale = std::getenv("PS2_SCALE") ? std::atoi(std::getenv("PS2_SCALE")) : 1;
    std::vector<std::uint32_t> input, output;
    std::uint32_t width = 0, height = 0, received = 0, pixels = 0, hash = 2166136261u;
    auto verify = [&] {
        check(!output.empty(), "Nonempty readback");
        const auto seed = output[0] & 255u;
        check(seed == received + 1 && seed <= 64, "Every asynchronous frame remains ordered and distinct");
        const auto src = source(seed);
        check(width == src.width * scale && height == src.height * scale, "Resized readback dimensions");
        check(output.size() == static_cast<std::size_t>(width) * height, "Readback pixel count");
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < width; ++x) {
                const auto value = output[y * width + x];
                check(value == pixel(seed, (y / scale) * src.width + x / scale), "Display shader pixels and readback copy ordering");
                hash = (hash ^ value) * 16777619u;
                ++pixels;
            }
        ++received;
    };
    for (std::uint32_t seed = 1; seed <= 64; ++seed) {
        const auto src = source(seed);
        input.resize(src.width * src.height);
        for (std::uint32_t i = 0; i < input.size(); ++i) input[i] = pixel(seed, i);
        ps2::gs::State state{};
        state.bitbltbuf = static_cast<std::uint64_t>(src.fbw) << 48;
        state.trxreg = src.width | (static_cast<std::uint64_t>(src.height) << 32);
        ps2::gs::gpu::image_begin(state);
        ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
        if (ps2::gs::gpu::display_async(src, output, width, height)) verify();
        if (seed == 32) {
            // Drain between requests, then resume the regular sequence.
            ps2::gs::gpu::wait_idle();
            ps2::gs::gpu::service_recovery();
            bool halved = !src.halved;
            check(ps2::gs::gpu::take_ready_display(output, width, height, halved), "Completed readback available between requests");
            check(halved == src.halved, "Readback retains its field mode");
            verify();
            check(!ps2::gs::gpu::take_ready_display(output, width, height, halved), "Readback cannot be consumed twice");
        }
    }
    if (ps2::gs::gpu::display_async(source(64), output, width, height)) verify();
    check(received == 64, "All requested frames returned");
    check(ps2::gs::gpu::display(source(64), output, width, height), "Synchronous display readback");
    const auto syncsrc = source(64);
    check(width == syncsrc.width * scale && height == syncsrc.height * scale, "Synchronous dimensions");
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x)
            check(output[y * width + x] == pixel(64, (y / scale) * syncsrc.width + x / scale), "Synchronous pixels");
    const auto offset = ps2::gs::address32(0, 2, 64, 40);
    check(offset >= 8192, "Exercise a nonzero source-copy offset");
    std::vector<std::uint8_t> memory(ps2::gs::kMemorySize);
    ps2::gs::gpu::download(memory.data(), offset, 4, offset);
    for (const auto x : {64u, 80u, 127u}) {
        std::uint32_t value = 0;
        std::memcpy(&value, memory.data() + ps2::gs::address32(0, 2, x, 40), 4);
        check(value == pixel(63, 40 * 128 + x), "Nonzero-offset synchronous VRAM readback");
    }
    if (loss) {
        // Force a checkpoint with unique uploads, then change only a corner
        // and the palette. Restoring just the checkpoint or just the log fails.
        const DisplaySource src{0, 8, ps2::gs::PSMCT32, 0, 0, 512, 256, false};
        input.resize(src.width * src.height);
        ps2::gs::State transfer{};
        transfer.bitbltbuf = static_cast<std::uint64_t>(src.fbw) << 48;
        transfer.trxreg = src.width | (static_cast<std::uint64_t>(src.height) << 32);
        const auto write_marker = [](unsigned page, std::uint32_t color) {
            ps2::gs::State marker{};
            marker.bitbltbuf = (static_cast<std::uint64_t>(page) << 32) | (1ull << 48);
            marker.trxreg = 1 | (1ull << 32);
            ps2::gs::gpu::image_begin(marker);
            ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(&color), sizeof color);
        };
        write_marker(0x2800, 0x12345678u);
        for (unsigned i = 0; i < 80; ++i) {
            if (i == 36) {
                // This range crosses the VRAM address wrap. Later checkpoints
                // must preserve it and the earlier, untouched marker.
                write_marker(0x3FF0, 0xFEDCBA98u);
            }
            std::fill(input.begin(), input.end(), 0xff000000u | i);
            ps2::gs::gpu::image_begin(transfer);
            ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
            ps2::gs::gpu::display_async(src, output, width, height);
        }
        // Reuse more than one cache ring of earlier uploads and check
        // each result on the GPU, including the first entry after wrap.
        for (unsigned i = 0; i < 10; ++i) {
            const auto color = 0xff000000u | i;
            std::fill(input.begin(), input.end(), color);
            ps2::gs::gpu::image_begin(transfer);
            ps2::gs::gpu::image_data(reinterpret_cast<const std::uint8_t *>(input.data()), input.size() * 4);
            check(ps2::gs::gpu::display(src, output, width, height), "Wrapped cache display");
            check(output.front() == color && output.back() == color, "Wrapped cache pixels");
        }
        for (unsigned i = 0; i < 3; ++i) {
            fill_color(0x80808080u + i);
            fill_color(0x80808080u + i);
        }
        ps2::gs::gpu::load_clut(0, 0);
        std::vector<std::uint32_t> before, after, palette, restored;
        std::uint32_t old_scale, new_scale;
        ps2::gs::gpu::read_state(before, old_scale, palette);
        check(!before.empty() && before.front() == 0x80808082u, "Adjacent cache uploads preserve order");
        check(before[(0x2800 * 256) / 4] == 0x12345678u, "Untouched marker in checkpoint");
        check(before[(0x3FF0 * 256) / 4] == 0xFEDCBA98u, "Marker near VRAM wrap in partial checkpoint");
        EM_ASM({ qaDevice.lost.then(() => { window.qaLost = true; }); qaDevice.destroy(); });
        if (!EM_ASM_INT({ return !!window.qaDelayedLoss; })) {
            for (unsigned i = 0; i < 200 && !EM_ASM_INT({ return !!window.qaLost; }); ++i) emscripten_sleep(10);
            check(EM_ASM_INT({ return !!window.qaLost; }), "Compute device loss notification");
            ps2::gs::gpu::display_async(src, output, width, height);
        }
        ps2::gs::gpu::read_state(after, new_scale, restored);
        check(before == after && old_scale == new_scale, "Compute recovery restores every VRAM word");
        check(palette == restored, "Compute recovery restores the active palette");
    }
    unsigned failed_readback_cases = 0;
    if (EM_ASM_INT({ return !!window.qaTestReadFailures; })) {
        EM_ASM({ qaProbe.failNextRead = true; });
        check(!ps2::gs::gpu::display(syncsrc, output, width, height), "Failed synchronous readback is rejected");
        check(ps2::gs::gpu::display(syncsrc, output, width, height), "Synchronous readback recovers");
        ++failed_readback_cases;
        EM_ASM({ qaProbe.failNextRead = true; });
        check(!ps2::gs::gpu::display_async(syncsrc, output, width, height), "Failed asynchronous readback is rejected");
        check(ps2::gs::gpu::display_async(syncsrc, output, width, height), "Asynchronous readback recovers");
        ++failed_readback_cases;
        check(width == syncsrc.width * scale && height == syncsrc.height * scale, "Recovered readback dimensions");
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < width; ++x)
                check(output[y * width + x] == pixel(64, (y / scale) * syncsrc.width + x / scale), "Recovered readback pixels");
    }
    if (texture_loss) check_texture_overwrite(true);
    check_constant_alpha(scale);
    check_varying_color(scale);
    check_varying_line_color(scale);
    unsigned coverage_pixels = 0;
    for (bool reversed : {false, true}) {
        coverage_pixels += check_triangle_coverage(scale, false, reversed);
        coverage_pixels += check_triangle_coverage(scale, true, reversed);
        coverage_pixels += check_triangle_coverage(scale, true, reversed, true);
    }
    check_fade_and_modulation(scale);
    if (scale == 1) check_sprite_feedback();
    check_disjoint_setups(scale);
    check_dense_coverage(scale);
    if (scale == 1) check_palette_chain();
    check_decoded_textures(scale);
    if (scale == 1 && !texture_loss) check_texture_overwrite(false);
    check_alpha_modes(scale);
    check_clipped_depth(scale);
    check_hw_triangles(scale);
    check_hw_direct_display(scale);
    check_hw_fix_blends_and_dirty_export(scale);
    check_hw_as_blends(scale);
    if (hw_loss) check_hw_device_loss(scale);
    ps2::gs::gpu::wait_idle();
    EM_ASM({window.qaProbe.result=({passed:true,frames:$0,pixels:$1,hash:$2>>>0,scale:$3,synchronous:true,nonzeroSourceOffset:$4,modulationCases:4,fadeCases:3,constantAlphaCases:1,varyingColorCases:3,varyingLineCases:3,failedReadbackCases:$5,disjointSetupSamples:6,coveragePixels:$6,combinedFadeTint:true,decodedTextureCases:5});},received,pixels,hash,scale,offset,failed_readback_cases,coverage_pixels);
    return 0;
}
