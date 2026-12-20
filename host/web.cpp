#include "ps2/disc.hpp"
#include "ps2/system.hpp"
#include "ps2/warmup.hpp"
#include "audio_resampler.hpp"
#include "pad_input.hpp"

#include <emscripten.h>
#include <emscripten/threading.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

void register_generated_code();
void register_generated_vu();

EM_JS_DEPS(ps2web, "$stringToNewUTF8,$UTF8ToString");
EM_JS_DEPS(ps2web_frame_clock, "$ps2webFrameClock");

#ifdef PS2_WEB_SYNC_GAME_WORKERS
EM_JS_DEPS(ps2web_sync_workers, "$Asyncify");
EM_JS(void, ps2web_require_sync_worker, (), {
    if (!ENVIRONMENT_IS_PTHREAD) abort('Game execution requires a worker thread');
    // This build omits Asyncify instrumentation from generated game code.
    // Reject future async imports before any unwind starts on a game worker.
    Asyncify.handleSleep = () => abort('Unexpected asynchronous game-worker operation');
});
#else
void ps2web_require_sync_worker() {}
#endif

EM_JS(void, ps2web_fetch, (const char *url, double offset, int size, void *out, std::atomic<std::uint32_t> *state, std::atomic<std::uint32_t> *attempts), {
    const target = UTF8ToString(url);
    const stats = Module.discFetchStats ||= {attempts: 0, retries: 0, failures: 0, loadedBytes: 0};
    const finish = (value) => {
        Atomics.store(HEAP32, state >> 2, value);
        Atomics.notify(HEAP32, state >> 2);
    };
    // Keep ownership while retrying speculative reads. A failed prefetch must
    // not wait until demand puts its network retry on the game's critical path.
    (async () => {
        for (;;) {
            if (Module.stoppedForReload) {
                Atomics.store(HEAP32, attempts >> 2, 4); finish(4); return;
            }
            const controller = new AbortController();
            const timeout = setTimeout(() => controller.abort(), 15000);
            let retryable = true, failure, retryDelay = 0;
            try {
                ++stats.attempts;
                const response = await fetch(target, {signal: controller.signal,
                    headers: {Range: 'bytes=' + offset + '-' + (offset + size - 1)}});
                const range = (Module._rangeRe ||= new RegExp('^bytes ([0-9]+)-([0-9]+)/([0-9]+)$')).exec(response.headers.get('Content-Range') || "");
                if (response.status !== 206 || !range || Number(range[1]) !== offset ||
                    Number(range[2]) !== offset + size - 1 || Number(range[3]) <= offset + size - 1) {
                    retryable = response.status === 408 || response.status === 429 || response.status >= 500;
                    const hint = response.headers.get('Retry-After');
                    if (retryable && hint) {
                        const seconds = /^[0-9]+$/.test(hint.trim()) ? Number(hint) : (Date.parse(hint) - Date.now()) / 1000;
                        // Long backoffs cannot recover this interactive read.
                        if (seconds > 5) retryable = false;
                        else if (seconds > 0) retryDelay = seconds * 1000;
                    }
                    if (response.body) response.body.cancel().catch(() => {});
                    throw new Error('invalid disc range response (status ' + response.status + ')');
                }
                // Header validation alone cannot bound arrayBuffer() if a
                // broken server sends an oversized body. Copy at most one chunk.
                const reader = response.body?.getReader();
                if (!reader) throw new Error('missing disc range body');
                // Retain ordinary fetch chunks until validation, then copy
                // once into Wasm. Bound references even for tiny fragments.
                const parts = [];
                const copyParts = (target, pos) => {
                    for (const fragment of parts) {
                        target.set(fragment, pos);
                        pos += fragment.byteLength;
                    }
                };
                let bytes, written = 0, complete = false;
                try {
                    for (;;) {
                        const part = await reader.read();
                        if (part.done) { complete = true; break; }
                        if (part.value.byteLength > size - written) throw new Error('oversized disc range response');
                        if (!part.value.byteLength) continue;
                        if (!bytes && parts.length === 16) {
                            bytes = new Uint8Array(size);
                            copyParts(bytes, 0);
                            parts.length = 0;
                        }
                        if (bytes) bytes.set(part.value, written);
                        else parts.push(part.value);
                        written += part.value.byteLength;
                    }
                } finally {
                    if (!complete) reader.cancel().catch(() => {});
                    reader.releaseLock();
                }
                if (written !== size) throw new Error('truncated disc range response');
                if (Module.stoppedForReload) {
                    Atomics.store(HEAP32, attempts >> 2, 4); finish(4); return;
                }
                if (bytes) HEAPU8.set(bytes, out);
                else copyParts(HEAPU8, out);
                stats.loadedBytes += size; finish(3); return;
            } catch (error) { failure = error; }
            finally { clearTimeout(timeout); }
            const used = Atomics.load(HEAP32, attempts >> 2);
            if (!retryable || used >= 4 || Module.stoppedForReload) {
                Atomics.store(HEAP32, attempts >> 2, 4);
                if (!Module.stoppedForReload) { ++stats.failures; console.warn('disc read failed', failure); }
                finish(4); return;
            }
            await new Promise(resolve => setTimeout(resolve, Math.max(retryDelay, 50 * (1 << (used - 1)))));
            if (!Module.stoppedForReload) { ++stats.retries; Atomics.add(HEAP32, attempts >> 2, 1); }
        }
    })();
});

#ifdef PS2_DEVELOPER_TOOLS
EM_JS(int, ps2web_save_program, (const char *name, const std::uint8_t *code, int size), {
    try {
        const xhr = new XMLHttpRequest();
        xhr.open('PUT', 'vu1/' + UTF8ToString(name), false);
        xhr.send(HEAPU8.slice(code, code + size));
        return xhr.status;
    } catch (e) {
        return 0;
    }
});
#endif

