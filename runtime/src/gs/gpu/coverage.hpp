#pragma once

#include <algorithm>
#include <cstdint>

namespace ps2::gs::gpu {

// On a one-to-one clamped sprite, the last covered pixel also has the
// highest texture coordinate. Positions and UVs are exact multiples of
// 1/16. Reserve another 1/16 for f32 interpolation error, plus half a
// texel for the high bilinear tap (floor(u - 0.5) + 1).
inline int copy_texel_max(float origin, float span, int last, int uv0, int uv1, int extent, bool linear) {
    if (uv1 - uv0 != span * 16.0f || span == 0.0f) return -1;
    const int uv = uv0 + last * 16 - static_cast<int>(origin * 16.0f);
    return std::clamp((uv + (linear ? 8 : 0) + 1) >> 4, 0, extent - 1);
}

// Test small native-resolution triangles on the same 12.4 sample grid as
// gs.wgsl. The caller clips the box to the vertex extrema and scissor.
// Outside this span, f32 edge products may round, so defer to the shader.
template <class Vertex> inline bool covers_sample(const Vertex *v, bool reversed, int x, int y, int width, int height) {
    const auto &a = v[0], &b = v[reversed ? 2 : 1], &c = v[reversed ? 1 : 2];
    const int ax = int(a.x) - x, ay = int(a.y) - y;
    const int bx = int(b.x) - x, by = int(b.y) - y;
    const int cx = int(c.x) - x, cy = int(c.y) - y;
    // Include the far corner in the bound. Each product is then smaller
    // than 2^24 and its sign comparison agrees with the GPU, even on ties.
    const auto large = [](int d, int n) { return d < 16 * (n - 1) - 4095 || d > 4095; };
    if (large(ax, width) || large(bx, width) || large(cx, width) || large(ay, height) || large(by, height) || large(cy, height))
        return true;
    const auto edge = [](int u, int v, int s, int t) { return u * t - v * s - int(v < t || (v == t && u > s)); };
    int ab = edge(ax, ay, bx, by), bc = edge(bx, by, cx, cy), ca = edge(cx, cy, ax, ay);
    for (int j = 0; j < height; ++j) {
        int e0 = ab, e1 = bc, e2 = ca;
        for (int i = 0; i < width; ++i) {
            if ((e0 | e1 | e2) >= 0) return true;
            e0 += 16 * (ay - by);
            e1 += 16 * (by - cy);
            e2 += 16 * (cy - ay);
        }
        ab += 16 * (bx - ax);
        bc += 16 * (cx - bx);
        ca += 16 * (ax - cx);
    }
    return false;
}

} // namespace ps2::gs::gpu
