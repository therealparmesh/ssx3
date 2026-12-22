#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#endif

namespace ps2::audio {

// Streaming stereo conversion for small clock corrections around 48 kHz.
// The 56-tap Kaiser-windowed sinc (beta 7.5, 128 phases, single coefficient
// table ~28 KiB L1-resident) retains the audible passband and rejects
// frequencies above the lowest supported output Nyquist frequency. No heap
// allocation, growing queue, or accumulating floating-point time coordinate.
class RateConverter {
  public:
    static constexpr double kMinimumRatio = 0.995;
    static constexpr double kMaximumRatio = 1.005;
    static constexpr std::size_t kTaps = 56, kPhases = 128, kHistory = 128;
    static constexpr std::size_t kLookahead = kTaps / 2;
    static_assert((kHistory & (kHistory - 1)) == 0 && kHistory > kTaps);
    static_assert(kTaps % 8 == 0);

    static void prepare() { (void)tables(); }

    static constexpr std::size_t max_output_frames(std::size_t input) {
        if (!input) return 0;
        const auto extra = input / 200 + (input % 200 != 0);
        const auto limit = std::numeric_limits<std::size_t>::max();
        return input > limit - extra - 1 ? limit : input + extra + 1;
    }

    // Ratio is output frames per input frame. Invalid arguments consume
    // nothing. The caller reserves max_output_frames(frames) output slots.
    template <class Emit> bool process(const std::int16_t *input, std::size_t frames, double ratio, Emit &&emit) {
        if (!std::isfinite(ratio) || ratio < kMinimumRatio || ratio > kMaximumRatio || (frames && !input)) return false;
        const double step = 1.0 / ratio;
        const auto &tbl = tables();
        if (!frames) return true;
        std::size_t latest = latest_;
        double ahead = ahead_;
        std::size_t i = 0;
        if (!started_) {
            const float sl_in = input[0] * (1.0f / 32768.0f);
            const float sr_in = input[1] * (1.0f / 32768.0f);
            history_l_.fill(sl_in);
            history_r_.fill(sr_in);
            started_ = true;
            i = 1;
        }
        for (; i < frames; ++i) {
            const float sl_in = input[i * 2] * (1.0f / 32768.0f);
            const float sr_in = input[i * 2 + 1] * (1.0f / 32768.0f);
            latest = (latest + 1) & (kHistory - 1);
            ahead += 1.0;
            // Mirror the planar rings so a complete filter window is contiguous,
            // even when the oldest and newest samples straddle the wrap.
            history_l_[latest] = history_l_[latest + kHistory] = sl_in;
            history_r_[latest] = history_r_[latest + kHistory] = sr_in;
            while (ahead >= kLookahead) {
                const auto distance = static_cast<std::size_t>(std::ceil(ahead));
                const double fraction = distance - ahead;
                const double phase = fraction * kPhases;
                const auto index = static_cast<std::size_t>(phase);
                const float mix = static_cast<float>(phase - index);
                float left = 0, right = 0;
                const auto center = (latest + kHistory - distance) & (kHistory - 1);
                const auto base = (center + kHistory - (kLookahead - 1)) & (kHistory - 1);
                const float *wl = history_l_.data() + base;
                const float *wr = history_r_.data() + base;
                const float *c0 = tbl.c[index].data();
                const float *c1 = tbl.c[index + 1].data();
#ifdef __wasm_simd128__
                v128_t acc_l0 = wasm_f32x4_splat(0.0f);
                v128_t acc_l1 = wasm_f32x4_splat(0.0f);
                v128_t acc_r0 = wasm_f32x4_splat(0.0f);
                v128_t acc_r1 = wasm_f32x4_splat(0.0f);
                if (mix == 0.0f) {
                    for (std::size_t tap = 0; tap < kTaps; tap += 8) {
                        const v128_t w0 = wasm_v128_load(c0 + tap);
                        const v128_t w1 = wasm_v128_load(c0 + tap + 4);
                        acc_l0 = wasm_f32x4_add(acc_l0, wasm_f32x4_mul(wasm_v128_load(wl + tap), w0));
                        acc_l1 = wasm_f32x4_add(acc_l1, wasm_f32x4_mul(wasm_v128_load(wl + tap + 4), w1));
                        acc_r0 = wasm_f32x4_add(acc_r0, wasm_f32x4_mul(wasm_v128_load(wr + tap), w0));
                        acc_r1 = wasm_f32x4_add(acc_r1, wasm_f32x4_mul(wasm_v128_load(wr + tap + 4), w1));
                    }
                } else {
                    const v128_t vmix = wasm_f32x4_splat(mix);
                    const v128_t vinv = wasm_f32x4_splat(1.0f - mix);
                    for (std::size_t tap = 0; tap < kTaps; tap += 8) {
                        const v128_t w0 =
                            wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load(c0 + tap), vinv), wasm_f32x4_mul(wasm_v128_load(c1 + tap), vmix));
                        const v128_t w1 = wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load(c0 + tap + 4), vinv),
                                                         wasm_f32x4_mul(wasm_v128_load(c1 + tap + 4), vmix));
                        acc_l0 = wasm_f32x4_add(acc_l0, wasm_f32x4_mul(wasm_v128_load(wl + tap), w0));
                        acc_l1 = wasm_f32x4_add(acc_l1, wasm_f32x4_mul(wasm_v128_load(wl + tap + 4), w1));
                        acc_r0 = wasm_f32x4_add(acc_r0, wasm_f32x4_mul(wasm_v128_load(wr + tap), w0));
                        acc_r1 = wasm_f32x4_add(acc_r1, wasm_f32x4_mul(wasm_v128_load(wr + tap + 4), w1));
                    }
                }
                const v128_t acc_l = wasm_f32x4_add(acc_l0, acc_l1);
                const v128_t acc_r = wasm_f32x4_add(acc_r0, acc_r1);
                const v128_t sum_l = wasm_f32x4_add(acc_l, wasm_i32x4_shuffle(acc_l, acc_l, 2, 3, 0, 1));
                const v128_t sum_r = wasm_f32x4_add(acc_r, wasm_i32x4_shuffle(acc_r, acc_r, 2, 3, 0, 1));
                left = wasm_f32x4_extract_lane(sum_l, 0) + wasm_f32x4_extract_lane(sum_l, 1);
                right = wasm_f32x4_extract_lane(sum_r, 0) + wasm_f32x4_extract_lane(sum_r, 1);
#else
                if (mix == 0.0f) {
                    for (std::size_t tap = 0; tap < kTaps; ++tap) {
                        const float weight = c0[tap];
                        left += wl[tap] * weight;
                        right += wr[tap] * weight;
                    }
                } else {
                    const float inv_mix = 1.0f - mix;
                    for (std::size_t tap = 0; tap < kTaps; ++tap) {
                        const float weight = c0[tap] * inv_mix + c1[tap] * mix;
                        left += wl[tap] * weight;
                        right += wr[tap] * weight;
                    }
                }
#endif
                emit(left, right);
                ahead -= step;
            }
        }
        latest_ = latest;
        ahead_ = ahead;
        return true;
    }

  private:
    struct Tables {
        alignas(16) std::array<std::array<float, kTaps>, kPhases + 1> c{};
    };
    static double bessel_i0(double z) {
        double sum = 1.0, term = 1.0;
        const double q = 0.25 * z * z;
        for (int k = 1; term > 1e-14 * sum; ++k) {
            term *= q / static_cast<double>(k * k);
            sum += term;
        }
        return sum;
    }
    static const Tables &tables() {
        static const Tables coefficients = [] {
            Tables result{};
            constexpr double pi = 3.1415926535897932384626433832795;
            constexpr double cutoff = 0.455;
            constexpr double beta = 7.5;
            const double norm = 1.0 / bessel_i0(beta);
            for (std::size_t phase = 0; phase <= kPhases; ++phase) {
                const double fraction = static_cast<double>(phase) / kPhases;
                std::array<double, kTaps> weights{};
                double sum = 0;
                for (std::size_t tap = 0; tap < kTaps; ++tap) {
                    const double x = static_cast<double>(tap) - (kLookahead - 1) - fraction;
                    const double r = x / kLookahead;
                    const double window = std::abs(r) >= 1.0 ? 0.0 : bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) * norm;
                    const double sinc = std::abs(x) < 1e-12 ? 2 * cutoff : std::sin(2 * pi * cutoff * x) / (pi * x);
                    weights[tap] = sinc * window;
                    sum += weights[tap];
                }
                for (std::size_t tap = 0; tap < kTaps; ++tap) result.c[phase][tap] = static_cast<float>(weights[tap] / sum);
            }
            return result;
        }();
        return coefficients;
    }

    alignas(16) std::array<float, 2 * kHistory> history_l_{};
    alignas(16) std::array<float, 2 * kHistory> history_r_{};
    std::size_t latest_ = 0;
    double ahead_ = 0;
    bool started_ = false;
};