EM_JS(double, ps2web_disc_size, (), { return Module.discSize || 0; });
#ifdef PS2_DEVELOPER_TOOLS
EM_JS(char *, ps2web_state_url, (), { return Module.stateUrl ? stringToNewUTF8(new URL(Module.stateUrl, location.href).href) : 0; });
EM_JS(double, ps2web_url_size, (const char *url), {
    try {
        const xhr = new XMLHttpRequest();
        xhr.open('HEAD', UTF8ToString(url), false);
        xhr.send();
        return xhr.status === 200 ? Number(xhr.getResponseHeader('Content-Length') || 0) : 0;
    } catch (e) {
        return 0;
    }
});
EM_JS(double, ps2web_url_read, (const char *url, std::uint8_t *out, double size), {
    try {
        const xhr = new XMLHttpRequest();
        xhr.open('GET', UTF8ToString(url), false);
        xhr.responseType = 'arraybuffer';
        xhr.send();
        if (xhr.status !== 200) return 0;
        const bytes = new Uint8Array(xhr.response);
        HEAPU8.set(bytes.subarray(0, size), out);
        return bytes.length;
    } catch (e) {
        return 0;
    }
});
#endif
EM_JS(char *, ps2web_disc_url, (), { return stringToNewUTF8(new URL(Module.discUrl, location.href).href); });
EM_JS(int, ps2web_frame_done, (int displayed, double budget_ms), {
    if (Module.transferFrame) { if (Module.onFrame) Module.onFrame(!!displayed); return 0; }
    if (!Module.finishShown) {
        Module.shownWaiters = [];
        Module.finishShown = () => {
            Module.shownPending = false;
            if (!Module.shownWaiters.length) return;
            const waiters = Module.shownWaiters;
            Module.shownWaiters = [];
            for (const resolve of waiters) resolve();
        };
    }
    // Resume at the refresh itself. A further task (including a high-priority
    // scheduler task) can be deferred an entire refresh during input handling.
    // Coalesce audio catch-up frames so an older callback cannot release a
    // new frame's wait after the refresh has already been consumed.
    if (!Module.shownPending) {
        Module.shownPending = true;
        // The active GPU presenter already runs once per refresh. Before
        // its first field (and on the copy path) keep a standalone wake.
        if (Module.bufferedSurface && Module.surfaceFrames) Module.surfaceAck = Module.finishShown;
        else requestAnimationFrame(Module.finishShown);
    }
    if (Module.onFrame) Module.onFrame(!!displayed);
    // A texture-heavy field can finish after the refresh became due. If
    // another render slice could cross that deadline, give the queued pair
    // a chance to display first. The normal audio and capacity gates apply.
    if (!Module.bufferedSurface || !Module.yieldForBufferedFrames || !(Module.surfaceFrames?.length >= 2)) return 0;
    const refresh = Module.surfaceClock.refreshInterval();
    return refresh > 0 && performance.now() - Module.surfacePresentedAt + budget_ms >= refresh ? 1 : 0;
});
EM_JS(int, ps2web_wait_capacity_safe, (double audio_ms), {
    if (Module.paused || Module.failed || Module.stoppedForReload) return 0;
    if (!Module.bufferedSurface) {
        if (!Module.prepareCopyFrames || (Module.blitFrames?.length !== 3 && Module.blitFrames?.length !== (Module.surfaceLimit || 3))) return 0;
        const refresh = Module.blitClock?.refreshInterval();
        // Copy preparation has already acknowledged the GS field. The EE can
        // refill audio while this renderer waits for an actual image slot.
        return Number.isFinite(refresh) && refresh > 0 && refresh <= 1000 / 60 + 0.25 ? 1 : 0;
    }
    // A full queue needs capacity, not another completed image. Near 60 Hz,
    // use the actual presentation time rather than a potentially old RAF stamp.
    if (Module.surfaceFrames?.length !== 3 && Module.surfaceFrames?.length !== (Module.surfaceLimit || 3)) return 0;
    const refresh = Module.surfaceClock?.refreshInterval();
    // Rate conversion keeps audio within its reserve. Preserve each queued
    // image until presentation frees a slot, including on faster displays.
    if (typeof Module._ps2web_audio_rate_stats === 'function')
        return Number.isFinite(refresh) && refresh > 0 && refresh <= 1000 / 60 + 0.25 ? 1 : 0;
    if (!Module.yieldForBufferedFrames) return 0;
    if (!Number.isFinite(refresh) || Math.abs(refresh - 1000 / 60) > 0.25) return 0;
    const elapsed = performance.now() - Module.surfacePresentedAt;
    if (!Number.isFinite(elapsed) || elapsed < 0 || elapsed > 2 * refresh) return 0;
    const remaining = refresh - elapsed % refresh;
    // The existing 40 ms gate budgets a full refresh. Charge only the
    // remaining portion while preserving that gate's post-refresh headroom.
    return audio_ms >= 40 - refresh + remaining ? 1 : 0;
});
EM_ASYNC_JS(void, ps2web_wait_shown, (int capacity_only), {
    if (Module.paused || Module.failed || Module.stoppedForReload) return;
    const frames = Module.bufferedSurface || !Module.prepareCopyFrames ? Module.surfaceFrames : Module.blitFrames;
    const refresh = !Module.bufferedSurface && Module.prepareCopyFrames ? Module.blitClock?.refreshInterval() : 0;
    // A late refresh can move the clock estimate just outside its 60 Hz
    // tolerance. Keep the queued image while the split worker has a full
    // refresh of audio in reserve. A sustained slowdown still falls back to
    // the low-audio path instead of tying audio playback to a slow display.
    const full = () => frames?.length === 3 || frames?.length === (Module.surfaceLimit || 3);
    const copy_capacity = full() && Number.isFinite(refresh) && refresh > 0 &&
        (refresh <= 1000 / 60 + 0.25 ||
         (Module.pixelProducer && !capacity_only && refresh < 20 && Module.audioQueuedMs() >= 40));
    const surface_refresh = Module.bufferedSurface ? Module.surfaceClock?.refreshInterval() : 0;
    // The low-latency surface normally waits at two. Its third slot remains
    // available for low-audio fallback and must still apply backpressure.
    const controlled_surface = Module.bufferedSurface && full() &&
        typeof Module._ps2web_audio_rate_stats === 'function' &&
        Number.isFinite(surface_refresh) && surface_refresh > 0 && surface_refresh <= 1000 / 60 + 0.25;
    if (controlled_surface || capacity_only || copy_capacity ||
        (Module.yieldForBufferedFrames && Module.bufferedSurface && full() &&
        Math.abs(Module.surfaceClock.refreshInterval() - 1000 / 60) <= 0.25)) {
        do {
            await new Promise(resolve => { Module.surfaceYield = resolve; });
        } while (!Module.paused && !Module.failed && !Module.stoppedForReload &&
                 full() && (controlled_surface || copy_capacity || Module.audioQueuedMs() >= (capacity_only ? 20 : 40)));
        return;
    }
    // Prepare the copy queue as well as the GPU queue before waiting. An
    // early refresh wait otherwise leaves an existing copy slot unused when
    // the following readback straddles more than one display refresh.
    if (Module.shownPending && (!frames || frames.length >= 2))
        await new Promise((resolve) => Module.shownWaiters.push(resolve));
});
EM_JS(int, ps2web_should_wait_shown, (double audio_ms), {
    if (Module.paused || Module.failed || Module.stoppedForReload) return 0;
    const frames = Module.bufferedSurface || !Module.prepareCopyFrames ? Module.surfaceFrames : Module.blitFrames;
    if (frames?.length === 3 || frames?.length === (Module.surfaceLimit || 3)) {
        if (!Module.bufferedSurface && Module.prepareCopyFrames) {
            const refresh = Module.blitClock?.refreshInterval();
            if (Number.isFinite(refresh) && refresh > 0 &&
                (refresh <= 1000 / 60 + 0.25 || (Module.pixelProducer && refresh < 20 && audio_ms >= 40)))
                return 1;
        } else if (Module.bufferedSurface) {
            const surface_refresh = Module.surfaceClock?.refreshInterval();
            if (typeof Module._ps2web_audio_rate_stats === 'function' &&
                Number.isFinite(surface_refresh) && surface_refresh > 0 && surface_refresh <= 1000 / 60 + 0.25)
                return 1;
            if (Module.yieldForBufferedFrames && Math.abs(surface_refresh - 1000 / 60) <= 0.25)
                return 1;
        }
    }
    return Module.shownPending && (!frames || frames.length >= 2) ? 1 : 0;
});
EM_JS(void, ps2web_release_presenter, (), {
    // A hidden document may receive no more RAF callbacks. Retire each waiter
    // before waking it, without consuming the pending refresh's bookkeeping.
    const wake = Module.surfaceYield;
    Module.surfaceYield = undefined;
    if (wake) queueMicrotask(wake);
    if (Module.shownWaiters?.length) {
        const waiters = Module.shownWaiters;
        Module.shownWaiters = [];
        for (const resolve of waiters) queueMicrotask(resolve);
    }
});
EM_JS(void, ps2web_blit, (const std::uint32_t *rgba, int width, int height, int wide), {
    if (Module.transferFrame) { Module.transferFrame(rgba, width, height, wide); return; }
    const canvas = Module.canvas;
    if (!Module.blitContext) Module.blitContext = canvas.getContext('2d');
    if (!Module.blitFrames) {
        // Readbacks can straddle a refresh even when their average rate is
        // 60 Hz. Keep a small, fixed pool and consume one completed image per
        // refresh, rather than overwriting two images before the same paint.
        Module.blitFrames = [];
        Module.blitFree = [{}, {}, {}];
        Module.blitPrimed = false;
        const clock = Module.blitClock = ps2webFrameClock();
        const present = (now) => {
            if (!Module.paused && !Module.failed && !Module.stoppedForReload) {
                if (Module.blitFrames.length >= 2) Module.blitPrimed = true;
                const frame = Module.blitPrimed && clock.due(now) && Module.blitFrames.shift();
                if (frame) {
                    clock.presented(now);
                    const ctx = Module.blitContext;
                    const across = frame.wide ? 16 : 4, down = frame.wide ? 9 : 3;
                    const scale = Math.min(canvas.width / across, canvas.height / down);
                    const w = scale * across, h = scale * down;
                    const sx = Math.max(1, Math.floor(w / frame.image.width));
                    const sy = Math.max(1, Math.floor(h / frame.image.height));
                    let source = frame.source;
                    if (sx > 1 || sy > 1) {
                        const sharpWidth = frame.image.width * sx, sharpHeight = frame.image.height * sy;
                        if (!Module.blitSharp || Module.blitSharp.width !== sharpWidth || Module.blitSharp.height !== sharpHeight) {
                            Module.blitSharp = new OffscreenCanvas(sharpWidth, sharpHeight);
                            Module.blitSharpCtx = Module.blitSharp.getContext('2d');
                        }
                        const sharp = Module.blitSharpCtx;
                        sharp.imageSmoothingEnabled = false;
                        sharp.drawImage(source, 0, 0, sharpWidth, sharpHeight);
                        source = Module.blitSharp;
                    }
                    ctx.fillStyle = '#000';
                    ctx.fillRect(0, 0, canvas.width, canvas.height);
                    ctx.imageSmoothingEnabled = true;
                    ctx.drawImage(source, (canvas.width - w) / 2, (canvas.height - h) / 2, w, h);
                    Module.blitFree.push(frame);
                    if (Module.onPresent) Module.onPresent();
                }
            } else clock.reset();
            requestAnimationFrame(present);
            const wake = Module.surfaceYield;
            Module.surfaceYield = undefined;
            if (wake) queueMicrotask(wake);
        };
        requestAnimationFrame(present);
    }
    // Audio recovery and slower displays can produce frames faster than the
    // browser consumes them. Replace the oldest queued image in that case;
    // never grow memory or accumulate input latency without a bound.
    const frame = Module.blitFree.pop() || Module.blitFrames.shift();
    if (!frame.image || frame.image.width !== width || frame.image.height !== height) {
        frame.image = new ImageData(width, height);
        frame.source = new OffscreenCanvas(width, height);
        frame.ctx = frame.source.getContext('2d');
    }
    frame.image.data.set(HEAPU8.subarray(rgba, rgba + width * height * 4));
    frame.ctx.putImageData(frame.image, 0, 0);
    frame.wide = wide;
    Module.blitFrames.push(frame);
});

