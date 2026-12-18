#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#endif

namespace ps2::ipu::detail {
// The basis is stored by frequency, then output position. Each SIMD lane is
// an independent scalar output; additions retain the original frequency order.
inline void inverse_dct(const int *in, std::int16_t *out, const double (&basis)[8][8]) {
    alignas(16) double rows[8][8];
    unsigned active[8], count = 0;
#ifdef __wasm_simd128__
    for (int v = 0; v < 8; ++v) {
        if (!wasm_v128_any_true(wasm_v128_or(wasm_v128_load(in + v * 8), wasm_v128_load(in + v * 8 + 4)))) continue;
        active[count++] = static_cast<unsigned>(v);
        v128_t s0 = wasm_f64x2_splat(0), s1 = s0, s2 = s0, s3 = s0;
        const int *src = in + v * 8;
        for (int u = 0; u < 8; ++u) {
            const int c = src[u];
            if (!c) continue;
            const v128_t vc = wasm_f64x2_splat(static_cast<double>(c));
            const double *b = basis[u];
            s0 = wasm_f64x2_add(s0, wasm_f64x2_mul(wasm_v128_load(b), vc));
            s1 = wasm_f64x2_add(s1, wasm_f64x2_mul(wasm_v128_load(b + 2), vc));
            s2 = wasm_f64x2_add(s2, wasm_f64x2_mul(wasm_v128_load(b + 4), vc));
            s3 = wasm_f64x2_add(s3, wasm_f64x2_mul(wasm_v128_load(b + 6), vc));
        }
        wasm_v128_store(rows[v], s0);
        wasm_v128_store(rows[v] + 2, s1);
        wasm_v128_store(rows[v] + 4, s2);
        wasm_v128_store(rows[v] + 6, s3);
    }
    if (!count) {
        std::fill(out, out + 64, 0);
        return;
    }
    if (count == 1 && active[0] == 0 && !wasm_v128_any_true(wasm_v128_or(wasm_v128_load(in + 4), wasm_i32x4_replace_lane(wasm_v128_load(in), 0, 0)))) {
        const double dc = basis[0][0] * (basis[0][0] * static_cast<double>(in[0]));
        const std::int16_t val = static_cast<std::int16_t>(std::clamp(static_cast<int>(std::floor(dc + 0.5)), -256, 255));
        const v128_t v = wasm_i16x8_splat(val);
        for (int y = 0; y < 8; ++y) wasm_v128_store(out + y * 8, v);
        return;
    }
    const v128_t half = wasm_f64x2_splat(0.5), lo = wasm_f64x2_splat(-256), hi = wasm_f64x2_splat(255);
    const auto pack2 = [&](v128_t s) {
        return wasm_i32x4_trunc_sat_f64x2_zero(wasm_f64x2_min(wasm_f64x2_max(wasm_f64x2_floor(wasm_f64x2_add(s, half)), lo), hi));
    };
    for (int y = 0; y < 8; ++y) {
        v128_t s0 = wasm_f64x2_splat(0), s1 = s0, s2 = s0, s3 = s0;
        for (unsigned i = 0; i < count; ++i) {
            const unsigned v = active[i];
            const v128_t bv = wasm_f64x2_splat(basis[v][y]);
            const double *r = rows[v];
            s0 = wasm_f64x2_add(s0, wasm_f64x2_mul(bv, wasm_v128_load(r)));
            s1 = wasm_f64x2_add(s1, wasm_f64x2_mul(bv, wasm_v128_load(r + 2)));
            s2 = wasm_f64x2_add(s2, wasm_f64x2_mul(bv, wasm_v128_load(r + 4)));
            s3 = wasm_f64x2_add(s3, wasm_f64x2_mul(bv, wasm_v128_load(r + 6)));
        }
        const v128_t w01 = wasm_i32x4_shuffle(pack2(s0), pack2(s1), 0, 1, 4, 5);
        const v128_t w23 = wasm_i32x4_shuffle(pack2(s2), pack2(s3), 0, 1, 4, 5);
        wasm_v128_store(out + y * 8, wasm_i16x8_narrow_i32x4(w01, w23));
    }
#else
    for (int v = 0; v < 8; ++v) {
        bool nonzero = false;
        for (int u = 0; u < 8; ++u) nonzero |= in[v * 8 + u] != 0;
        if (!nonzero) continue;
        active[count++] = static_cast<unsigned>(v);
        double s[8] = {};
        for (int u = 0; u < 8; ++u) {
            const int c = in[v * 8 + u];
            if (!c) continue;
            for (int x = 0; x < 8; ++x) s[x] += basis[u][x] * c;
        }
        for (int x = 0; x < 8; ++x) rows[v][x] = s[x];
    }
    if (!count) {
        std::fill(out, out + 64, 0);
        return;
    }
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            double sum = 0;
            for (unsigned i = 0; i < count; ++i) {
                const unsigned v = active[i];
                sum += basis[v][y] * rows[v][x];
            }
            out[y * 8 + x] = static_cast<std::int16_t>(std::clamp(static_cast<int>(std::floor(sum + 0.5)), -256, 255));
        }
#endif
}
} // namespace ps2::ipu::detail