// One output block of lookahead controls reconstruction peaks without hard
// clipping. A shared stereo gain ramps continuously across block boundaries;
// release is about 10 ms. Every accepted input frame is emitted once on flush.
class PeakLimiter {
  public:
    static constexpr std::size_t kBlock = 32;
    static constexpr double kCeiling = 32766.0 / 32768.0;

    static constexpr std::size_t max_output_frames(std::size_t input) {
        if (!input) return 0;
        const auto extra = (kBlock - input % kBlock) % kBlock;
        const auto limit = std::numeric_limits<std::size_t>::max();
        return input > limit - extra ? limit : input + extra;
    }

    template <class Emit> bool push(float left, float right, Emit &&emit) {
        if (!std::isfinite(left) || !std::isfinite(right)) return false;
        blocks_[pending_idx_ ^ 1][incoming_count_++] = {left, right};
        const float peak = std::max(std::abs(left), std::abs(right));
        if (peak > incoming_peak_) {
            incoming_peak_ = peak;
            if (static_cast<double>(peak) > maximum_peak_) maximum_peak_ = static_cast<double>(peak);
        }
        if (incoming_count_ == kBlock) {
            publish(static_cast<double>(incoming_peak_), emit);
            pending_idx_ ^= 1;
            pending_count_ = incoming_count_;
            pending_peak_ = incoming_peak_;
            incoming_count_ = 0;
            incoming_peak_ = 0.0f;
        }
        return true;
    }