namespace {

web::PadInput g_pads[2]{{.buttons = {0x10000}}, {}};
std::uint32_t g_pad_sequence[2]{};

constexpr std::size_t kChunk = 256u << 10;
constexpr std::uint32_t kSlots = 256;
constexpr std::uint64_t kReadAhead = 16;
constexpr std::uint32_t kAudioFrames = 1u << 14;

enum : std::uint32_t { kEmpty, kWanted, kLoading, kReady, kFailed };

struct Slot {
    std::atomic<std::uint32_t> state{kEmpty};
    std::uint64_t index = 0, used = 0;
    std::uint32_t size = 0;
    std::atomic<std::uint32_t> attempts{0};
    std::uint8_t *data = nullptr;
};

struct AudioRing {
    std::atomic<std::uint32_t> write{0}, read{0};
    std::uint32_t capacity = kAudioFrames;
    std::atomic<std::uint32_t> active{0};
    std::int16_t samples[kAudioFrames * 2];
    std::atomic<std::uint32_t> wake_at{0};
};
static_assert(offsetof(AudioRing, read) == 4 && offsetof(AudioRing, samples) == 16 &&
              offsetof(AudioRing, wake_at) == 16 + 4 * kAudioFrames);

AudioRing g_audio;
ps2::audio::RateConverter g_audio_converter;
ps2::audio::PeakLimiter g_audio_limiter;
std::atomic<double> g_audio_rate_stats[10]{};
std::uint64_t g_audio_source_frames = 0, g_audio_output_frames = 0, g_audio_clipped_frames = 0, g_audio_capacity_waits = 0;
double g_audio_ratio = 1.0, g_audio_peak_deviation = 0.0;
double g_audio_target_frames = 1920.0;
bool g_split_presenter = false;
bool g_share_display = false;
// Odd while the renderer is waiting for a full display queue to drain.
// Each wait has its own generation so an old timeout cannot block a new frame.
std::atomic<std::uint32_t> g_display_wait{0};
std::atomic<double> g_last_capacity{0.0};
std::atomic<bool> g_paused{false};
std::atomic<std::uint32_t> g_pause_request{0}, g_pause_acknowledged{0};
std::atomic<bool> g_emulation_active{false};
Slot g_slots[kSlots];
// Read-only diagnostics distinguish a native disc wait from background HTTP.
// Cache hits take no timestamps and update no counters.
std::atomic<std::uint64_t> g_disc_wait_count{0}, g_disc_wait_us{0}, g_disc_max_wait_us{0};
std::atomic<std::uint32_t> g_disc_wait_active{0};
std::atomic<double> g_disc_wait_started{0.0}, g_disc_wait_ended{0.0};
std::uint64_t g_disc_size = 0, g_use_clock = 0, g_stream_clock = 0, g_last_chunk = ~0ull, g_run = 0;
std::uint32_t g_active_slots = kSlots;
struct ReadStream {
    std::uint64_t last = ~0ull, run = 0, used = 0;
};
constexpr std::size_t kStreams = 4;
ReadStream g_streams[kStreams]{};
char *g_disc_url = nullptr;
#ifdef PS2_DEVELOPER_TOOLS
char *g_state_url = nullptr;
#endif

void dispatch_fetch(Slot &slot) {
    std::uint32_t expected = kWanted;
    if (!slot.state.compare_exchange_strong(expected, kLoading, std::memory_order_acq_rel)) return;
    ++slot.attempts;
    // A renderer waiting for display capacity cannot service the cache loop.
    // Queue the fetch independently; the loading state reserves this slot
    // until its main-thread task and network operation have completed.
    MAIN_THREAD_ASYNC_EM_ASM({
        if (!Module.stoppedForReload) Module._ps2web_start_fetch($0);
    }, static_cast<int>(&slot - g_slots));
}

// Only the emulation thread selects and retags slots. Consecutive sector
// reads revisit the same read-ahead window, so remember the last match in
// each bucket. Recheck the full tag after eviction or a bucket collision.
Slot *g_recent[kSlots]{};

Slot *find_slot(std::uint64_t index) {
    Slot *&recent = g_recent[index % kSlots];
    if (recent && recent->state.load(std::memory_order_acquire) != kEmpty && recent->index == index) return recent;
    for (std::uint32_t i = 0; i < g_active_slots; ++i) {
        Slot &s = g_slots[i];
        if (s.state.load(std::memory_order_acquire) != kEmpty && s.index == index) {
            recent = &s;
            return recent;
        }
    }
    return nullptr;
}

Slot *want(std::uint64_t index, const Slot *keep = nullptr, std::uint64_t keep_first = 1, std::uint64_t keep_last = 0, bool wake = true) {
    if (index * kChunk >= g_disc_size) return nullptr;
    Slot *&recent = g_recent[index % kSlots];
    if (recent && recent->state.load(std::memory_order_acquire) != kEmpty && recent->index == index) return recent;
    Slot *empty_slot = nullptr;
    Slot *lru_victim = nullptr;
    for (std::uint32_t i = 0; i < g_active_slots; ++i) {
        Slot &s = g_slots[i];
        const std::uint32_t state = s.state.load(std::memory_order_acquire);
        if (state == kEmpty) {
            if (!empty_slot && &s != keep) empty_slot = &s;
            continue;
        }
        if (s.index == index) {
            recent = &s;
            return &s;
        }
        if (empty_slot || &s == keep) continue;
        if (s.index >= keep_first && s.index <= keep_last) continue;
        if ((state == kReady || state == kFailed) && (!lru_victim || s.used < lru_victim->used)) lru_victim = &s;
    }
    Slot *victim = empty_slot ? empty_slot : lru_victim;
    if (!victim) return nullptr;
    if (!victim->data) victim->data = new std::uint8_t[kChunk];
    victim->index = index;
    victim->size = static_cast<std::uint32_t>(std::min<std::uint64_t>(kChunk, g_disc_size - index * kChunk));
    victim->used = ++g_use_clock;
    victim->attempts = 0;
    victim->state.store(kWanted, std::memory_order_release);
    recent = victim;
    dispatch_fetch(*victim);
    if (wake) ps2::wake_render_thread();
    return victim;
}

void advance(std::uint64_t index) {
    if (g_last_chunk == ~0ull) {
        for (ReadStream &s : g_streams) s = {};
    } else if (g_streams[0].used == 0) {
        g_streams[0] = {g_last_chunk, g_run, ++g_stream_clock};
    }
    for (ReadStream &s : g_streams) {
        if (s.last != ~0ull && index <= s.last && s.last - index <= kReadAhead * 4) {
            s.used = ++g_stream_clock;
            g_last_chunk = s.last;
            g_run = s.run;
            return;
        }
    }
    for (ReadStream &s : g_streams) {
        if (s.last != ~0ull && index == s.last + 1) {
            ++s.run;
            s.last = index;
            s.used = ++g_stream_clock;
            g_last_chunk = s.last;
            g_run = s.run;
            return;
        }
    }
    ReadStream *lru = &g_streams[0];
    for (std::size_t i = 1; i < kStreams; ++i) {
        if (g_streams[i].used < lru->used) lru = &g_streams[i];
    }
    lru->last = index;
    lru->run = 0;
    lru->used = ++g_stream_clock;
    g_last_chunk = lru->last;
    g_run = lru->run;
}

void read_ahead(std::uint64_t index, const Slot *keep = nullptr, std::uint64_t keep_first = 1, std::uint64_t keep_last = 0) {
    // Grow the speculative window by one chunk per consecutive read. Short
    // runs should not fetch twice as much data ahead as they have used.
    if (keep_first <= keep_last && keep_last - keep_first + 1 >= g_active_slots) return;
    const std::uint64_t limit = std::min(g_run, kReadAhead);
    bool woke = false;
    for (std::uint64_t k = 1; k <= limit; ++k) {
        Slot *s = want(index + k, keep, keep_first, keep_last, false);
        if (s && s->state.load(std::memory_order_relaxed) == kLoading) woke = true;
    }
    if (woke) ps2::wake_render_thread();
}

void fail(const char *reason) {
    ps2::halt(reason);
    MAIN_THREAD_ASYNC_EM_ASM({
        if (typeof Module.onHalt === 'function') Module.onHalt(UTF8ToString($0));
    }, reason);
}

std::uint32_t wait_for_fetch(Slot &s) {
    std::uint32_t state = s.state.load();
    if (state == kReady || state == kFailed) return state;
    const double began = emscripten_get_now();
    g_disc_wait_started.store(began);
    g_disc_wait_active.fetch_add(1);
    g_disc_wait_count.fetch_add(1);
    do {
        emscripten_futex_wait(&s.state, state, INFINITY);
        state = s.state.load();
    } while (state != kReady && state != kFailed);
    const double ended = emscripten_get_now();
    const auto elapsed = static_cast<std::uint64_t>(std::max(0.0, ended - began) * 1000.0);
    g_disc_wait_us.fetch_add(elapsed);
    auto maximum = g_disc_max_wait_us.load();
    while (elapsed > maximum && !g_disc_max_wait_us.compare_exchange_weak(maximum, elapsed)) {
    }
    g_disc_wait_ended.store(ended);
    g_disc_wait_active.fetch_sub(1);
    return state;
}

// Only the current cache window can be pinned at once. Each completed
// copy releases one slot for the next chunk of an oversized transfer.
std::uint64_t window_end(std::uint64_t first, std::uint64_t last) { return std::min(last, first + g_active_slots - 1); }

const Slot *chunk(std::uint64_t index, std::uint64_t last) {
    const auto end = window_end(index, last);
    Slot *s = want(index, nullptr, index, end);
    if (!s) {
        // A seek can find every reusable slot still loading. Only this
        // thread retags slots, so a completed fetch stays evictable.
        Slot *oldest = nullptr;
        for (std::uint32_t i = 0; i < g_active_slots; ++i) {
            Slot &slot = g_slots[i];
            if (slot.index >= index && slot.index <= end) continue;
            if (slot.state.load() != kLoading) {
                oldest = nullptr;
                break;
            }
            if (!oldest || slot.used < oldest->used) oldest = &slot;
        }
        if (oldest) wait_for_fetch(*oldest);
        s = want(index, nullptr, index, end);
    }
    advance(index);
    // A cache hit may be the oldest ready slot. Keep it reserved while
    // prefetch allocates other slots, until read_disc has copied its bytes.
    read_ahead(std::max(index, g_last_chunk), s, index, end);
    while (s) {
        if (wait_for_fetch(*s) == kReady) {
            s->used = ++g_use_clock;
            return s;
        }
        if (s->attempts >= 4) break;
        usleep(100000);
        s->state.store(kWanted, std::memory_order_release);
        dispatch_fetch(*s);
        ps2::wake_render_thread();
    }
    fail("Could not read the game disc. Check your connection and reload.");
    return nullptr;
}

bool disc_ready(std::uint64_t offset, std::size_t size) {
    // Match read_disc's short read at EOF. The guest polls this probe
    // before copying and would wait forever for an out-of-range chunk.
    if (!size || offset >= g_disc_size) return true;
    const std::uint64_t first = offset / kChunk;
    const auto last = window_end(first, (offset + std::min<std::uint64_t>(size, g_disc_size - offset) - 1) / kChunk);
    bool ready = true;
    // Preserve the whole requested range when it fits. Larger reads
    // start once the first window is ready and stream the rest in read_disc.
    for (std::uint64_t index = first; index <= last; ++index) {
        Slot *s = want(index, nullptr, first, last);
        if (s && s->state.load(std::memory_order_acquire) == kFailed) {
            if (s->attempts >= 4) {
                fail("Could not read the game disc. Check your connection and reload.");
                return false;
            }
            s->state.store(kWanted, std::memory_order_release);
            dispatch_fetch(*s);
            ps2::wake_render_thread();
        }
        ready = ready && s && s->state.load(std::memory_order_acquire) == kReady;
        advance(index);
    }
    read_ahead(std::max(last, g_last_chunk), nullptr, first, last);
    return ready;
}

std::size_t read_disc(std::uint64_t offset, void *out, std::size_t size) {
    if (!size || offset >= g_disc_size) return 0;
    const std::uint64_t last = (offset + std::min<std::uint64_t>(size, g_disc_size - offset) - 1) / kChunk;
    std::size_t done = 0;
    auto *to = static_cast<std::uint8_t *>(out);
    while (done < size && offset + done < g_disc_size) {
        const std::uint64_t at = offset + done;
        // Copied chunks can be reused; only the unread range remains reserved.
        const Slot *c = chunk(at / kChunk, last);
        if (!c) break;
        const std::size_t within = static_cast<std::size_t>(at % kChunk);
        const std::size_t take = std::min<std::size_t>(size - done, c->size - within);
        std::memcpy(to + done, c->data + within, take);
        done += take;
    }
    return done;
}

void wait_while_paused() {
    while (g_paused.load()) {
        g_pause_acknowledged.store(g_pause_request.load());
        usleep(10000);
    }
    g_pause_acknowledged.store(0);
}

void configure_audio_reserve(bool surface, bool split_presenter) {
    // The surface path covers the 40 ms pacing gate plus a refresh and
    // packet margin. The split presenter can also hold up the producer for
    // two further refreshes while its three queued images drain. Keep the
    // smaller legacy budget when neither presentation path is active.
    // Two additional 128-frame output quanta cover a one-quantum
    // scheduling shortfall and keep one complete quantum in reserve.
    g_split_presenter = split_presenter;
    g_audio_target_frames = split_presenter ? 4864.0 : surface ? 3072.0 : 1920.0;
}

void push_audio(const std::int16_t *samples, std::size_t frames) {
    // The usual SPU packet is 32 frames. Bound larger callers too, reserving
    // enough output capacity before consuming input rather than dropping PCM.
    for (std::size_t offset = 0; offset < frames;) {
        const std::size_t count = std::min<std::size_t>(frames - offset, 32);
        const auto required = ps2::audio::PeakLimiter::max_output_frames(ps2::audio::RateConverter::max_output_frames(count));
        std::uint32_t write = g_audio.write.load(std::memory_order_relaxed);
        std::uint32_t read = g_audio.read.load(std::memory_order_acquire);
        bool waited = false;
        while (kAudioFrames - (write - read) < required) {
            if (!waited) {
                ++g_audio_capacity_waits;
                waited = true;
            }
            if (g_paused.load())
                wait_while_paused();
            else
                usleep(1000);
            read = g_audio.read.load(std::memory_order_acquire);
        }
        // This runs on the emulation worker at packet boundaries. With 80 ms
        // of PCM in reserve, yield at most once near the next 60 Hz refresh.
        // A slot release ends the wait immediately, even if it races the futex.
        if (g_share_display && write - read >= 80 * 48) {
            static std::uint32_t yielded = 0;
            const auto wait = g_display_wait.load();
            if ((wait & 1u) && wait != yielded) {
                const double elapsed = emscripten_get_now() - g_last_capacity.load();
                if (elapsed >= 14.0 && elapsed < 20.0) {
                    yielded = wait;
                    emscripten_futex_wait(&g_display_wait, wait, std::min(4.0, 20.0 - elapsed));
                    read = g_audio.read.load(std::memory_order_acquire);
                }
            }
        }
        const double target = g_audio_target_frames;
        // Normal field-to-field variation keeps the gentle clock correction.
        // Once more than a field is missing, recover the reserve faster so
        // another scheduling delay doesn't exhaust it. Keep the same slew
        // filter and +/-0.5% rate bound, including during a full underrun.
        const double deficit = target - (write - read);
        const double recovery = target > 1920.0 ? 3.0 * std::max(0.0, deficit - 800.0) : 0.0;
        const double error = std::clamp((deficit + recovery) / target, -1.0, 1.0);
        const double desired = 1.0 + 0.005 * error;
        g_audio_ratio += (desired - g_audio_ratio) * (0.02 * count / 32.0);
        g_audio_peak_deviation = std::max(g_audio_peak_deviation, std::abs(g_audio_ratio - 1.0));
        const std::uint32_t start_write = write;
        const std::uint32_t write_limit = read + kAudioFrames;
        const auto output = [&](float left, float right) {
            if (write == write_limit) std::abort(); // Reservation invariant, never silently overwrite.
            const double lx = static_cast<double>(left) * 32768.0;
            const double rx = static_cast<double>(right) * 32768.0;
            const long l = static_cast<long>(lx >= 0.0 ? lx + 0.5 : lx - 0.5);
            const long r = static_cast<long>(rx >= 0.0 ? rx + 0.5 : rx - 0.5);
            const auto at = (write & (kAudioFrames - 1)) * 2;
            if (__builtin_expect(static_cast<unsigned long>(l + 32768L) <= 65535UL &&
                                 static_cast<unsigned long>(r + 32768L) <= 65535UL, 1)) {
                g_audio.samples[at] = static_cast<std::int16_t>(l);
                g_audio.samples[at + 1] = static_cast<std::int16_t>(r);
            } else {
                ++g_audio_clipped_frames;
                g_audio.samples[at] = static_cast<std::int16_t>(std::clamp(l, -32768L, 32767L));
                g_audio.samples[at + 1] = static_cast<std::int16_t>(std::clamp(r, -32768L, 32767L));
            }
            ++write;
        };
        const bool valid = g_audio_converter.process(samples + offset * 2, count, g_audio_ratio, [&](float left, float right) {
            if (!g_audio_limiter.push(left, right, output)) std::abort();
        });
        if (!valid) std::abort();
        g_audio_output_frames += static_cast<std::uint32_t>(write - start_write);
        g_audio_source_frames += count;
        g_audio.write.store(write, std::memory_order_release);
        // Independent atomic counters are diagnostic samples, not a coherent
        // multi-field snapshot. They add no worker messages or worklet work.
        g_audio_rate_stats[0].store(static_cast<double>(g_audio_source_frames), std::memory_order_relaxed);
        g_audio_rate_stats[1].store(static_cast<double>(g_audio_output_frames), std::memory_order_relaxed);
        g_audio_rate_stats[2].store(g_audio_ratio, std::memory_order_relaxed);
        g_audio_rate_stats[3].store(g_audio_peak_deviation, std::memory_order_relaxed);
        g_audio_rate_stats[4].store(static_cast<double>(g_audio_clipped_frames), std::memory_order_relaxed);
        g_audio_rate_stats[5].store(static_cast<double>(g_audio_capacity_waits), std::memory_order_relaxed);
        g_audio_rate_stats[6].store(g_audio_limiter.minimum_gain(), std::memory_order_relaxed);
        g_audio_rate_stats[7].store(g_audio_limiter.maximum_input_peak(), std::memory_order_relaxed);
        g_audio_rate_stats[8].store(static_cast<double>(g_audio_limiter.limited_frames()), std::memory_order_relaxed);
        g_audio_rate_stats[9].store(target, std::memory_order_relaxed);
        offset += count;
    }
}

double audio_queued_ms() {
    // A separate observer can be preempted while both counters advance. Read
    // the consumer first so it cannot overtake an older producer snapshot.
    // Bound a stale snapshot if the observer slept through a full ring.
    const std::uint32_t read = g_audio.read.load();
    const std::uint32_t write = g_audio.write.load();
    return static_cast<double>(std::min(write - read, g_audio.capacity)) / 48.0;
}

double g_next_frame = 0.0;
std::atomic<double> g_emulation_idle{0.0}, g_render_idle{0.0};

void pace() {
    ps2::post_present(g_split_presenter && g_audio.active.load());
    if (g_paused.load()) {
        wait_while_paused();
        g_next_frame = 0.0;
    }
    if (g_audio.active.load()) {
        // Pace against the same reserve as the converter. A separate larger
        // ceiling lets resume build excess latency that later drains away.
        // Acknowledge pauses here and recheck the reserve after resume too.
        // This thread owns write, so its release point stays fixed while
        // parked. Publish it before sampling read. A concurrent consumption
        // either satisfies the budget or makes the futex comparison fail.
        const auto write = g_audio.write.load();
        const auto target = static_cast<std::uint32_t>(g_audio_target_frames);
        g_audio.wake_at.store(write - target);
        for (;;) {
            if (g_paused.load()) {
                wait_while_paused();
                continue;
            }
            const auto read = g_audio.read.load();
            if (write - read <= target) break;
            // Bound recovery if the browser suspends the audio worklet.
            emscripten_futex_wait(&g_audio.read, read, 16.0);
        }
        g_next_frame = 0.0;
        return;
    }
    const double period = ps2::g_options.pal ? 20.0 : 1000.0 / 59.94;
    const double now = emscripten_get_now();
    if (g_next_frame == 0.0 || now - g_next_frame > 200.0) g_next_frame = now;
    g_next_frame += period;
    if (g_next_frame > now) usleep(static_cast<useconds_t>((g_next_frame - now) * 1000.0));
}

void on_vblank() {
    const double start = emscripten_get_now();
    pace();
    g_emulation_idle.store(g_emulation_idle.load(std::memory_order_relaxed) + emscripten_get_now() - start,
                           std::memory_order_relaxed);
}

struct Launch {
    std::vector<std::string> args;
};

void *emulate(void *data) {
    struct Finished {
        ~Finished() { g_emulation_active.store(false); }
    } finished;
    ps2web_require_sync_worker();
    // Trigger deferred Wasm compilation before the first game frame. Only
    // explicit no-op entries are called, on a worker so the page stays usable.
    // Repeated guarded entries also give optimizing compilers time to work
    // before the first game frame. No guest instructions or memory accesses run.
    ps2::warm_generated_code(262144);
    const Launch &launch = *static_cast<const Launch *>(data);
    if (!g_disc_size || !ps2::disc::open("disc", g_disc_size, read_disc, disc_ready)) {
        fail("Could not open the game disc. Check your connection and reload.");
        return nullptr;
    }
    std::uint32_t entry = 0;
    // Omit the parser from releases without a configured patch file.
#if defined(PS2_WEB_HAS_PATCHES) || defined(PS2_DEVELOPER_TOOLS)
    ps2::load_patches("/game/patches.txt");
#endif
    if (!ps2::load_elf("/game/core.elf", entry)) {
        fail("Could not load the game executable. Reload to try again.");
        return nullptr;
    }
    // Boot inputs have been copied into guest RAM, launch arguments and patches.
    // Remove every preload view: even boot.txt can retain the ELF's shared buffer.
    std::remove("/game/core.elf");
    std::remove("/game/boot.txt");
#if defined(PS2_WEB_HAS_PATCHES) || defined(PS2_DEVELOPER_TOOLS)
    std::remove("/game/patches.txt");
#endif
    ps2::boot(entry, launch.args);
#ifdef PS2_DEVELOPER_TOOLS
    if (g_state_url) {
        const double size = ps2web_url_size(g_state_url);
        std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
        if (size <= 0 || ps2web_url_read(g_state_url, data.data(), size) != size || !ps2::load_state(data.data(), data.size())) {
            fail("Could not load the game state. Remove the state option and reload.");
            return nullptr;
        }
    }
#endif
    ps2::run();
    MAIN_THREAD_ASYNC_EM_ASM({
        if (typeof Module.onHalt === 'function')
            Module.onHalt(UTF8ToString($0));
    }, ps2::halt_reason().c_str());
    return nullptr;
}

} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void ps2web_start_fetch(int slot) {
    if (static_cast<unsigned>(slot) >= kSlots) return;
    Slot &s = g_slots[slot];
    if (s.state.load(std::memory_order_acquire) != kLoading) return;
    ps2web_fetch(g_disc_url, static_cast<double>(s.index * kChunk), static_cast<int>(s.size), s.data, &s.state, &s.attempts);
}

