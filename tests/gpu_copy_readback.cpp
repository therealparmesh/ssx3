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
        {0, 0, 0x302010u},   // Untouched background
        {6, 6, 0x60c0e0u},   // HW textured + HW depth + RT->VRAM depth sync to compute
        {20, 6, 0xc08020u},  // HW textured + modulate
        {26, 6, 0x604010u},  // RT->VRAM color sync to compute alpha blend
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
        // 18 opaque triangles (>= 16) in one batch hitting HW render pipeline.
        for (int i = 0; i < 8; ++i) emit_quad(2, 2, 14, 14, 0x40, 0x80, 0xc0, 0x80);
        emit_quad(18, 2, 30, 14, 0xe0, 0x50, 0x20, 0x40);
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
        {6, 6, 0xffc08040u},  // Left HW quad (alpha forced to 0xFF)
        {16, 6, 0xff302010u}, // Gap between quads
        {22, 6, 0xff2050e0u}, // Right HW quad (alpha 0x40 forced to 0xFF)
    };
    for (const auto &s : samples) {
        for (unsigned dy = 0; dy < scale; ++dy)
            for (unsigned dx = 0; dx < scale; ++dx)
                check(output[(s[1] * scale + dy) * width + (s[0] * scale + dx)] == s[2],
                      "HW direct display_async exact RGBA pixels");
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
}

} // namespace
int main() {
    const bool loss = EM_ASM_INT({ return !!window.qaTestDeviceLoss; });
    if (loss) EM_ASM({ Module.transferFrame = function(){}; });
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
    check_disjoint_setups(scale);
    check_decoded_textures(scale);
    check_alpha_modes(scale);
    check_clipped_depth(scale);
    check_hw_triangles(scale);
    check_hw_direct_display(scale);
    ps2::gs::gpu::wait_idle();
    EM_ASM({window.qaProbe.result=({passed:true,frames:$0,pixels:$1,hash:$2>>>0,scale:$3,synchronous:true,nonzeroSourceOffset:$4,modulationCases:4,fadeCases:3,constantAlphaCases:1,varyingColorCases:3,varyingLineCases:3,failedReadbackCases:$5,disjointSetupSamples:6,coveragePixels:$6,combinedFadeTint:true,decodedTextureCases:5});},received,pixels,hash,scale,offset,failed_readback_cases,coverage_pixels);
    return 0;
}
