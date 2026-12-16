// Run the actual native queue observer under deterministic preemption.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
struct Counter;
void advance_counters();
bool preempt = false;
struct Counter {
    std::uint32_t value = 0;
    std::uint32_t load() const {
        const auto result = value;
        if (preempt) {
            preempt = false;
            advance_counters();
        }
        return result;
    }
};
struct {
    Counter write, read;
    std::uint32_t capacity = 16384;
} g_audio;
std::uint32_t next_read = 0, next_write = 0;
void advance_counters() {
    g_audio.write.value = next_write;
    g_audio.read.value = next_read;
}
#include HOST_AUDIO_QUEUE
void expect(bool value, const char *message) {
    if (!value) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}
int main() {
    g_audio.read.value = 2400;
    g_audio.write.value = 4800;
    expect(audio_queued_ms() == 50, "Stable audio queue changed");
    g_audio.read.value = 0xfffffff0u;
    g_audio.write.value = 32;
    expect(audio_queued_ms() == 1, "Audio counter wrap changed");
    struct Case {
        std::uint32_t read, write, nextRead, nextWrite, max;
    };
    for (const auto &c :
         {Case{2900, 3000, 3100, 3200, 300}, Case{0xffffff00u, 0xffffff64u, 0x9c, 0x100, 512}, Case{100, 200, 49900, 50000, 16384}}) {
        g_audio.read.value = c.read;
        g_audio.write.value = c.write;
        next_read = c.nextRead;
        next_write = c.nextWrite;
        preempt = true;
        const auto ms = audio_queued_ms();
        expect(!preempt, "Observer preemption not exercised");
        expect(ms >= 0 && ms <= c.max / 48.0, "Preempted audio queue exceeds bound");
    }
    std::puts("Native audio queue: stable, uint32 wrap, concurrent progress and full-ring preemption passed.");
}