extern "C" EMSCRIPTEN_KEEPALIVE const void *ps2web_pad_input() { return g_pads; }

extern "C" EMSCRIPTEN_KEEPALIVE void ps2web_neutral_pads() {
    for (auto &pad : g_pads) pad.neutral();
}

extern "C" EMSCRIPTEN_KEEPALIVE int ps2web_rumble(int pad) { return ps2::pad_rumble(pad); }

extern "C" EMSCRIPTEN_KEEPALIVE void ps2web_pause(int paused) {
    g_paused.store(paused != 0);
    // A rapid resume/pause must not reuse the previous acknowledgement.
    if (paused) {
        ++g_pause_request;
        emscripten_futex_wake(&g_audio.read, 1);
        ps2web_release_presenter();
    }
}

extern "C" EMSCRIPTEN_KEEPALIVE int ps2web_pause_ready() {
    // No guest thread can acknowledge a failed startup. Its card filesystem
    // is already quiescent and must remain recoverable from the error screen.
    return g_paused.load() && (!g_emulation_active.load() || g_pause_acknowledged.load() == g_pause_request.load());
}

extern "C" EMSCRIPTEN_KEEPALIVE int ps2web_card_pending() { return ps2::memory_card_pending(); }
extern "C" EMSCRIPTEN_KEEPALIVE const void *ps2web_card_pending_address() {
    // The page uses Atomics.load on this byte in the shared Wasm heap, without
    // waiting for a worker telemetry tick or notification before pagehide.
    static_assert(sizeof(std::atomic<bool>) == 1 && std::atomic<bool>::is_always_lock_free);
    return ps2::memory_card_pending_flag();
}