    template <class Emit> void flush(Emit &&emit) {
        publish(static_cast<double>(incoming_peak_), emit);
        if (incoming_count_) {
            pending_idx_ ^= 1;
            pending_count_ = incoming_count_;
            pending_peak_ = incoming_peak_;
            incoming_count_ = 0;
            incoming_peak_ = 0.0f;
            publish(0.0, emit);
        }
    }

    double minimum_gain() const { return minimum_gain_; }
    double maximum_input_peak() const { return maximum_peak_; }
    std::uint64_t limited_frames() const { return limited_frames_; }

  private:
    template <class Emit> void publish(double next_peak, Emit &emit) {
        if (!pending_count_) return;
        const auto &pending = blocks_[pending_idx_];
        const double pending_peak = static_cast<double>(pending_peak_);
        const double required = pending_peak > kCeiling ? kCeiling / pending_peak : 1.0;
        const double next_required = next_peak > kCeiling ? kCeiling / next_peak : 1.0;
        if (!started_) {
            gain_ = required;
            started_ = true;
        }
        double end = std::min(required, next_required);
        if (end > gain_) end = std::min(end, gain_ + (1.0 - gain_) * pending_count_ / 480.0);
        minimum_gain_ = std::min({minimum_gain_, gain_, end});
        if (gain_ == 1.0 && end == 1.0) {
            for (std::size_t i = 0; i < pending_count_; ++i) emit(pending[i][0], pending[i][1]);
        } else {
            const double inv_count = 1.0 / static_cast<double>(pending_count_);
            const double step_gain = (end - gain_) * inv_count;
            for (std::size_t i = 0; i < pending_count_; ++i) {
                const double gain = gain_ + step_gain * static_cast<double>(i + 1);
                emit(static_cast<float>(pending[i][0] * gain), static_cast<float>(pending[i][1] * gain));
                if (gain < 1.0 - 1e-8) ++limited_frames_;
            }
        }
        gain_ = end;
        pending_count_ = 0;
        pending_peak_ = 0.0f;
    }

    std::array<std::array<float, 2>, kBlock> blocks_[2]{};
    std::size_t pending_idx_ = 0;
    std::size_t pending_count_ = 0, incoming_count_ = 0;
    float pending_peak_ = 0.0f, incoming_peak_ = 0.0f;
    double maximum_peak_ = 0;
    double gain_ = 1.0, minimum_gain_ = 1.0;
    std::uint64_t limited_frames_ = 0;
    bool started_ = false;
};

} // namespace ps2::audio
