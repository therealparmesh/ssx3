#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <limits>
#include <thread>

std::atomic<unsigned> sleeps{0};
void audio_test_sleep(unsigned microseconds) {
    ++sleeps;
    std::this_thread::sleep_for(std::chrono::microseconds(microseconds));
}
void audio_test_publication_checkpoint();
double now_ms = 0, waited_ms = 0;
unsigned display_waits = 0;
double emscripten_get_now() { return now_ms; }
void emscripten_futex_wait(std::atomic<std::uint32_t> *word, std::uint32_t expected, double timeout) {
    assert(word->load() == expected && (expected & 1u));
    ++display_waits;
    waited_ms = timeout;
}
#include HOST_AUDIO_PRODUCER

std::atomic<unsigned> publication_checks{0};
void audio_test_publication_checkpoint() {
    // Observe the real producer at the worst publication boundary: PCM is
    // visible, but its source statistic has not yet been stored.
    const double published = g_audio_rate_stats[0].load();
    assert(g_audio_source_frames >= published);
    assert(g_audio_source_frames - published <= 32);
    ++publication_checks;
}

template <class Predicate> void await(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!predicate()) {
        assert(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void reset() {
    g_audio.write = 0;
    g_audio.read = 0;
    g_audio.active = 1;
    g_audio_converter = ps2::audio::RateConverter{};
    g_audio_limiter = ps2::audio::PeakLimiter{};
    g_audio_source_frames = g_audio_output_frames = g_audio_clipped_frames = g_audio_capacity_waits = 0;
    g_audio_ratio = 1;
    g_audio_peak_deviation = 0;
    configure_audio_reserve(false, false);
    for (auto &value : g_audio_rate_stats) value = 0;
    g_paused = false;
    g_pause_request = 0;
    g_pause_acknowledged = 0;
    sleeps = 0;
}

int main() {
    using namespace std::chrono_literals;
    ps2::audio::RateConverter::prepare();
    std::int16_t input[64];
    for (unsigned i = 0; i < 32; ++i) {
        input[i * 2] = 12345;
        input[i * 2 + 1] = -23456;
    }
    reset();
    g_share_display = true;
    g_last_capacity = 100;
    g_display_wait = 1;
    now_ms = 115;
    g_audio.write = 3839;
    push_audio(input, 32);
    assert(display_waits == 0);
    g_audio.write = 3840;
    now_ms = 113;
    push_audio(input, 32);
    assert(display_waits == 0);
    now_ms = 114;
    push_audio(input, 32);
    push_audio(input, 32);
    assert(display_waits == 1 && waited_ms == 4);
    g_display_wait = 2;
    push_audio(input, 32);
    assert(display_waits == 1);
    g_display_wait = 3;
    now_ms = 119;
    push_audio(input, 32);
    assert(display_waits == 2 && waited_ms == 1);
    g_display_wait = 5;
    now_ms = 120;
    push_audio(input, 32);
    assert(display_waits == 2 && g_audio_source_frames == 7 * 32);
    g_share_display = false;
    reset();
    g_audio.write = kAudioFrames;
    auto writer = std::async(std::launch::async, [&] { push_audio(input, 32); });
    await([] { return sleeps.load() > 0; });
    assert(g_audio_rate_stats[0].load() == 0);
    g_pause_request = 7;
    g_paused = true;
    await([] { return g_pause_acknowledged.load() == 7; });
    g_audio.read = 63;
    assert(writer.wait_for(20ms) == std::future_status::timeout);
    assert(g_audio_rate_stats[0].load() == 0);
    g_paused = false;
    await([] { return g_pause_acknowledged.load() == 0; });
    // A near-full ring must reserve the entire possible two-block output.
    assert(writer.wait_for(20ms) == std::future_status::timeout);
    assert(g_audio_rate_stats[0].load() == 0);
    g_audio.read = 64;
    assert(writer.wait_for(3s) == std::future_status::ready);
    writer.get();
    assert(g_audio_source_frames == 32 && g_audio_capacity_waits == 1);
    assert(g_audio_clipped_frames == 0 && g_pause_acknowledged.load() == 0);

    reset();
    const std::uint32_t origin = std::numeric_limits<std::uint32_t>::max() - 15;
    g_audio.write = origin;
    g_audio.read = origin;
    std::uint64_t consumed = 0;
    for (unsigned batch = 0; batch < 1200; ++batch) {
        push_audio(input, 32);
        auto read = g_audio.read.load();
        const auto write = g_audio.write.load();
        assert(write - read <= kAudioFrames);
        while (read != write) {
            const auto at = (read & (kAudioFrames - 1)) * 2;
            assert(g_audio.samples[at] == 12345 && g_audio.samples[at + 1] == -23456);
            ++read;
            ++consumed;
        }
        g_audio.read.store(read);
    }
    assert(g_audio_source_frames == 38400 && g_audio_output_frames == consumed);
    assert(consumed > 38000 && consumed < 38600);
    assert(g_audio.write.load() == static_cast<std::uint32_t>(origin + consumed));
    assert(g_audio_capacity_waits == 0 && g_audio_clipped_frames == 0);
    reset();
    g_audio.write = 1920;
    push_audio(input, 32);
    const double copy_ratio = g_audio_rate_stats[2].load();
    assert(g_audio_rate_stats[9].load() == 1920);
    reset();
    configure_audio_reserve(true, false);
    g_audio.write = 1920;
    push_audio(input, 32);
    assert(g_audio_rate_stats[9].load() == 3072);
    assert(g_audio_rate_stats[9].load() > (40 + 1000.0 / 60) * 48);
    assert(copy_ratio == 1 && g_audio_rate_stats[2].load() > copy_ratio);
    assert(g_audio_rate_stats[2].load() <= ps2::audio::RateConverter::kMaximumRatio);
    reset();
    configure_audio_reserve(false, true);
    // A loading stall drained 36 quanta and starved the next callback.
    // A complete callback must remain after consuming those 37 quanta.
    assert(g_audio_target_frames - 37 * 128 >= 128);
    g_audio.write = 4864;
    push_audio(input, 32);
    assert(g_audio_rate_stats[2].load() == 1);
    // A 72 ms interruption leaves 29.33 ms of the split presenter's reserve.
    // Resume normal 48 kHz delivery, consuming one worklet quantum per
    // four producer packets. A second 40 ms delay should fit after 5 s.
    g_audio.read = 72 * 48;
    for (unsigned quantum = 0; quantum < 5 * 48000 / 128; ++quantum) {
        for (int i = 0; i < 4; ++i) push_audio(input, 32);
        assert(g_audio.write.load() - g_audio.read.load() >= 128);
        g_audio.read += 128;
    }
    const auto recovered = g_audio.write.load() - g_audio.read.load();
    std::printf("Recovered audio reserve: %.2f ms\n", recovered / 48.0);
    assert(recovered >= 40 * 48 + 128 && recovered <= 4864);
    assert(g_audio_peak_deviation <= 0.005 && g_audio_clipped_frames == 0);
    reset();
    std::int16_t larger[128];
    for (unsigned i = 0; i < 64; ++i) {
        larger[i * 2] = 12345;
        larger[i * 2 + 1] = -23456;
    }
    push_audio(larger, 64);
    assert(g_audio_source_frames == 64 && g_audio_rate_stats[0].load() == 64);
    assert(publication_checks.load() >= 1200);
    std::puts(
        "Audio producer: source publication lag <=32frames, full/63/64-slot admission, paused backpressure acknowledgement, exact source admission, stereo PCM, repeated ring wrap and32-bit counter rollover passed.");
}