extern "C" EMSCRIPTEN_KEEPALIVE void ps2web_resize(int width, int height) {
    ps2::resize_window(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
}

// Independent samples; callers must not treat these fields as one snapshot.
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_disc_wait_stats(int which) {
    switch (which) {
    case 0: return static_cast<double>(g_disc_wait_count.load());
    case 1: return static_cast<double>(g_disc_wait_us.load()) / 1000.0;
    case 2: return static_cast<double>(g_disc_max_wait_us.load()) / 1000.0;
    case 3: return static_cast<double>(g_disc_wait_active.load());
    case 4: return g_disc_wait_started.load();
    case 5: return g_disc_wait_ended.load();
    default: return 0.0;
    }
}
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_gpu_ms() { return ps2::gpu_busy_ms(); }
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_frames() { return static_cast<double>(ps2::frames_run()); }
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_primitives() { return static_cast<double>(ps2::primitives_drawn()); }
extern "C" EMSCRIPTEN_KEEPALIVE void *ps2web_audio_ring() { return &g_audio; }
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_audio_queued_ms() { return audio_queued_ms(); }
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_audio_rate_stats(int which) {
    return which >= 0 && which < 10 ? g_audio_rate_stats[which].load() : 0.0;
}
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_vu_interpreted() { return static_cast<double>(ps2::vu1_interpreted_calls()); }
extern "C" EMSCRIPTEN_KEEPALIVE double ps2web_idle_ms(int which) {
    if (which == 2) return ps2::vu_thread_idle_ms();
    return which ? g_render_idle.load(std::memory_order_relaxed) : g_emulation_idle.load(std::memory_order_relaxed);
}
static double g_status_buf[12]{};
extern "C" EMSCRIPTEN_KEEPALIVE double *ps2web_sample_status() {
    g_status_buf[0] = static_cast<double>(ps2::frames_run());
    g_status_buf[1] = static_cast<double>(ps2::primitives_drawn());
    g_status_buf[2] = ps2::gpu_busy_ms();
    g_status_buf[3] = g_emulation_idle.load(std::memory_order_relaxed);
    g_status_buf[4] = g_render_idle.load(std::memory_order_relaxed);
    g_status_buf[5] = ps2::vu_thread_idle_ms();
    g_status_buf[6] = static_cast<double>(ps2::vu1_interpreted_calls());
    g_status_buf[7] = static_cast<double>(ps2web_pause_ready());
    g_status_buf[8] = static_cast<double>(ps2::memory_card_pending());
    g_status_buf[9] = static_cast<double>(ps2::pad_rumble(0));
    g_status_buf[10] = static_cast<double>(ps2::pad_rumble(1));
    g_status_buf[11] = audio_queued_ms();
    return g_status_buf;
}

int main(int argc, char **argv) {
    static Launch launch;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--arg" && i + 1 < argc)
            launch.args.push_back(argv[++i]);
        else if (a == "--frames" && i + 1 < argc)
            ps2::g_options.max_frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--widescreen")
            ps2::g_options.widescreen = true;
        else if (a == "--press" && i + 1 < argc) {
            ps2::Press press;
            if (ps2::parse_press(argv[++i], press)) ps2::g_options.presses.push_back(press);
        }
    }
    if (launch.args.empty()) {
        std::string boot = "/game/core.elf";
        if (std::FILE *f = std::fopen("/game/boot.txt", "rb")) {
            char text[256] = {};
            const std::size_t n = std::fread(text, 1, sizeof text - 1, f);
            std::fclose(f);
            std::string line(text, n);
            line.erase(line.find_last_not_of(" \r\n\t") + 1);
            if (!line.empty()) boot = line;
        }
        launch.args.push_back(boot);
    }
    g_disc_size = static_cast<std::uint64_t>(ps2web_disc_size());
    g_disc_url = ps2web_disc_url();
#ifdef PS2_DEVELOPER_TOOLS
    g_state_url = ps2web_state_url();
#endif
    ps2::g_options.fast_boot = EM_ASM_INT({ return Module.fastBoot ? 1 : 0; }) != 0;
    ps2::g_options.full_visual_effects = EM_ASM_INT({ return Module.fullEffects ? 1 : 0; }) != 0;
    g_share_display = EM_ASM_INT({ return Module.shareDisplay ? 1 : 0; }) != 0;
    ps2::g_options.on_vblank = on_vblank;
    ps2::set_pad_sampler([](int port) { g_pads[port].sample(port, g_pad_sequence[port]); });
#ifdef PS2_DEVELOPER_TOOLS
    ps2::g_options.on_vu_program = [](const std::string &name, const std::uint8_t *code, std::size_t size) {
        static bool unsupported = false;
        if (unsupported) return;
        const int status = ps2web_save_program(name.c_str(), code, static_cast<int>(size));
        if (status == 200 || status == 201)
            std::fprintf(stderr, "[web] saved VU1 program %s\n", name.c_str());
        else
            unsupported = true;
    };
#endif
    if (!EM_ASM_INT({ return Module.noCard ? 1 : 0; })) {
        ps2::g_options.memcard_path = "/memcard/Mcd001.ps2";
        ps2::g_options.on_memcard_saved = [] {
            MAIN_THREAD_ASYNC_EM_ASM({ if (Module.ps2CardSaved) Module.ps2CardSaved(); });
        };
        ps2::g_options.on_memcard_save_failed = [] {
            MAIN_THREAD_ASYNC_EM_ASM({ if (Module.ps2CardSaveFailed) Module.ps2CardSaveFailed(); });
        };
    }
    ps2::audio::RateConverter::prepare();
    ps2::set_audio_sink(push_audio);
    register_generated_code();
    register_generated_vu();

    if (!ps2::init_graphics()) {
        fail("Hardware graphics could not start. Reload to try again.");
        return 1;
    }
    const int requested_slots = EM_ASM_INT({ return Module.discCacheSlots | 0; });
    if (requested_slots >= 16 && static_cast<std::uint32_t>(requested_slots) <= kSlots)
        g_active_slots = static_cast<std::uint32_t>(requested_slots);
    const bool no_surface = EM_ASM_INT({ return Module.noSurface ? 1 : 0; });
    bool copy = EM_ASM_INT({ return Module.presentCopy ? 1 : 0; });
    bool surface = false;
    if (!copy && !no_surface) {
        ps2::WindowTarget target;
        target.kind = ps2::WindowTarget::Canvas;
        target.selector = "#canvas";
        target.width = static_cast<std::uint32_t>(EM_ASM_INT({ return Module.canvas.width; }));
        target.height = static_cast<std::uint32_t>(EM_ASM_INT({ return Module.canvas.height; }));
        surface = ps2::attach_window(target);
    }
    copy = copy || (!surface && !no_surface);
    configure_audio_reserve(surface, EM_ASM_INT({ return Module.pixelProducer ? 1 : 0; }) != 0);
    std::fprintf(stderr, "[web] %s\n",
                 surface ? "presenting through WebGPU"
                 : copy  ? "presenting through a 2D canvas copy"
                         : "not presenting");

    ps2::start_render_thread();
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 4u << 20);
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        pthread_t vu_thread;
        if (pthread_create(
                &vu_thread, &attr,
                [](void *) -> void * {
                    ps2web_require_sync_worker();
                    ps2::run_vu_thread();
                    return nullptr;
                },
                nullptr) != 0) {
            std::fprintf(stderr, "[web] cannot start the VU thread\n");
            return 1;
        }
    }
    pthread_t thread;
    g_emulation_active.store(true);
    if (pthread_create(&thread, &attr, emulate, &launch) != 0) {
        g_emulation_active.store(false);
        std::fprintf(stderr, "[web] cannot start the emulation thread\n");
        return 1;
    }
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> blit = [](const std::uint32_t *rgba, std::uint32_t width,
                                                                                             std::uint32_t height) {
        ps2web_blit(rgba, static_cast<int>(width), static_cast<int>(height), ps2::g_options.widescreen ? 1 : 0);
    };
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> none;
    const std::function<void()> wait_shown = [] {
        // Audio consumption clocks the EE worker. With low reserve, only
        // wait to release a full queue if the expected refresh leaves headroom.
        const double audio_ms = audio_queued_ms();
        const bool capacity_only = g_audio.active.load() && audio_ms < 40.0;
        if (capacity_only && !ps2web_wait_capacity_safe(audio_ms)) return;
        if (!capacity_only && !ps2web_should_wait_shown(audio_ms)) return;
        const double start = emscripten_get_now();
        const bool full = g_share_display && audio_ms >= 80 && ps2web_wait_capacity_safe(audio_ms);
        if (full) g_display_wait.fetch_add(1);
        ps2web_wait_shown(capacity_only ? 1 : 0);
        if (full) {
            g_last_capacity.store(emscripten_get_now());
            g_display_wait.fetch_add(1);
            emscripten_futex_wake(&g_display_wait, 1);
        }
        g_render_idle.store(g_render_idle.load(std::memory_order_relaxed) + emscripten_get_now() - start,
                            std::memory_order_relaxed);
    };
    for (;;) {
        bool displayed = false;
        constexpr double slice_ms = 6.0;
        const ps2::Rendered rendered = ps2::render_pending(surface, copy ? blit : none, wait_shown, slice_ms, &displayed);
        if (rendered == ps2::Rendered::presented && ps2web_frame_done(displayed, slice_ms)) wait_shown();
        // Presentation already schedules a refresh wait before the next
        // image. Prepare its queued work immediately; another posted task
        // here can be delayed by input and waste that frame's render time.
        if (rendered == ps2::Rendered::busy) {
            ps2::browser_yield();
        } else if (rendered == ps2::Rendered::idle) {
            const double start = emscripten_get_now();
            ps2::wait_render_work(50);
            g_render_idle.store(g_render_idle.load(std::memory_order_relaxed) + emscripten_get_now() - start,
                                std::memory_order_relaxed);
        }
    }
}
