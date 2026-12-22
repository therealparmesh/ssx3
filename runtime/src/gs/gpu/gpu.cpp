#include "gpu.hpp"
#include "coverage.hpp"
#include "hw_raster_wgsl.hpp"
#include "readback_cache.hpp"
#include "recovery_log.hpp"
#include "transfer_range.hpp"
#include "upload_history.hpp"
#include "ps2/system.hpp"

#include <webgpu/webgpu.h>
#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#else
#include <emscripten.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <string>

#ifdef __EMSCRIPTEN__
EM_JS_DEPS(ps2_webgpu_futures, "$WebGPU");
EM_JS_DEPS(ps2_webgpu_frame_clock, "$ps2webFrameClock,$ps2webSurfacePresenter");
EM_JS_DEPS(ps2_webgpu_submission, "$ps2webSubmitCommand");
EM_JS_DEPS(ps2_webgpu_upload_buffers, "$ps2webUploadBuffers");
// Consume the existing command stream synchronously, one Wasm crossing per pass.
// The caller owns the offset word. WebGPU copies it during setBindGroup.
EM_JS(void, ps2_webgpu_encode_pass,
      (WGPUComputePassEncoder encoder, WGPUBindGroup binding, WGPUBindGroup ro_binding, unsigned ro_mask,
       const WGPUComputePipeline *pipelines, const void *commands, unsigned count, unsigned stride, unsigned *offset), {
    const pass = WebGPU.getJsObject(encoder), group = WebGPU.getJsObject(binding), roGroup = WebGPU.getJsObject(ro_binding);
    const words = HEAPU32, dynamic = offset >>> 2, table = pipelines >>> 2;
    let current = -1, at = commands >>> 2;
    for (let n = 0; n < count; ++n, at += 4) {
        const pipeline = words[at];
        if (pipeline !== current) {
            pass.setPipeline(WebGPU.getJsObject(words[table + pipeline]));
            current = pipeline;
        }
        words[dynamic] = words[at + 3] * stride;
        pass.setBindGroup(0, ((ro_mask >>> pipeline) & 1) ? roGroup : group, words, dynamic, 1);
        const x = words[at + 1], y = words[at + 2];
        if (x && y) pass.dispatchWorkgroups(x, y, 1);
    }
});
// Batch consecutive hardware raster draws within one render pass into a single crossing.
EM_JS(void, ps2_webgpu_encode_hw_pass,
      (WGPURenderPassEncoder encoder, WGPUBindGroup binding, const WGPURenderPipeline *pipelines,
       const void *params, unsigned param_stride_words, const void *commands, unsigned count), {
    const pass = WebGPU.getJsObject(encoder);
    pass.setBindGroup(0, WebGPU.getJsObject(binding));
    const words = HEAPU32, table = pipelines >>> 2;
    const pbase = params >>> 2;
    let curPipe = -1, curFix = -1, at = commands >>> 2;
    for (let n = 0; n < count; ++n, at += 4) {
        const param = words[at + 3];
        const pat = pbase + param * param_stride_words;
        const p8 = words[pat + 8];
        const pk = p8 & 0xFFFF;
        if (pk !== curPipe) {
            pass.setPipeline(WebGPU.getJsObject(words[table + pk]));
            curPipe = pk;
        }
        if (pk >= 512 && pk < 2560) {
            const fix = p8 >>> 16;
            if (fix !== curFix) {
                const f = fix / 128;
                pass.setBlendConstant([f, f, f, 1]);
                curFix = fix;
            }
        }
        const sxy = words[pat + 6], swh = words[pat + 7];
        pass.setScissorRect(sxy & 0xFFFF, sxy >>> 16, swh & 0xFFFF, swh >>> 16);
        pass.draw(words[at + 2], 1, words[at + 1], param);
    }
});
EM_JS(void, ps2_webgpu_submit, (WGPUQueue queue, WGPUCommandBuffer command), { ps2webSubmitCommand(WebGPU.getJsObject(queue), WebGPU.getJsObject(command));
});
EM_JS(int, ps2_webgpu_stage_uploads, (WGPUDevice device, WGPUCommandEncoder encoder, WGPUBuffer data_target, WGPUBuffer params_target,
                                    const void *data, std::uint32_t data_bytes, const void *params, std::uint32_t params_bytes), {
    Module.presentIfDue?.();
    if (!Module.stagedUploads) return 0;
    if (Module.failed || Module.stoppedForReload) { Module.uploadBuffers?.dispose(); return 0; }
    const uploads = Module.uploadBuffers ||= ps2webUploadBuffers(WebGPU.getJsObject(device), Module.bufferedSurface);
    return uploads.stage(WebGPU.getJsObject(encoder), WebGPU.getJsObject(data_target), WebGPU.getJsObject(params_target),
                         HEAPU8, data, data_bytes, params, params_bytes);
});
EM_JS(void, ps2_webgpu_uploads_submitted, (int token), {
    if (token) Module.uploadBuffers.submitted(token);
});
// A single mapped view supplies the packed runs. Acquire it before writing
// any snapshot bytes, so a rejected read leaves the last checkpoint intact.
EM_JS(bool, ps2_webgpu_read_checkpoint,
      (WGPUBuffer buffer, void *destination, const unsigned *runs, unsigned count, unsigned bytes), {
    let source;
    try {
        source = new Uint8Array(WebGPU.getJsObject(buffer).getMappedRange(0, bytes));
    } catch (_) {
        return false;
    }
    const heap = HEAPU8, words = HEAPU32;
    let at = runs >>> 2, cursor = 0;
    for (let i = 0; i < count; ++i, at += 2) {
        const end = cursor + words[at + 1];
        heap.set(source.subarray(cursor, end), destination + words[at]);
        cursor = end;
    }
    return true;
});
EM_JS(void, ps2_webgpu_manage_futures, (), {
    const state = WebGPU.Internals;
    if (state.ps2ManagedFutures) return;
    state.ps2ManagedFutures = true;
    // Emdawnwebgpu's bundled bridge retains settled promises until WaitAny
    // consumes them. ProcessEvents and spontaneous callbacks never do so.
    // Install before creating the instance, while the future table is empty.
    // A dictionary also avoids a growing array length for monotonic IDs.
    state.futures = Object.create(null);
    state.futureInsert = (id, promise) => {
        const finish = () => {
            // The operation's native completion callback has already run.
            // WaitAny explicitly treats an absent ID as completed; an active
            // waiter keeps its own promise reference until this resolves.
            delete state.futures[id];
            return id;
        };
        // The bridge reports success/failure through its native callback,
        // while this promise resolves to the completed ID in either case.
        state.futures[id] = promise.then(finish, finish);
    };
});

EM_JS(void, ps2_webgpu_queue_frame,
      (std::uintptr_t device_ptr, std::uintptr_t queue_ptr, std::uintptr_t pipeline_ptr, std::uintptr_t tex_pipeline_ptr,
       std::uintptr_t sampler_ptr, std::uintptr_t pixels_ptr, std::uint32_t width, std::uint32_t height,
       std::uint32_t current, std::uint32_t previous, int blend, int wide), {
    if (!Module.surfaceFrames) {
        const device = WebGPU.getJsObject(device_ptr);
        const queue = WebGPU.getJsObject(queue_ptr);
        const pipeline = WebGPU.getJsObject(pipeline_ptr);
        const texPipeline = tex_pipeline_ptr ? WebGPU.getJsObject(tex_pipeline_ptr) : null;
        const sampler = sampler_ptr ? WebGPU.getJsObject(sampler_ptr) : null;
        const texLayout = texPipeline ? texPipeline.getBindGroupLayout(0) : null;
        const pixels = WebGPU.getJsObject(pixels_ptr);
        const canvas = Module.canvas;
        const context = canvas.getContext('webgpu');
        const layout = pipeline.getBindGroupLayout(0);
        const frames = Module.surfaceFrames = [];
        const free = Module.surfaceFree = [{}, {}, {}];
        // Four field addresses rotate through the scratch buffer. Keep the
        // display bindings on that cycle, independent of the three queued
        // frames. Check all inputs even after a dropped frame or resize.
        let slot = 0;
        let texs = [], texViews = [], texW = 0, texH = 0, lastCurrent = -1, lastTexIdx = 0;
        const fields = Array.from({ length: 4 }, () => {
            const uniform = device.createBuffer({ size: 32, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST });
            const group = device.createBindGroup({ layout, entries: [
                { binding: 0, resource: { buffer: pixels } },
                { binding: 1, resource: { buffer: uniform, size: 32 } },
            ] });
            return { uniform, group, params: new Uint32Array(8), texBundles: null };
        });
        const attachment = { view: null, loadOp: 'clear', storeOp: 'store',
            clearValue: { r: 0, g: 0, b: 0, a: 1 } };
        const descriptor = { colorAttachments: [attachment] };
        const clock = Module.surfaceClock = ps2webFrameClock();
        let lastTarget;
        ps2webSurfacePresenter(frames, clock, () => {
            if (!frames.length) return false;
            let frame;
            try {
                // A timer and the next animation callback can share a canvas
                // texture. Never overwrite it or surrender a queued field twice.
                const target = context.getCurrentTexture();
                if (target === lastTarget) return false;
                lastTarget = target;
                frame = frames.shift();
                const across = frame.wide ? 16 : 4, down = frame.wide ? 9 : 3;
                const scale = Math.min(canvas.width / across, canvas.height / down);
                const w = scale * across, h = scale * down;
                const field = fields[slot];
                slot = (slot + 1) & 3;
                const p = field.params, vw = Math.floor(w), vh = Math.floor(h);
                if (p[0] !== frame.width || p[1] !== frame.height || p[2] !== frame.current ||
                    p[3] !== frame.previous || p[4] !== frame.blend || p[5] !== vw || p[6] !== vh) {
                    p[0] = frame.width; p[1] = frame.height;
                    p[2] = frame.current; p[3] = frame.previous; p[4] = frame.blend;
                    p[5] = vw; p[6] = vh;
                    queue.writeBuffer(field.uniform, 0, p);
                }
                const useTex = Boolean(texPipeline && sampler && frame.width > 0 && frame.height > 0 && (frame.width & 63) === 0);
                const encoder = device.createCommandEncoder();
                let execBundles;
                if (useTex) {
                    if (texW !== frame.width || texH !== frame.height) {
                        for (const t of texs) t.destroy();
                        texs = [0, 1].map(() => device.createTexture({
                            size: { width: frame.width, height: frame.height },
                            format: 'rgba8unorm',
                            usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.TEXTURE_BINDING,
                        }));
                        texViews = texs.map((t) => t.createView());
                        texW = frame.width;
                        texH = frame.height;
                        Module.surfaceTextures = texs;
                        for (const f of fields) f.texBundles = null;
                        lastCurrent = -1;
                    }
                    const texIdx = lastCurrent === frame.previous ? 1 - lastTexIdx : 0;
                    const prevIdx = 1 - texIdx;
                    encoder.copyBufferToTexture(
                        { buffer: pixels, offset: frame.current * 4, bytesPerRow: frame.width * 4, rowsPerImage: frame.height },
                        { texture: texs[texIdx] },
                        { width: frame.width, height: frame.height }
                    );
                    if (frame.blend && lastCurrent !== frame.previous) {
                        encoder.copyBufferToTexture(
                            { buffer: pixels, offset: frame.previous * 4, bytesPerRow: frame.width * 4, rowsPerImage: frame.height },
                            { texture: texs[prevIdx] },
                            { width: frame.width, height: frame.height }
                        );
                    }
                    lastCurrent = frame.current;
                    lastTexIdx = texIdx;
                    if (!field.texBundles) {
                        field.texBundles = [0, 1].map((idx) => {
                            const grp = device.createBindGroup({ layout: texLayout, entries: [
                                { binding: 1, resource: { buffer: field.uniform, size: 32 } },
                                { binding: 2, resource: texViews[idx] },
                                { binding: 3, resource: texViews[1 - idx] },
                                { binding: 4, resource: sampler },
                            ] });
                            const bundle = device.createRenderBundleEncoder({ colorFormats: [target.format] });
                            bundle.setPipeline(texPipeline);
                            bundle.setBindGroup(0, grp);
                            bundle.draw(3);
                            return bundle.finish();
                        });
                    }
                    execBundles = [field.texBundles[texIdx]];
                } else {
                    if (!field.bundles) {
                        const bundle = device.createRenderBundleEncoder({ colorFormats: [target.format] });
                        bundle.setPipeline(pipeline);
                        bundle.setBindGroup(0, field.group);
                        bundle.draw(3);
                        field.bundles = [bundle.finish()];
                    }
                    execBundles = field.bundles;
                }
                attachment.view = target.createView();
                let pass;
                try { pass = encoder.beginRenderPass(descriptor); } finally { attachment.view = null; }
                pass.setViewport((canvas.width - w) / 2, (canvas.height - h) / 2, w, h, 0, 1);
                pass.executeBundles(execBundles);
                pass.end();
                ps2webSubmitCommand(queue, encoder.finish());
                Module.surfacePresentedAt = performance.now();
                if (Module.onPresent) Module.onPresent();
                return true;
            } catch (error) {
                if (Module.onHalt) Module.onHalt('The graphics connection was lost. Export your memory card, then reload.');
                return false;
            } finally {
                if (frame) free.push(frame);
            }
        });
    }
    // Four GPU fields hold three queued images and the oldest image's previous
    // field for deinterlacing. Queue ordering protects a field already submitted
    // for display before the producer reuses it; no pixels return to the CPU.
    const frame = Module.surfaceFree.pop() || Module.surfaceFrames.shift();
    frame.width = width;
    frame.height = height;
    frame.current = current;
    frame.previous = previous;
    frame.blend = blend;
    frame.wide = wide;
    Module.surfaceFrames.push(frame);
});
#endif

extern const char kGsShader[];
extern const char kBlitShader[];

namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);
}

namespace ps2::gs::gpu {

namespace {

#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
// File captures and shutdown counters belong to developer builds. The small
// optional GPU timing query used by the player's debug view stays available.
constexpr bool kDiagnostics = false;
#else
constexpr bool kDiagnostics = true;
#endif

enum Pipeline {
    kUpload,
    kCopyRead,
    kCopyWrite,
    kLoadClut,
    kDisplay,
    kRaster,
    kResolve,
    kSnapshot,
    kDecode,
    kDecodedRaster,
    kComputePipelines,
    kHwImportColor = kComputePipelines,
    kHwImportDepth,
    kHwDraw,
    kHwExport,
    kHwDisplay,
    kHwAtlasPack,
    kPipelines
};
constexpr std::uint32_t kRoPipelineMask =
    (1u << kCopyRead) | (1u << kLoadClut) | (1u << kDisplay) | (1u << kResolve) | (1u << kSnapshot) | (1u << kDecode);

const char *const kEntryPoints[kPipelines] = {"upload",  "copy_read", "copy_write", "load_clut",    "display",         "raster",
                                              "resolve", "snapshot",  "decode",     "raster",       "hw_import_color", "hw_import_depth",
                                              "hw_draw", "hw_export", "hw_display", "hw_atlas_pack"};

constexpr std::uint32_t kParamStride = 256;
// Only GPU dynamic offsets require a 256-byte stride. Bound the payload at
// construction so a new shader argument cannot silently disappear on replay.
constexpr unsigned kParamWords = 9;
using Params = std::array<std::uint32_t, kParamWords>;
static_assert(sizeof(Params) <= kParamStride);
constexpr std::uint32_t kClutSlots = 2048;
constexpr std::uint32_t kClutEntries = 512;
// Geometry stays in draw order. The high half of word 0 and both
// halves of word 12 point into a batch-local vertex attribute table.
constexpr std::uint32_t kPrimWords = 13;
constexpr unsigned primitive_kind(const std::uint32_t *rec) { return (rec[11] >> 24) & 3u; }
constexpr unsigned setup_index_of(const std::uint32_t *rec) { return rec[0] & 0xFFFFu; }
constexpr unsigned attribute_index(const std::uint32_t *rec, unsigned vertex) {
    return vertex == 2 ? rec[0] >> 16 : (rec[12] >> (16 * vertex)) & 0xFFFFu;
}
constexpr std::uint32_t kSetupWords = 25;
constexpr std::uint32_t kDecodedWords = 4u << 20;
constexpr std::uint32_t kDecodePrims = 64;

Mode g_mode = Mode::off;
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
std::uint64_t g_dispatches[kPipelines] = {}, g_submits = 0;
#endif

ReadbackCache g_readback_cache;
WGPUInstance g_instance = nullptr;
WGPUAdapter g_adapter = nullptr;
WGPUSurface g_surface = nullptr;
WGPUTextureFormat g_surface_format = WGPUTextureFormat_Undefined;
WGPUPresentMode g_present_mode = WGPUPresentMode_Fifo;
std::uint32_t g_surface_width = 0, g_surface_height = 0;
WGPURenderPipeline g_blit = nullptr, g_blit_tex_pipeline = nullptr;
WGPUBindGroup g_blit_group = nullptr, g_blit_tex_group[2] = {};
WGPUBindGroupLayout g_blit_tex_layout = nullptr;
WGPUSampler g_blit_sampler = nullptr;
WGPUTexture g_blit_tex[2] = {};
WGPUTextureView g_blit_tex_view[2] = {};
std::uint32_t g_blit_tex_w = 0, g_blit_tex_h = 0;
WGPUBuffer g_blit_params = nullptr;
struct BlitTexCopy {
    std::uint32_t width = 0, height = 0, offset = 0, slot = 0, prev_offset = 0;
    bool copy_prev = false;
};
std::uint32_t g_blit_tex_last_offset = ~0u, g_blit_tex_last_slot = 0;
std::uint32_t g_field = 0, g_last_width = 0, g_last_height = 0;
bool g_have_previous = false;
bool g_buffered_surface = false;
#ifdef __EMSCRIPTEN__
bool g_staged_uploads = false;
#endif
std::uint32_t g_scale = 1, g_scale_bias = 15, g_copy_words = 1u << 20, g_field_words = 1u << 19;

std::uint32_t field_base(std::uint32_t field) { return g_copy_words + (field & (g_buffered_surface ? 3u : 1u)) * g_field_words; }

bool g_timestamps = false;
bool g_dual_source = false;
WGPUQuerySet g_queries = nullptr;
WGPUBuffer g_query_resolve = nullptr, g_query_read = nullptr;
bool g_query_pending = false, g_query_ready = false;
std::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0;
WGPUDevice g_device = nullptr;
WGPUQueue g_queue = nullptr;
WGPUBuffer g_vram = nullptr, g_tables = nullptr, g_params = nullptr, g_data = nullptr, g_clut = nullptr, g_scratch = nullptr,
           g_readback = nullptr, g_decoded = nullptr;
std::uint32_t g_decoded_used = 0;
bool g_rendered[512] = {};
bool g_decode = true;
std::uint64_t g_params_size = 0, g_data_size = 0, g_readback_size = 0;
WGPUBindGroupLayout g_layout = nullptr, g_ro_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr, g_ro_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr, g_ro_group = nullptr;
WGPUComputePipeline g_pipelines[kComputePipelines] = {};

struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
};

#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
struct CommandInfo {
    std::size_t index;
    std::uint32_t values[8];
};
std::vector<CommandInfo> g_command_info;
std::FILE *g_profile_out = nullptr;
std::uint64_t g_profile_from = 0, g_profile_to = 0;
WGPUQuerySet g_profile_queries = nullptr;
WGPUBuffer g_profile_resolve = nullptr, g_profile_read = nullptr;
#endif

std::vector<Command> g_commands;
std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
struct Arena {
    std::unique_ptr<std::uint32_t[]> words;
    std::size_t used = 0, capacity = 0;

    std::uint32_t *grow(std::size_t count, std::size_t minimum = 1u << 20) {
        if (used + count > capacity) {
            std::size_t next = std::max(capacity * 2, minimum);
            while (next < used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (used) std::memcpy(bigger.get(), words.get(), used * 4);
            words = std::move(bigger);
            capacity = next;
        }
        std::uint32_t *at = words.get() + used;
        used += count;
        return at;
    }
    std::size_t size() const { return used; }
    bool empty() const { return !used; }
    void clear() { used = 0; }
    std::uint32_t *data() { return words.get(); }
    const std::uint32_t *data() const { return words.get(); }
    std::uint32_t &operator[](std::size_t i) { return words[i]; }
} g_arena;
std::uint32_t g_clut_slot = 0, g_clut_loads = 0, g_texflushes = 0;

// A 64-bit mask covers native VRAM in 64 KiB chunks, including guest
// ranges whose addresses wrap at the end of VRAM. Scaled samples for one
// native chunk remain contiguous in the WebGPU buffer.
struct DirtyVram {
    static constexpr unsigned chunk = kMemorySize / 64;
    std::uint64_t bits = 0;

    void add(std::uint64_t lo, std::uint64_t hi) {
        if (hi <= lo) return;
        const auto count = (hi - 1) / chunk - lo / chunk + 1;
        bits |= count >= 64 ? ~0ull : std::rotl((1ull << count) - 1, static_cast<int>((lo / chunk) % 64));
    }

    template <class Fn> void visit(Fn fn) const {
        auto pending = bits;
        while (pending) {
            const auto first = std::countr_zero(pending);
            const auto count = std::countr_one(pending >> first);
            fn(first * chunk, count * chunk);
            if (first + count == 64) break;
            pending &= ~0ull << (first + count);
        }
    }
};

#ifdef __EMSCRIPTEN__
// A device loss invalidates even buffers that were mapped successfully.
// Keep a CPU checkpoint and a bounded, ordered log of writes since it.
// Only the split presenter uses this path. No readback waits in normal play.
struct Recovery {
    struct Record {
        std::uint32_t start, words, params, commands, offset;
    };
    struct SnapshotHw {
        bool active = false, fb_valid = false, z_valid = false;
        std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0, native_w = 0, native_h = 0;
        std::uint64_t fb_lo = 0, fb_hi = 0, z_lo = 0, z_hi = 0;
    };
    struct SnapshotDecode {
        std::uint32_t key[9];
        std::uint32_t offset;
        std::uint32_t atlas_xy;
    };
    // Keep the original 12 MiB reserve for in-flight checkpoints. Only
    // allocate the pages touched by writes, including during slow maps.
    static constexpr unsigned threshold = 4u << 20; // 16 MiB
    static constexpr unsigned capacity = threshold + (3u << 20);
    RecoveryLog<capacity> log;
    std::unique_ptr<std::uint32_t[]> snapshot;
    SnapshotHw pending_hw{}, snapshot_hw{};
    std::vector<SnapshotDecode> pending_decodes, snapshot_decodes;
    std::uint32_t pending_atlas_x = 0, pending_atlas_y = 0, pending_atlas_row_h = 0;
    std::uint32_t snapshot_atlas_x = 0, snapshot_atlas_y = 0, snapshot_atlas_row_h = 0;
    DirtyVram dirty{~0ull}, captured;
    unsigned capture_bytes = 0;
    std::vector<Record> records;
    WGPUBuffer staging = nullptr;
    WGPUFuture future{};
    unsigned used = 0, cut = 0, slot = 0, pending_slot = 0;
    bool enabled = false, lost = false, attempted = false, valid = true, pending = false;
    bool complete = false, mapped = false, overflow = false, have_snapshot = false;

    void append(const std::uint32_t *data, unsigned words, unsigned offset, bool batch) {
        if (!enabled || overflow) return;
        const unsigned params = batch ? g_param_records.size() : 0;
        const unsigned commands = batch ? g_commands.size() : 0;
        const unsigned extra = params * kParamWords + commands * (sizeof(Command) / 4);
        if (words > capacity - used || extra > capacity - used - words || records.size() >= 65536) {
            overflow = true;
            return;
        }
        records.push_back({used, words, params, commands, offset});
        log.write(used, data, words);
        used += words;
        if (batch) {
            for (unsigned i = 0; i < params; ++i) log.write(used + i * kParamWords, g_param_records[i].data(), kParamWords);
            log.write(used + params * kParamWords, g_commands.data(), commands * (sizeof(Command) / 4));
            used += extra;
        }
    }
} recovery;
bool restore_device();
bool map_failed = false;

// Firefox can reject pending maps before it resolves device.lost. Stop
// issuing work in that interval so the journal cannot outrun its checkpoint.
// An ordinary rejected map must not trigger a device replacement.
EM_ASYNC_JS(void, ps2_webgpu_wait_loss, (WGPUDevice device), {
    let timer;
    try {
        await Promise.race([WebGPU.getJsObject(device).lost,
            new Promise(resolve => { timer = setTimeout(resolve, 250); })]);
    } finally { clearTimeout(timer); }
});

bool check_device() {
    if (map_failed && recovery.enabled && !recovery.lost) ps2_webgpu_wait_loss(g_device);
    map_failed = false;
    return !recovery.lost || restore_device();
}
#endif

struct Image {
    bool active = false;
    std::uint32_t dbp = 0, dbw = 0, dpsm = 0, dsax = 0, dsay = 0, rrw = 0, total = 0, done = 0, bpp = 32, lead_bits = 0, id = 0;
    std::vector<std::uint8_t> pending;
} g_image;
std::uint32_t g_image_ids = 0;

// Primitive records normally go straight into the submission arena. Store
// offsets because growing the arena can move its allocation. A texture
// upload or an early texture decode can interrupt an unfinished run.
struct PrimitiveRun {
    std::size_t first = 0, words = 0;
    // Start an interrupted run at 16 KiB. Uninterrupted runs still write
    // directly into the submission arena without allocating a second buffer.
    static constexpr std::size_t kSpillWords = 4096;
    Arena spill;

    bool empty() const { return !words; }
    std::size_t size() const { return words; }
    const std::uint32_t *data() const { return spill.empty() ? g_arena.data() + first : spill.data(); }

    void append(const std::uint32_t *record) {
        if (spill.empty()) {
            if (!words) first = g_arena.size();
            assert(first + words == g_arena.size());
            std::memcpy(g_arena.grow(kPrimWords), record, kPrimWords * sizeof(*record));
        } else {
            std::memcpy(spill.grow(kPrimWords, kSpillWords), record, kPrimWords * sizeof(*record));
        }
        words += kPrimWords;
    }

    void before_upload() {
        if (!words || !spill.empty()) return;
        assert(first + words == g_arena.size());
        std::memcpy(spill.grow(words, kSpillWords), g_arena.data() + first, words * sizeof(std::uint32_t));
        g_arena.used = first;
    }

    std::uint32_t seal() {
        if (!spill.empty()) {
            first = g_arena.size();
            std::memcpy(g_arena.grow(words), spill.data(), words * sizeof(std::uint32_t));
            spill.clear();
        }
        return static_cast<std::uint32_t>(first);
    }
};

using VertexAttributes = std::array<std::uint32_t, 4>;

struct AttributeTable {
    static constexpr std::size_t capacity = 1u << 16;
    std::unique_ptr<std::uint32_t[]> words;
    std::uint32_t used = 0;
    std::array<std::uint32_t, 3> previous{};
    unsigned previous_count = 0, previous_width = 0;

    template <unsigned Width> std::array<std::uint32_t, 3> append(const VertexAttributes *vertices, unsigned count) {
        if (!words) words = std::make_unique_for_overwrite<std::uint32_t[]>(capacity);
        std::array<std::uint32_t, 3> indices{};
        const unsigned available = previous_width == Width ? previous_count : 0;
        std::uint32_t *base = words.get();
        // A triangle strip normally keeps the last two vertices. Compare
        // the full attributes so a new color or texture coordinate still
        // starts a distinct record even when positions are shared.
        unsigned first = 0;
        if constexpr (Width == 4) {
            if (count == 3 && available == 3 && std::memcmp(base + previous[1], vertices[0].data(), Width * sizeof(*base)) == 0 &&
                std::memcmp(base + previous[2], vertices[1].data(), Width * sizeof(*base)) == 0) {
                indices[0] = previous[1];
                indices[1] = previous[2];
                first = 2;
            }
        }
        for (unsigned v = first; v < count; ++v) {
            const auto &vert = vertices[v];
            const auto matches = [&](std::uint32_t offset) {
                const std::uint32_t *p = base + offset;
                if constexpr (Width == 1)
                    return p[0] == vert[0];
                else if constexpr (Width == 2)
                    return p[0] == vert[0] && p[1] == vert[1];
                else
                    return std::memcmp(p, vert.data(), Width * sizeof(*base)) == 0;
            };
            unsigned i = 0;
            while (i < available && !matches(previous[i])) ++i;
            if (i < available) {
                indices[v] = previous[i];
                continue;
            }
            // A strip prefix was already searched in the preceding triangle.
            i = first ? v : 0;
            while (i < v && !matches(indices[i])) ++i;
            if (i < v) {
                indices[v] = indices[i];
            } else {
                assert(used + Width <= capacity);
                indices[v] = used;
                std::uint32_t *dst = base + used;
                if constexpr (Width == 1) {
                    dst[0] = vert[0];
                } else if constexpr (Width == 2) {
                    dst[0] = vert[0];
                    dst[1] = vert[1];
                } else {
                    dst[0] = vert[0];
                    dst[1] = vert[1];
                    dst[2] = vert[2];
                    dst[3] = vert[3];
                }
                used += Width;
            }
        }
        previous = indices;
        previous_count = count;
        previous_width = Width;
        return indices;
    }

    void clear() {
        used = 0;
        previous_count = 0;
    }
};

struct Batch {
    PrimitiveRun prims;
    AttributeTable attributes;
    std::vector<std::uint32_t> setups;
    // Consecutive primitives share a setup. Record boundaries only for
    // hardware candidates so flushing never needs to rescan the vertices.
    std::vector<std::uint32_t> setup_starts;
    std::uint32_t setup_count = 0;
    // Setups before this boundary already own immutable decoded pixels.
    std::uint32_t prepared_setups = 0, prepared_prims = 0;
    int independent_rows = 0;
    std::uint64_t key = ~0ull, setup_version = 0;
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool zte = false, zwrite = false, hw_eligible = true;
    std::uint32_t texflushes = 0;
    int rx0 = -2, ry0 = -2, rx1 = -2, ry1 = -2;
    bool rz = false;
    Range fb_range, z_range;
} g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, clut = ~0u;
    std::uint64_t attr = ~0ull, version = 0;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
    Range tex;
    bool hw_eligible = false;
} g_setup_cache;

// Uploads and CLUT loads run before the pending primitive batch unless they touch memory it reads or writes.
std::vector<PreOp> g_pre;
std::vector<Range> g_batch_reads;

int g_tiles_per_row = 128;
std::vector<std::uint32_t> g_tile_count(128 * 128), g_tile_fill(128 * 128);
std::vector<std::uint32_t> g_touched;

WGPUStringView view(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24:
    case PSMZ24: return 24;
    case PSMCT16:
    case PSMCT16S:
    case PSMZ16:
    case PSMZ16S: return 16;
    case PSMT8:
    case PSMT8H: return 8;
    case PSMT4:
    case PSMT4HL:
    case PSMT4HH: return 4;
    default: return 32;
    }
}

void submit_command(WGPUCommandBuffer command) {
#ifdef __EMSCRIPTEN__
    ps2_webgpu_submit(g_queue, command);
#else
    wgpuQueueSubmit(g_queue, 1, &command);
#endif
}

void submit_copy(WGPUBuffer source, WGPUBuffer target, std::uint64_t bytes, std::uint64_t offset = 0) {
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, target, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    submit_command(cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
}

// Hazard checks conservatively cover everything from the buffer base
// through the last page. Moving the lower corner cannot change that range.
Range region(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x1, int y1) { return pages(bp, bw, psm, 0, 0, x1, y1); }

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16:
    case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

std::uint32_t push_params(const Params &values) {
    auto &record = g_param_records.emplace_back();
    std::memcpy(record.data(), values.data(), sizeof(Params));
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}

// Each load produces a fresh slot until submission. An earlier draw can
// only read an older slot, so a later load can join the previous dispatch
// if no intervening write touched its source. Keep the records in place.
// Word 10 links them across unrelated uploads and draws in the arena.
struct PaletteBatch {
    static constexpr unsigned limit = 32;
    DirtyVram writes;
    std::uint32_t param = ~0u, tail = 0;

    void append(std::uint32_t offset, std::uint32_t count, DirtyVram sources) {
        if (param != ~0u && !(sources.bits & writes.bits) && g_param_records[param][1] + count <= limit &&
            g_arena[tail + 1] == g_arena[offset]) {
            g_arena[tail + 10] = offset;
            g_param_records[param][1] += count;
        } else {
            writes = {};
            param = push_params({offset, count});
            g_commands.push_back({kLoadClut, 1, 1, param});
        }
        tail = offset + (count - 1) * 12;
    }
} g_palettes;

// WebGPU guarantees 65535 workgroups per dimension. Balance the rows
// so only the last row has padding, bounded by the number of rows - 1.
struct DispatchGrid {
    std::uint32_t width, height;
};

constexpr DispatchGrid dispatch_grid(std::uint32_t groups) {
    if (!groups) return {0, 0};
    const auto rows = 1u + (groups - 1u) / 65535u;
    return {1u + (groups - 1u) / rows, rows};
}

void dispatch_linear(Pipeline p, std::uint32_t items, std::uint32_t param) {
    const std::uint32_t groups = (items + 63) / 64;
    if (!groups) return;
    const auto grid = dispatch_grid(groups);
    g_commands.push_back({p, grid.width, grid.height, param});
}

// Keep repeated uploads without reserving 16 MiB each on CPU and GPU.
// Oversized or evicted payloads retain the exact arena upload path.
constexpr std::uint32_t kCacheWords = 1u << 20;
constexpr std::size_t kCacheMinBytes = 256;

struct CacheEntry {
    std::uint64_t key;
    std::uint32_t offset, words;
    std::size_t bytes;
    std::uint64_t used;
};

struct CacheIndex {
    struct Slot {
        std::uint64_t key = 0;
        CacheEntry *entry = nullptr;
    };
    std::vector<Slot> slots;
    std::size_t count = 0;

    void clear() {
        slots.clear();
        count = 0;
    }

    static std::size_t bucket(std::uint64_t key, std::size_t mask) { return static_cast<std::size_t>(key ^ (key >> 33)) & mask; }

    void grow() {
        const std::size_t next = slots.empty() ? 1024 : slots.size() * 2;
        const std::size_t mask = next - 1;
        std::vector<Slot> fresh(next);
        for (const Slot &s : slots) {
            if (!s.entry) continue;
            std::size_t i = bucket(s.key, mask);
            while (fresh[i].entry) i = (i + 1) & mask;
            fresh[i] = s;
        }
        slots.swap(fresh);
    }

    void insert(std::uint64_t key, CacheEntry *entry) {
        if (slots.empty() || (count + 1) * 2 > slots.size()) grow();
        const std::size_t mask = slots.size() - 1;
        std::size_t i = bucket(key, mask);
        while (slots[i].entry) i = (i + 1) & mask;
        slots[i] = {key, entry};
        ++count;
    }

    void erase(std::uint64_t key, const CacheEntry *entry) {
        if (slots.empty()) return;
        const std::size_t mask = slots.size() - 1;
        std::size_t i = bucket(key, mask);
        while (slots[i].entry) {
            if (slots[i].key == key && slots[i].entry == entry) {
                --count;
                std::size_t j = (i + 1) & mask;
                while (slots[j].entry) {
                    const std::size_t natural = bucket(slots[j].key, mask);
                    if (((i - natural) & mask) < ((j - natural) & mask)) {
                        slots[i] = slots[j];
                        i = j;
                    }
                    j = (j + 1) & mask;
                }
                slots[i].entry = nullptr;
                return;
            }
            i = (i + 1) & mask;
        }
    }
};

WGPUBuffer g_cache = nullptr;
std::unique_ptr<std::uint32_t[]> g_cache_copy;
std::deque<CacheEntry> g_cache_ring;
CacheIndex g_cache_index;
UploadHistory<> g_cache_seen;
std::uint32_t g_cache_head = 0, g_cache_flushed = 0;

// The CPU mirror is contiguous until the ring wraps. No dispatch can
// observe these bytes before submit. Keep the individual undo records.
void flush_cache_writes() {
    if (g_cache_flushed == g_cache_head) return;
    wgpuQueueWriteBuffer(g_queue, g_cache, g_cache_flushed * 4, g_cache_copy.get() + g_cache_flushed, (g_cache_head - g_cache_flushed) * 4);
    g_cache_flushed = g_cache_head;
}

std::uint64_t g_serial = 1;

std::uint64_t content_key(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = static_cast<std::uint64_t>(n) * 0x9E3779B97F4A7C15ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 0xBF58476D1CE4E5B9ull;
    };
    const std::size_t step = std::max<std::size_t>(8, (n / 64) & ~static_cast<std::size_t>(7));
    std::uint64_t v;
    for (std::size_t i = 0; i + 8 <= n; i += step) {
        std::memcpy(&v, p + i, 8);
        mix(v);
    }
    v = 0;
    std::memcpy(&v, p + n - std::min<std::size_t>(n, 8), std::min<std::size_t>(n, 8));
    mix(v);
    return h;
}

bool cache_find(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    if (g_cache_index.slots.empty()) return false;
    const std::size_t mask = g_cache_index.slots.size() - 1;
    for (std::size_t i = CacheIndex::bucket(key, mask); g_cache_index.slots[i].entry; i = (i + 1) & mask) {
        if (g_cache_index.slots[i].key != key) continue;
        CacheEntry &e = *g_cache_index.slots[i].entry;
        if (e.bytes != n || std::memcmp(g_cache_copy.get() + e.offset, bytes, n) != 0) continue;
        e.used = g_serial;
        offset = e.offset;
        return true;
    }
    return false;
}

bool cache_insert(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto words = static_cast<std::uint32_t>((n + 3) / 4 + 1);
    if (words > kCacheWords / 4) return false;
    const auto evict_front = [] {
        CacheEntry &front = g_cache_ring.front();
        if (front.used == g_serial) return false;
        g_cache_index.erase(front.key, &front);
        g_cache_ring.pop_front();
        return true;
    };
    if (g_cache_head + words > kCacheWords) {
        while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head)
            if (!evict_front()) return false;
        flush_cache_writes();
        g_cache_flushed = g_cache_head = 0;
    }
    // Entries behind the write head are still live and do not overlap this
    // append. On wrap the head is zero, so only then do low offsets retire.
    while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head && g_cache_ring.front().offset < g_cache_head + words)
        if (!evict_front()) return false;
    offset = g_cache_head;
    std::uint32_t *to = g_cache_copy.get() + offset;
#ifdef __EMSCRIPTEN__
    // Save overwritten cache bytes. Undo writes backwards on loss, then
    // replay them in submission order, including wraps of the cache ring.
    recovery.append(to, words, offset, false);
#endif
    to[words - 1] = 0;
    to[words - 2] = 0;
    std::memcpy(to, bytes, n);
    g_cache_ring.push_back({key, offset, words, n, g_serial});
    g_cache_index.insert(key, &g_cache_ring.back());
    g_cache_head += words;
    if (g_cache_head - g_cache_flushed >= (64u << 10)) flush_cache_writes();
    return true;
}

std::uint32_t arena_append(const void *bytes, std::size_t size) {
    const std::uint32_t offset = static_cast<std::uint32_t>(g_arena.size());
    const std::size_t words = (size + 3) / 4 + 1;
    std::uint32_t *to = g_arena.grow(words);
    to[words - 2] = 0;
    to[words - 1] = 0;
    std::memcpy(to, bytes, size);
    return offset;
}

float u2f(std::uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// A batch holds at most 65536 primitives. Preserve their order directly
// in the spans, including primitives with no covered tile rows.
struct Span {
    std::uint32_t first;
    std::uint16_t length, primitive;
};
std::vector<Span> g_spans;

unsigned add_spans(const std::uint32_t *rec, std::uint16_t primitive) {
    const auto lo = rec[2], hi = rec[3];
    unsigned total = 0;
    const auto append = [&](int y, int left, int right) {
        const auto first = static_cast<std::uint32_t>(y * g_tiles_per_row + left);
        const auto length = static_cast<std::uint16_t>(right - left + 1);
        g_spans.push_back({first, length, primitive});
        total += length;
    };
    const int sc = static_cast<int>(g_scale);
    const int tx0 = static_cast<int>((lo & 0xFFFFu) * g_scale) >> 4, ty0 = static_cast<int>((lo >> 16) * g_scale) >> 4;
    const int tx1 = static_cast<int>((hi & 0xFFFFu) * g_scale + g_scale - 1u) >> 4,
              ty1 = static_cast<int>((hi >> 16) * g_scale + g_scale - 1u) >> 4;
    const auto whole = [&] {
        for (int ty = ty0; ty <= ty1; ++ty) append(ty, tx0, tx1);
    };
    if (primitive_kind(rec) != 0 || tx1 - tx0 < 2) {
        whole();
        return total;
    }
    float x[3], y[3];
    for (unsigned i = 0; i < 3; ++i) {
        x[i] = static_cast<float>(static_cast<int>(rec[4 + i] & 0xffffu) - static_cast<int>(rec[7] & 0xffffu)) * 0.0625f;
        y[i] = static_cast<float>(static_cast<int>(rec[4 + i] >> 16) - static_cast<int>(rec[7] >> 16)) * 0.0625f;
    }
    const float inv = u2f(rec[10]);
    static const int kEdges[3][2] = {{1, 2}, {2, 0}, {0, 1}};
    float m[3], q[3];
    int kind[3];
    for (int e = 0; e < 3; ++e) {
        const int a = kEdges[e][0], b = kEdges[e][1];
        const float ca = (y[a] - y[b]) * inv, cb = (x[b] - x[a]) * inv, cc = (x[a] * y[b] - x[b] * y[a]) * inv;
        if (!std::isfinite(ca) || !std::isfinite(cb) || !std::isfinite(cc)) {
            whole();
            return total;
        }
        kind[e] = ca > 0.0f ? 1 : ca < 0.0f ? -1 : 0;
        if (kind[e]) {
            const float inv_ca = -1.0f / ca;
            m[e] = cb * inv_ca;
            q[e] = cc * inv_ca;
        } else {
            m[e] = cb;
            q[e] = cc;
        }
    }
    const float span = 16.0f / static_cast<float>(sc);
    const float inv_span = static_cast<float>(sc) * 0.0625f;
    for (int ty = ty0; ty <= ty1; ++ty) {
        const float y0 = static_cast<float>(ty) * span - 1.0f, y1 = static_cast<float>(ty + 1) * span + 1.0f;
        float left = -1e30f, right = 1e30f;
        bool empty = false;
        for (int e = 0; e < 3; ++e) {
            if (kind[e] == 0) {
                const float hi_a = m[e] >= 0.0f ? m[e] * y1 : m[e] * y0;
                empty = empty || hi_a + q[e] < 0.0f;
            } else if (kind[e] > 0) {
                const float lo_a = m[e] >= 0.0f ? m[e] * y0 : m[e] * y1;
                left = std::max(left, lo_a + q[e]);
            } else {
                const float hi_a = m[e] >= 0.0f ? m[e] * y1 : m[e] * y0;
                right = std::min(right, hi_a + q[e]);
            }
        }
        left -= 1.0f;
        right += 1.0f;
        if (empty || left > right) continue;
        const int rx0 = std::max(tx0, static_cast<int>(std::floor(std::max(left, -1.0f) * inv_span)));
        const int rx1 = std::min(tx1, static_cast<int>(std::floor(std::min(right, 4096.0f) * inv_span)));
        if (rx0 <= rx1) append(ty, rx0, rx1);
    }
    return total;
}

bool reads_own_word(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3], tpsm = setup[14];
    if (primitive_kind(rec) != 1 || (setup[0] & (16u | 16384u)) != 16u || setup[12] != setup[1] || setup[13] != setup[2]) return false;
    float f[4];
    std::memcpy(f, rec + 4, sizeof f);
    const auto uv0 = g_batch.attributes.words[attribute_index(rec, 0) + 1];
    const auto uv1 = g_batch.attributes.words[attribute_index(rec, 1) + 1];
    const float u0 = uv0 & 0xFFFFu, v0 = uv0 >> 16, u1 = uv1 & 0xFFFFu, v1 = uv1 >> 16;
    const float du = (u1 - u0) / 16.0f, dv = (v1 - v0) / 16.0f;
    if (f[2] == 0.0f || f[3] == 0.0f || std::fabs(du - f[2]) > 0.0005f * std::fabs(f[2]) ||
        std::fabs(dv - f[3]) > 0.0005f * std::fabs(f[3]))
        return false;
    const int x0 = static_cast<int>(rec[2] & 0xFFFFu), y0 = static_cast<int>(rec[2] >> 16), x1 = static_cast<int>(rec[3] & 0xFFFFu),
              y1 = static_cast<int>(rec[3] >> 16);
    const auto texel = [](float a, float b, float origin, float span, int p) {
        return static_cast<int>(std::floor((a + (b - a) * ((static_cast<float>(p) - origin) / span)) / 16.0f));
    };
    for (const int y : {y0, y1})
        if (texel(v0, v1, f[1], f[3], y) != y) return false;
    const int ox = texel(u0, u1, f[0], f[2], x0) - x0;
    if (texel(u0, u1, f[0], f[2], x1) - x1 != ox) return false;
    const auto wide = [](std::uint32_t psm) {
        return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH;
    };
    if (ox == 0) return tpsm == fpsm || (wide(fpsm) && wide(tpsm));
    const bool half = fpsm == PSMCT16 || fpsm == PSMCT16S;
    return half && tpsm == fpsm && (ox == 8 || ox == -8) && x1 - x0 < 8 && (x0 & 8) == (x1 & 8) && ((x0 ^ 8) == x0 + ox);
}

// A framebuffer copy can use a power-of-two texture that extends into
// the next buffer. Bound its reads by the clipped samples, both when
// deciding whether to end a batch and when taking feedback snapshots.
bool copy_read_range(const std::uint32_t *rec, const std::uint32_t *setup, std::uint32_t uv0, std::uint32_t uv1, Range &out) {
    if (g_scale != 1 || ((setup[7] >> 24) & 15u) != 5u) return false;
    const bool linear = (setup[0] & 16384u) != 0;
    const int x = copy_texel_max(u2f(rec[4]), u2f(rec[6]), rec[3] & 65535u, uv0 & 65535u, uv1 & 65535u, 1 << (setup[15] & 255u), linear);
    const int y = copy_texel_max(u2f(rec[5]), u2f(rec[7]), rec[3] >> 16, uv0 >> 16, uv1 >> 16, 1 << (setup[15] >> 8), linear);
    if (x < 0 || y < 0) return false;
    out = region(setup[12], setup[13], setup[14], x, y);
    return out.hi <= kMemorySize;
}

Range read_range(const std::uint32_t *rec, const std::uint32_t *setup, const Range &whole, bool no_wrap) {
    if (primitive_kind(rec) != 1 || !(setup[0] & 16u)) return whole;
    const auto uv0 = g_batch.attributes.words[attribute_index(rec, 0) + 1];
    const auto uv1 = g_batch.attributes.words[attribute_index(rec, 1) + 1];
    Range used;
    if (no_wrap && copy_read_range(rec, setup, uv0, uv1, used)) return used;
    const unsigned a = uv0 & 0xFFFFu, b = uv0 >> 16, c = uv1 & 0xFFFFu, d = uv1 >> 16;
    const int u0 = static_cast<int>(std::min(a, c) >> 4) - 1, u1 = static_cast<int>((std::max(a, c) + 15) >> 4) + 1;
    const int v0 = static_cast<int>(std::min(b, d) >> 4) - 1, v1 = static_cast<int>((std::max(b, d) + 15) >> 4) + 1;
    const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1),
              th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
    if (u0 < 0 || v0 < 0 || u1 >= tw || v1 >= th) return whole;
    return region(setup[12], setup[13], setup[14], u1, v1);
}

void mark_rendered(const Range &r) {
    g_readback_cache.invalidate(r.lo, r.hi);
    if (g_scale == 1) return;
    if (r.hi > kMemorySize) {
        std::fill(std::begin(g_rendered), std::end(g_rendered), true);
        return;
    }
    for (std::uint64_t at = r.lo & ~8191ull; at < r.hi; at += 8192) g_rendered[(at >> 13) & 511u] = true;
}

bool rendered(const Range &r) {
    for (std::uint64_t at = r.lo & ~8191ull; at < r.hi; at += 8192)
        if (g_rendered[(at >> 13) & 511u]) return true;
    return false;
}

struct Decode {
    std::uint32_t setup, offset, words;
    std::uint32_t w, h, atlas_xy;
    Range range;
};
struct CachedDecode {
    std::uint64_t hash;
    std::uint32_t key[9];
    std::uint32_t offset;
    std::uint32_t atlas_xy;
    Range range;
};
std::vector<Decode> g_decodes;
std::vector<std::uint32_t> g_batch_atlas_xy;
std::vector<CachedDecode> g_decoded_cache;
struct DecodedCacheIndex {
    static constexpr std::uint32_t kEmpty = ~0u;
    std::vector<std::uint32_t> table;

    void clear() { std::fill(table.begin(), table.end(), kEmpty); }

    void rebuild(const std::vector<CachedDecode> &entries) {
        std::size_t cap = 256;
        while (cap < entries.size() * 2 + 1) cap *= 2;
        if (table.size() < cap) table.resize(cap);
        std::fill(table.begin(), table.end(), kEmpty);
        const std::size_t mask = table.size() - 1;
        for (std::uint32_t i = 0; i < entries.size(); ++i) {
            std::size_t slot = static_cast<std::size_t>(entries[i].hash) & mask;
            while (table[slot] != kEmpty) slot = (slot + 1) & mask;
            table[slot] = i;
        }
    }

    const CachedDecode *find(const std::vector<CachedDecode> &entries, std::uint64_t h, const std::uint32_t key[9]) const {
        if (table.empty()) return nullptr;
        const std::size_t mask = table.size() - 1;
        std::size_t slot = static_cast<std::size_t>(h) & mask;
        while (table[slot] != kEmpty) {
            const CachedDecode &c = entries[table[slot]];
            if (c.hash == h && std::memcmp(c.key, key, sizeof(c.key)) == 0) return &c;
            slot = (slot + 1) & mask;
        }
        return nullptr;
    }

    void insert(const std::vector<CachedDecode> &entries, std::uint32_t index) {
        if (table.empty() || entries.size() * 2 > table.size()) {
            rebuild(entries);
            return;
        }
        const std::size_t mask = table.size() - 1;
        std::size_t slot = static_cast<std::size_t>(entries[index].hash) & mask;
        while (table[slot] != kEmpty) slot = (slot + 1) & mask;
        table[slot] = index;
    }
};
DecodedCacheIndex g_decoded_index;
struct LastClut {
    bool valid = false;
    std::uint32_t params[8] = {};
    Range range{};
};
LastClut g_last_clut;

struct HwKey {
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool operator==(const HwKey &) const = default;
};

struct HwTarget {
    bool active = false;
    HwKey key{};
    std::uint32_t native_w = 0, native_h = 0;
    std::uint32_t rt_w = 0, rt_h = 0;
    WGPUTexture color_tex = nullptr, depth_tex = nullptr;
    WGPUTextureView color_view = nullptr, depth_view = nullptr;
    WGPUBindGroup import_color_bg = nullptr, export_bg = nullptr, display_bg = nullptr;
    bool fb_valid = false, z_valid = false;
    bool fb_dirty = false, z_dirty = false;
    std::uint32_t fb_x0 = ~0u, fb_y0 = ~0u, fb_x1 = 0, fb_y1 = 0;
    std::uint32_t z_x0 = ~0u, z_y0 = ~0u, z_x1 = 0, z_y1 = 0;
    Range fb_range{}, z_range{};
};

static constexpr std::uint32_t kHwBlendModes = 9u; // 0=opaque, 1..4=FIX, 5=As add, 6=As rev-sub(aMasked), 7=As lerp(DS), 8=As lerp rev(DS)
static constexpr std::uint32_t kHwDrawPipelines = 512u * kHwBlendModes;
static constexpr std::uint32_t kHwAtlasSize = 2048u;

struct HwState {
    bool enabled = false;
    bool dual_source = false;
    std::uint32_t max_tex_dim = 2048;
    std::uint32_t atlas_x = 0, atlas_y = 0, atlas_row_h = 0;
    WGPUBindGroupLayout import_color_bgl = nullptr;
    WGPUBindGroupLayout import_depth_bgl = nullptr;
    WGPUBindGroupLayout export_bgl = nullptr;
    WGPUBindGroupLayout draw_bgl = nullptr;
    WGPUBindGroupLayout display_bgl = nullptr;
    WGPUBindGroupLayout atlas_pack_bgl = nullptr;
    WGPUPipelineLayout import_color_pl = nullptr;
    WGPUPipelineLayout import_depth_pl = nullptr;
    WGPUPipelineLayout export_pl = nullptr;
    WGPUPipelineLayout draw_pl = nullptr;
    WGPUPipelineLayout display_pl = nullptr;
    WGPUPipelineLayout atlas_pack_pl = nullptr;
    WGPUComputePipeline import_color_pipeline = nullptr;
    WGPURenderPipeline import_depth_pipeline = nullptr;
    WGPUComputePipeline export_pipeline = nullptr;
    WGPUComputePipeline display_pipeline = nullptr;
    WGPUComputePipeline atlas_pack_pipeline = nullptr;
    WGPUShaderModule draw_module = nullptr;
    WGPUShaderModule draw_ds_module = nullptr;
    WGPUTexture atlas_tex = nullptr;
    WGPUTextureView atlas_view = nullptr;
    WGPUSampler atlas_sampler = nullptr;
    WGPUBindGroup import_depth_bg = nullptr;
    WGPUBindGroup draw_bg = nullptr;
    WGPUBindGroup atlas_pack_bg = nullptr;
    WGPURenderPipeline draw_pipelines[kHwDrawPipelines] = {};
    HwTarget target{};
} g_hw;

inline void reset_hw_atlas() {
    g_hw.atlas_x = 0;
    g_hw.atlas_y = 0;
    g_hw.atlas_row_h = 0;
}

inline std::uint32_t alloc_hw_atlas(std::uint32_t w, std::uint32_t h) {
    if (!g_hw.atlas_tex) return 0xFFFFFFFFu;
    const std::uint32_t pw = w + 2u, ph = h + 2u;
    if (pw > kHwAtlasSize || ph > kHwAtlasSize) return 0xFFFFFFFFu;
    if (g_hw.atlas_x + pw > kHwAtlasSize) {
        g_hw.atlas_y += g_hw.atlas_row_h;
        g_hw.atlas_x = 0;
        g_hw.atlas_row_h = 0;
    }
    if (g_hw.atlas_y + ph > kHwAtlasSize) return 0xFFFFFFFFu;
    const std::uint32_t ax = g_hw.atlas_x + 1u;
    const std::uint32_t ay = g_hw.atlas_y + 1u;
    g_hw.atlas_x += pw;
    g_hw.atlas_row_h = std::max(g_hw.atlas_row_h, ph);
    return ax | (ay << 16);
}

void sync_hw_to_vram(bool sync_fb = true, bool sync_z = true) {
    HwTarget &t = g_hw.target;
    if (!t.active) return;
    const bool do_fb = sync_fb && t.fb_dirty;
    const bool do_z = sync_z && t.z_dirty;
    if (!do_fb && !do_z) return;
    const std::uint32_t rt_w = t.native_w * g_scale, rt_h = t.native_h * g_scale;
    std::uint32_t x0 = ~0u, y0 = ~0u, x1 = 0, y1 = 0;
    auto grow = [&](std::uint32_t bx0, std::uint32_t by0, std::uint32_t bx1, std::uint32_t by1) {
        if (bx0 < bx1 && by0 < by1) {
            x0 = std::min(x0, bx0);
            y0 = std::min(y0, by0);
            x1 = std::max(x1, bx1);
            y1 = std::max(y1, by1);
        }
    };
    if (do_fb) grow(t.fb_x0, t.fb_y0, t.fb_x1, t.fb_y1);
    if (do_z) grow(t.z_x0, t.z_y0, t.z_x1, t.z_y1);
    if (x0 >= x1 || y0 >= y1) {
        x0 = 0;
        y0 = 0;
        x1 = rt_w;
        y1 = rt_h;
    } else {
        x0 = std::min(x0, rt_w);
        y0 = std::min(y0, rt_h);
        x1 = std::min(x1, rt_w);
        y1 = std::min(y1, rt_h);
    }
    const std::uint32_t rw = x1 > x0 ? x1 - x0 : 0u;
    const std::uint32_t rh = y1 > y0 ? y1 - y0 : 0u;
    if (rw && rh) {
        const std::uint32_t rt_wh = rt_w | (rt_h << 16);
        const std::uint32_t origin = x0 | (y0 << 16);
        const std::uint32_t size = rw | (rh << 16);
        const std::uint32_t fz = ((do_fb ? 1u : 0u) | (do_z ? 2u : 0u)) | (z_max(t.key.zpsm) << 2);
        const std::uint32_t param = push_params({t.key.fbp, t.key.fbw, t.key.fpsm, t.key.zbp, t.key.zpsm, rt_wh, origin, size, fz});
        // Hardware targets can cover more VRAM than the last draw's bounds.
        g_palettes = {};
        g_commands.push_back({kHwExport, (rw + 7) / 8, (rh + 7) / 8, param});
    }
    if (do_fb) {
        t.fb_dirty = false;
        t.fb_x0 = t.fb_y0 = ~0u;
        t.fb_x1 = t.fb_y1 = 0;
    }
    if (do_z) {
        t.z_dirty = false;
        t.z_x0 = t.z_y0 = ~0u;
        t.z_x1 = t.z_y1 = 0;
    }
}

void sync_hw_range(const Range &r) {
    HwTarget &t = g_hw.target;
    if (!t.active || r.lo >= r.hi) return;
    if (r.hi > kMemorySize) {
        sync_hw_to_vram(true, true);
        return;
    }
    const bool sf = t.fb_dirty && t.fb_range.overlaps(r.lo, r.hi);
    const bool sz = t.z_dirty && t.z_range.overlaps(r.lo, r.hi);
    if (sf || sz) sync_hw_to_vram(sf, sz);
}

void invalidate_hw_range(const Range &r) {
    HwTarget &t = g_hw.target;
    if (!t.active || r.lo >= r.hi) return;
    if (r.hi > kMemorySize) {
        t.fb_valid = false;
        t.z_valid = false;
        return;
    }
    if (t.fb_range.overlaps(r.lo, r.hi)) t.fb_valid = false;
    if (t.z_range.overlaps(r.lo, r.hi)) t.z_valid = false;
}

bool can_hw_display(const DisplaySource &src) {
    const HwTarget &t = g_hw.target;
    if (!g_hw.enabled || !t.active || !t.fb_valid) return false;
#ifdef __EMSCRIPTEN__
    if (recovery.enabled && !recovery.lost && !recovery.pending && (t.fb_dirty || t.z_dirty) &&
        (recovery.overflow || recovery.used >= Recovery::threshold || recovery.records.size() >= 32768))
        return false;
#endif
    if (src.psm != PSMCT32 && src.psm != PSMCT24) return false;
    if (t.key.fbp != src.fbp || t.key.fbw != src.fbw || t.key.fpsm != src.psm) return false;
    if (src.width == 0 || src.height == 0 || src.fbw == 0) return false;
    if (src.dbx + src.width > src.fbw * 64u) return false;
    const std::uint32_t rt_w = t.native_w * g_scale;
    const std::uint32_t rt_h = t.native_h * g_scale;
    const std::uint32_t disp_h = src.halved ? (src.height * g_scale + 1u) / 2u : src.height * g_scale;
    if ((src.dbx + src.width) * g_scale > rt_w) return false;
    if (src.dby * g_scale + disp_h > rt_h) return false;
    return true;
}

void queue_display(const DisplaySource &src, std::uint32_t mode_h, std::uint32_t base = 0) {
    const std::uint32_t disp_h = src.halved ? (src.height * g_scale + 1u) / 2u : src.height * g_scale;
    if (can_hw_display(src)) {
        const HwTarget &t = g_hw.target;
        const std::uint32_t rt_w = t.native_w * g_scale;
        const std::uint32_t rt_h = t.native_h * g_scale;
        const std::uint32_t param = push_params({rt_w, rt_h, 0u, src.dbx, src.dby, src.width, src.height, mode_h, base});
        g_commands.push_back({kHwDisplay, (src.width * g_scale + 15u) / 16u, (disp_h + 15u) / 16u, param});
        return;
    }
    sync_hw_to_vram(true, true);
    const std::uint32_t param = push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, mode_h, base});
    g_commands.push_back({kDisplay, (src.width * g_scale + 7u) / 8u, (disp_h + 7u) / 8u, param});
}

// Classify exact HW alpha blend modes (0=opaque, 1..4=FIX, 5=As add, 6=As rev-sub(aMasked), 7..8=As lerp(DS), ~0u=unsupported).
inline std::uint32_t hw_blend_mode(const std::uint32_t *w, std::uint32_t &out_fix) {
    out_fix = 128u;
    if ((w[0] & 8u) == 0) return 0u;
    const std::uint32_t modes = w[7];
    const std::uint32_t ba_raw = (modes >> 12) & 3u;
    const std::uint32_t bb_raw = (modes >> 14) & 3u;
    const std::uint32_t ba = ba_raw == 3u ? 2u : ba_raw;
    const std::uint32_t bb = bb_raw == 3u ? 2u : bb_raw;
    const std::uint32_t bc = (modes >> 16) & 3u;
    const std::uint32_t bd_raw = (modes >> 18) & 3u;
    const std::uint32_t bd = bd_raw == 3u ? 2u : bd_raw;
    const std::uint32_t fix = w[9];
    // Degenerate blends where (A - B) * C == 0 always yield D regardless of C, FIX, or PABE.
    if ((ba == bb || (bc >= 2u && fix == 0u)) && bd == 0u) return 0u;
    // Require !PABE and COLCLAMP=1 for all active blend modes.
    if ((w[0] & 1024u) != 0 || (w[0] & 2048u) == 0) return ~0u;
    if (bc == 0u) {
        if (ba == 0u && bb == 2u && bd == 1u) return 5u; // Cs * As + Cd (shader premul, exact for As=0..255)
        const bool a_masked = w[3] == PSMCT24 || ((w[4] >> 24) & 0xFFu) == 0xFFu;
        if (ba == 1u && bb == 0u && bd == 2u && a_masked) return 6u; // (Cd - Cs) * As (alpha masked)
        if (g_hw.dual_source) {
            if (ba == 0u && bb == 1u && bd == 1u) return 7u; // (Cs - Cd) * As + Cd (dual-source)
            if (ba == 1u && bb == 0u && bd == 0u) return 8u; // (Cd - Cs) * As + Cs (dual-source)
        }
        return ~0u;
    }
    if (bc < 2u || fix > 128u) return ~0u;
    out_fix = fix;
    if (ba == 0u && bb == 1u && bd == 1u) return 1u; // (Cs - Cd) * fix + Cd
    if (ba == 1u && bb == 0u && bd == 0u) {          // (Cd - Cs) * fix + Cs
        out_fix = 128u - fix;
        return 1u;
    }
    if (ba == 0u && bb == 2u && bd == 1u) return 2u; // Cs * fix + Cd
    if (ba == 2u && bb == 0u && bd == 1u) return 3u; // Cd - Cs * fix
    if (ba == 0u && bb == 2u && bd == 2u) return 4u; // Cs * fix
    return ~0u;
}

std::uint32_t hw_pipeline_key(const std::uint32_t *setup, std::uint32_t &out_fix) {
    const std::uint32_t flags = setup[0];
    const std::uint32_t fpsm = setup[3];
    const std::uint32_t fbmsk = setup[4];
    const std::uint32_t modes = setup[7];
    std::uint32_t cwm = 0;
    if ((fbmsk & 0xFFu) == 0) cwm |= 1u;
    if (((fbmsk >> 8) & 0xFFu) == 0) cwm |= 2u;
    if (((fbmsk >> 16) & 0xFFu) == 0) cwm |= 4u;
    if (fpsm != PSMCT24 && ((fbmsk >> 24) & 0xFFu) == 0) cwm |= 8u;
    const bool zte = (flags & 512u) != 0;
    const std::uint32_t ztst = zte ? ((modes >> 8) & 3u) : 1u;
    const std::uint32_t zwrite = (zte && (flags & 32u) == 0) ? 1u : 0u;
    const std::uint32_t zen = zte ? 1u : 0u;
    const bool ate_may_fail = (flags & 64u) != 0 && (modes & 7u) != 1u && ((modes >> 4) & 3u) == 0;
    const bool may_discard = ((modes >> 28) & 3u) >= 2u || ate_may_fail;
    const std::uint32_t bm = hw_blend_mode(setup, out_fix);
    return cwm | (ztst << 4) | (zwrite << 6) | (zen << 7) | (may_discard ? 256u : 0u) | ((bm < kHwBlendModes ? bm : 0u) * 512u);
}

inline bool hw_setup_eligible(const std::uint32_t *w) {
    const std::uint32_t flags = w[0], fbmsk = w[4], modes = w[7];
    // Require !DATE, COLCLAMP=1, and a supported HW blend mode.
    if ((flags & 128u) != 0 || (flags & 2048u) == 0) return false;
    std::uint32_t fix = 0;
    if (hw_blend_mode(w, fix) == ~0u) return false;
    // Require byte-aligned FBMSK (each byte 0x00 or 0xFF).
    for (int shift = 0; shift < 32; shift += 8) {
        const std::uint32_t byte = (fbmsk >> shift) & 0xFFu;
        if (byte != 0 && byte != 0xFFu) return false;
    }
    // Require ATE==0 || ATST==1 (ALWAYS) || AFAIL==0 (KEEP) || (AFAIL==1 (FB_ONLY) && ZMSK).
    if (flags & 64u) {
        const std::uint32_t atst = modes & 7u;
        const std::uint32_t afail = (modes >> 4) & 3u;
        const bool zmsk = (flags & 32u) != 0;
        if (atst != 1u && afail != 0 && !(afail == 1 && zmsk)) return false;
    }
    return true;
}

bool is_hw_candidate(std::uint32_t prims, bool no_wrap, std::uint32_t &req_w, std::uint32_t &req_h, Range &fb_rt_range, Range &z_rt_range) {
    const Batch &b = g_batch;
    if (!g_hw.enabled || prims < 16 || !no_wrap || !b.hw_eligible) return false;
    if (b.fpsm != PSMCT32 && b.fpsm != PSMCT24) return false;
    if (b.zte && b.zpsm != PSMZ24 && b.zpsm != PSMZ16 && b.zpsm != PSMZ16S) return false;
    const std::uint32_t max_native = std::min(2048u, g_hw.max_tex_dim / g_scale);
    const std::uint32_t fb_stride_w = std::max(1u, b.fbw) * 64u;
    if (static_cast<std::uint32_t>(b.maxx) >= fb_stride_w) return false;
    req_w = fb_stride_w;
    req_h = (static_cast<std::uint32_t>(b.maxy) + 64u) & ~63u;
    if (req_w > max_native || req_h > max_native) {
        req_h = static_cast<std::uint32_t>(b.maxy + 1);
        if (req_w > max_native || req_h > max_native) return false;
    }
    fb_rt_range = pages(b.fbp, b.fbw, b.fpsm, 0, 0, static_cast<int>(req_w - 1), static_cast<int>(req_h - 1));
    if (fb_rt_range.hi > kMemorySize) {
        req_h = static_cast<std::uint32_t>(b.maxy + 1);
        fb_rt_range = pages(b.fbp, b.fbw, b.fpsm, 0, 0, static_cast<int>(req_w - 1), static_cast<int>(req_h - 1));
        if (fb_rt_range.hi > kMemorySize) return false;
    }
    z_rt_range = {};
    if (b.zte) {
        z_rt_range = pages(b.zbp, b.fbw, b.zpsm, 0, 0, static_cast<int>(req_w - 1), static_cast<int>(req_h - 1));
        if (z_rt_range.hi > kMemorySize || fb_rt_range.overlaps(z_rt_range.lo, z_rt_range.hi)) return false;
    }
    return true;
}

std::uint64_t hash_decode_key(const std::uint32_t (&key)[9]) {
    std::uint64_t h = 14695981039346656037ull;
    for (std::uint32_t v : key) {
        h ^= v;
        h *= 1099511628211ull;
    }
    return h;
}

void invalidate_decoded_range(const Range &r) {
    g_palettes.writes.add(r.lo, r.hi);
    if (g_decoded_cache.empty() || r.lo >= r.hi) return;
    if (r.hi > kMemorySize) {
        g_decoded_cache.clear();
        g_decoded_index.clear();
        reset_hw_atlas();
        return;
    }
    bool removed = false;
    for (std::size_t i = 0; i < g_decoded_cache.size();) {
        if (g_decoded_cache[i].range.hi > kMemorySize || g_decoded_cache[i].range.overlaps(r.lo, r.hi)) {
            g_decoded_cache[i] = g_decoded_cache.back();
            g_decoded_cache.pop_back();
            removed = true;
        } else {
            ++i;
        }
    }
    if (removed) g_decoded_index.rebuild(g_decoded_cache);
}

bool plan_decodes(std::uint32_t prims, bool force_allow = false) {
    Batch &b = g_batch;
    g_decodes.clear();
    if (!g_decode) return false;
    const bool allow_new = force_allow || prims - b.prepared_prims > kDecodePrims;
    bool complete = true;
    std::uint32_t reused = 0, textured = 0;
    const std::uint32_t setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
    g_batch_atlas_xy.resize(setups, 0xFFFFFFFFu);
    static const int kKey[] = {12, 13, 14, 15, 16, 17, 20, 22};
    for (std::uint32_t i = b.prepared_setups; i < setups; ++i) {
        std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u)) continue;
        ++textured;
        // CLAMP can differ between two uses of the same texture. Check
        // each sampling region before reusing another setup's decode.
        const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
        const std::uint32_t mu = (w[7] >> 24) & 3u, mv = (w[7] >> 26) & 3u;
        const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) {
            return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size));
        };
        if (!inside(mu, w[18], tw) || !inside(mv, w[19], th)) {
            complete = false;
            continue;
        }
        std::uint32_t key[9];
        key[0] = w[0] & 32768u;
        for (int j = 0; j < 8; ++j) key[j + 1] = w[kKey[j]];
        // Only indexed formats consult the palette in convert(). Use an
        // impossible slot so CLUT rotation cannot invalidate direct colors.
        const auto psm = w[14];
        if (psm != PSMT8 && psm != PSMT8H && psm != PSMT4 && psm != PSMT4HL && psm != PSMT4HH) {
            key[5] = key[6] = 0;
            key[8] = kClutSlots;
        }
        const std::uint64_t h = hash_decode_key(key);
        if (const CachedDecode *c = g_decoded_index.find(g_decoded_cache, h, key)) {
            w[24] = c->offset;
            g_batch_atlas_xy[i] = c->atlas_xy;
            ++reused;
            continue;
        }
        if (!allow_new) {
            complete = false;
            continue;
        }
        const std::uint32_t words = 1u << (tw + th);
        const Range tex_range = pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1);
        if (g_decoded_used + words > kDecodedWords || (g_scale > 1 && rendered(tex_range))) {
            complete = false;
            continue;
        }
        const std::uint32_t tex_w = 1u << tw, tex_h = 1u << th;
        const std::uint32_t atlas_xy = g_hw.enabled ? alloc_hw_atlas(tex_w, tex_h) : 0xFFFFFFFFu;
        w[24] = g_decoded_used;
        g_batch_atlas_xy[i] = atlas_xy;
        g_decodes.push_back({i, g_decoded_used, words, tex_w, tex_h, atlas_xy, tex_range});
        CachedDecode entry{};
        entry.hash = h;
        std::memcpy(entry.key, key, sizeof key);
        entry.offset = g_decoded_used;
        entry.atlas_xy = atlas_xy;
        entry.range = tex_range;
        const auto idx = static_cast<std::uint32_t>(g_decoded_cache.size());
        g_decoded_cache.push_back(entry);
        g_decoded_index.insert(g_decoded_cache, idx);
        g_decoded_used += words;
    }
    // A single direct sample requires the general pipeline for the whole
    // batch. Splitting it could change primitive order or feedback reads.
    return complete && (!g_decodes.empty() || reused > 0 || textured == 0);
}

std::uint32_t snapshot_batch(std::uint32_t prims, const Range &fb, const Range &z, std::uint32_t &lo, std::uint32_t &hi) {
    Batch &b = g_batch;
    lo = hi = 0;
    if (g_batch_reads.empty()) return 0;
    const auto written = [&](const Range &t) { return t.overlaps(fb.lo, fb.hi) || (b.zwrite && t.overlaps(z.lo, z.hi)); };
    bool any = false;
    for (const Range &t : g_batch_reads)
        if (written(t)) {
            any = true;
            break;
        }
    if (!any) return 0;
    Range shared;
    std::uint32_t last_setup = ~0u;
    Range last_whole{};
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
        const std::uint32_t si = setup_index_of(rec);
        const std::uint32_t *setup = b.setups.data() + si * kSetupWords;
        if (!(setup[0] & 2u) || setup[24] != 0xFFFFFFFFu || reads_own_word(rec, setup)) continue;
        if (si != last_setup) {
            last_setup = si;
            const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1),
                      th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
            last_whole = region(setup[12], setup[13], setup[14], tw - 1, th - 1);
        }
        const Range t = read_range(rec, setup, last_whole, fb.hi <= kMemorySize && z.hi <= kMemorySize);
        for (const Range *w : {&fb, b.zwrite ? &z : nullptr})
            if (w && t.overlaps(w->lo, w->hi)) shared.add(std::max(t.lo, w->lo), std::min(t.hi, w->hi));
    }
    if (shared.lo >= shared.hi) return 0;
    lo = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.lo, kMemorySize) / 4);
    hi = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.hi, kMemorySize) / 4);
    if (hi <= lo) return 0;
    const std::uint32_t words = (hi - lo) * g_scale * g_scale;
    dispatch_linear(kSnapshot, words, push_params({lo, words}));
    return words;
}

#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
void note_raster(std::uint32_t prims, std::uint32_t tiles, std::uint32_t entries, std::uint32_t snapshot) {
    if (!g_profile_out) return;
    const Batch &b = g_batch;
    const std::uint32_t *first = b.setups.data();
    std::uint32_t textured = 0;
    for (std::uint32_t i = 0; i < prims; ++i)
        textured += (b.setups[setup_index_of(b.prims.data() + i * kPrimWords) * kSetupWords] & 2u) ? 1u : 0u;
    g_command_info.push_back({g_commands.size(),
                              {prims, tiles, entries, snapshot, primitive_kind(b.prims.data()),
                               first[3] | (first[14] << 8) | (first[6] << 16), first[0], textured}});
}
#else
void note_raster(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
#endif

struct RasterGrid {
    std::uint32_t origin, list, mode, width, height, tiles, entries;
};

// Give long tile lists a chance to finish alongside the short ones.
// Workgroups are independent, but draws within each tile stay in GS order.
// Reuse the fill cursors as links until the headers assign their offsets.
void order_tiles(std::uint32_t *tiles, std::uint32_t size, const std::uint32_t *counts, std::uint32_t *next) {
    constexpr std::uint32_t end = ~0u;
    std::array<std::uint32_t, 18> heads; // bit_width(65536) is 17.
    heads.fill(end);
    for (auto i = size; i > 0; --i) {
        const auto tile = tiles[i - 1];
        auto &head = heads[std::bit_width(counts[tile])];
        next[tile] = head;
        head = tile;
    }
    for (auto i = heads.size(); i > 0; --i)
        for (auto t = heads[i - 1]; t != end; t = next[t]) *tiles++ = t;
}

RasterGrid build_grid(std::uint32_t prims) {
    const auto &b = g_batch;
    // add_spans covers the whole box for non-triangles and for triangles
    // at most two tiles wide. A batch confined to one tile also visits
    // every primitive exactly once in input order, without an index list.
    if (prims == 1 || (b.maxx - b.minx < 16 && b.maxy - b.miny < 16)) {
        const unsigned x = b.minx * g_scale / 16, y = b.miny * g_scale / 16;
        const unsigned w = ((b.maxx + 1) * g_scale + 15) / 16 - x;
        const unsigned h = ((b.maxy + 1) * g_scale + 15) / 16 - y;
        if ((w == 1 && h == 1) || (prims == 1 && (w <= 2 || primitive_kind(b.prims.data()) != 0)))
            return {x | (y << 16), prims, 2, w, h, w * h, w * h * prims};
    }
    g_touched.clear();
    g_spans.clear();
    std::uint32_t total = 0;
    const std::uint32_t *const prim_data = b.prims.data();
    for (std::uint32_t i = 0; i < prims; ++i) total += add_spans(prim_data + i * kPrimWords, static_cast<std::uint16_t>(i));
    // Count in a linear scan. Keeping the scattered tile writes out of
    // span construction lets the compiler keep its inner loops compact.
    std::uint32_t *const tile_count = g_tile_count.data();
    for (const Span &span : g_spans) {
        const auto end = span.first + span.length;
        for (auto t = span.first; t < end; ++t)
            if (!tile_count[t]++) g_touched.push_back(t);
    }
    const std::uint32_t tiles = static_cast<std::uint32_t>(g_touched.size());
    if (tiles >= 8 && total >= 64) order_tiles(g_touched.data(), tiles, tile_count, g_tile_fill.data());
    const std::uint32_t tile_offset = static_cast<std::uint32_t>(g_arena.size());
    // Native GS tiles fit a 128 x 128 grid. Pack the linear tile id and
    // list cursor together when the end sentinel also fits in 18 bits.
    // Scaled and high-overdraw batches keep full-width offsets.
    const bool compact = g_tiles_per_row == 128 && total < (1u << 18);
    const std::uint32_t header_words = (tiles + 1) * (compact ? 1 : 2);
    const std::uint32_t list_offset = tile_offset + header_words;
    const std::uint32_t list_words = (total + 1) / 2;
    std::uint32_t *grown = g_arena.grow(header_words + list_words);
    if (list_words) grown[header_words + list_words - 1] = 0;
    std::uint32_t *__restrict__ tile_fill = g_tile_fill.data();
    const std::uint32_t *const touched = g_touched.data();
    std::uint32_t cursor = 0;
    if (compact) {
        for (std::uint32_t i = 0; i < tiles; ++i) {
            const std::uint32_t t = touched[i];
            grown[i] = t | (cursor << 14);
            tile_fill[t] = cursor;
            cursor += tile_count[t];
            tile_count[t] = 0;
        }
        grown[tiles] = cursor << 14;
    } else {
        const auto stride = static_cast<std::uint32_t>(g_tiles_per_row);
        for (std::uint32_t i = 0; i < tiles; ++i) {
            const std::uint32_t t = touched[i];
            const std::uint32_t row = stride == 128 ? (t >> 7) : stride == 256 ? (t >> 8) : stride == 384 ? ((t >> 7) / 3u) : (t / stride);
            grown[i * 2] = (t - row * stride) | (row << 16);
            grown[i * 2 + 1] = cursor;
            tile_fill[t] = cursor;
            cursor += tile_count[t];
            tile_count[t] = 0;
        }
        grown[tiles * 2] = 0;
        grown[tiles * 2 + 1] = cursor;
    }
    unsigned char *__restrict__ halves = reinterpret_cast<unsigned char *>(grown + header_words);
    for (const Span &span : g_spans) {
        const auto end = span.first + span.length;
        const std::uint16_t prim = span.primitive;
        for (auto t = span.first; t < end; ++t) std::memcpy(halves + 2u * tile_fill[t]++, &prim, 2);
    }
    const auto grid = dispatch_grid(tiles);
    return {tile_offset, list_offset, compact ? 1u : 0u, grid.width, grid.height, tiles, total};
}

void flush_batch(int independent_rows) {
    Batch &b = g_batch;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    const std::uint32_t prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    const auto fb_span = page_span(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const auto z_span = b.zwrite ? page_span(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy) : PageSpan{};
    const Range fb = fb_span.hazards(), z = z_span.hazards();
    const bool no_wrap = fb.hi <= kMemorySize && (!b.zwrite || z.hi <= kMemorySize);
    std::uint32_t req_w = 0, req_h = 0;
    Range fb_rt_range{}, z_rt_range{};
    const bool hw_candidate = is_hw_candidate(prims, no_wrap, req_w, req_h, fb_rt_range, z_rt_range);
    const bool decoded = plan_decodes(prims, hw_candidate);
    // Before a texture overwrite, only its reads must finish. Decode those
    // samples in command order and defer rasterization until the next real
    // target dependency. A single undecoded setup requires a normal flush.
    const bool retain = independent_rows && decoded && !hw_candidate;
    const std::uint32_t first_setup = retain ? b.prepared_setups : 0;
    const std::size_t start = first_setup * kSetupWords;
    const std::uint32_t prim_offset = retain ? 0 : b.prims.seal();
    const std::uint32_t setup_offset = arena_append(b.setups.data() + start, (b.setups.size() - start) * 4);
    if (!g_decodes.empty()) {
        for (const Decode &d : g_decodes) sync_hw_range(d.range);
        const std::uint32_t count = static_cast<std::uint32_t>(g_decodes.size());
        std::uint32_t *records = g_arena.grow(count * 4u);
        const std::uint32_t records_offset = static_cast<std::uint32_t>(records - g_arena.data());
        std::uint32_t total = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            const Decode &d = g_decodes[i];
            records[i * 4u] = setup_offset + (d.setup - first_setup) * kSetupWords;
            records[i * 4u + 1u] = d.offset;
            records[i * 4u + 2u] = d.words;
            records[i * 4u + 3u] = total;
            total += d.words;
        }
        dispatch_linear(kDecode, total, push_params({records_offset, count, total}));
        if (g_hw.enabled && g_hw.atlas_pack_pipeline) {
            for (const Decode &d : g_decodes) {
                if (d.atlas_xy == 0xFFFFFFFFu) continue;
                const std::uint32_t dst_x = (d.atlas_xy & 0xFFFFu) - 1u;
                const std::uint32_t dst_y = (d.atlas_xy >> 16) - 1u;
                const std::uint32_t p = push_params({d.offset, d.w, d.h, dst_x, dst_y});
                g_commands.push_back({kHwAtlasPack, (d.w + 9u) / 8u, (d.h + 9u) / 8u, p});
            }
        }
    }
    if (retain) {
        b.prepared_setups = b.setup_count;
        b.prepared_prims = prims;
        b.independent_rows = independent_rows;
        g_batch_reads.clear();
        g_batch_atlas_xy.clear();
        return;
    }
    const auto attribute_offset = arena_append(b.attributes.words.get(), b.attributes.used * sizeof(std::uint32_t));
    const bool use_decoded = decoded && no_wrap;
    const bool use_hw = hw_candidate && use_decoded;
    if (use_hw) {
        HwTarget &t = g_hw.target;
        const bool color_match = t.active && t.key.fbp == b.fbp && t.key.fbw == b.fbw && t.key.fpsm == b.fpsm;
        const bool depth_match = !b.zte || (t.key.zbp == b.zbp && t.key.zpsm == b.zpsm && t.z_range.lo < t.z_range.hi);
        const bool size_ok = t.active && t.native_w >= req_w && t.native_h >= req_h;
        if (!color_match || !depth_match || !size_ok) {
            sync_hw_to_vram(true, true);
            t.active = true;
            t.key = {b.fbp, b.fbw, b.fpsm, b.zbp, b.zpsm};
            t.native_w = req_w;
            t.native_h = req_h;
            t.fb_range = fb_rt_range;
            t.z_range = b.zte ? z_rt_range : Range{};
            t.fb_valid = false;
            t.z_valid = false;
            t.fb_dirty = false;
            t.z_dirty = false;
            t.fb_x0 = t.fb_y0 = t.z_x0 = t.z_y0 = ~0u;
            t.fb_x1 = t.fb_y1 = t.z_x1 = t.z_y1 = 0;
        }
        const std::uint32_t rt_w = t.native_w * g_scale;
        const std::uint32_t rt_h = t.native_h * g_scale;
        const std::uint32_t rt_wh = rt_w | (rt_h << 16);
        const std::uint32_t atlas_offset = arena_append(g_batch_atlas_xy.data(), b.setup_count * sizeof(std::uint32_t));
        if (!t.fb_valid) {
            const std::uint32_t iparam = push_params({t.key.fbp, t.key.fbw, t.key.fpsm, rt_w, rt_h});
            g_commands.push_back({kHwImportColor, (rt_w + 7) / 8, (rt_h + 7) / 8, iparam});
            t.fb_valid = true;
        }
        if (b.zte && !t.z_valid) {
            const std::uint32_t dparam = push_params({t.key.zbp, t.key.fbw, t.key.zpsm, rt_w, rt_h, z_max(t.key.zpsm)});
            g_commands.push_back({kHwImportDepth, rt_w, rt_h, dparam});
            t.z_valid = true;
        }
        const std::uint32_t zmax_val = b.zte ? z_max(b.zpsm) : 0xFFFFFFu;
        std::uint32_t run_start = 0;
        bool any_hw_draw = false;
        auto setup_draw_state = [&](std::uint32_t si, std::uint32_t &pk, std::uint32_t &sc_xy, std::uint32_t &sc_wh, std::uint32_t &fix) {
            const std::uint32_t *w = b.setups.data() + si * kSetupWords;
            pk = hw_pipeline_key(w, fix);
            const std::uint32_t sx0 = std::min(w[10] & 0xFFFFu, t.native_w) * g_scale;
            const std::uint32_t sy0 = std::min(w[11] & 0xFFFFu, t.native_h) * g_scale;
            const std::uint32_t sx1 = std::min((w[10] >> 16) + 1u, t.native_w) * g_scale;
            const std::uint32_t sy1 = std::min((w[11] >> 16) + 1u, t.native_h) * g_scale;
            sc_xy = sx0 | (sy0 << 16);
            sc_wh = (sx1 > sx0 ? sx1 - sx0 : 0u) | ((sy1 > sy0 ? sy1 - sy0 : 0u) << 16);
        };
        std::uint32_t cur_pk = 0, cur_xy = 0, cur_wh = 0, cur_fix = 128u;
        setup_draw_state(0, cur_pk, cur_xy, cur_wh, cur_fix);
        auto emit_hw_run = [&](std::uint32_t first, std::uint32_t count, std::uint32_t pk, std::uint32_t sc_xy, std::uint32_t sc_wh,
                               std::uint32_t fix) {
            const std::uint32_t sw = sc_wh & 0xFFFFu, sh = sc_wh >> 16;
            if (!count || !sw || !sh) return;
            const std::uint32_t sx = sc_xy & 0xFFFFu, sy = sc_xy >> 16;
            t.fb_x0 = std::min(t.fb_x0, sx);
            t.fb_y0 = std::min(t.fb_y0, sy);
            t.fb_x1 = std::max(t.fb_x1, sx + sw);
            t.fb_y1 = std::max(t.fb_y1, sy + sh);
            if (b.zwrite) {
                t.z_x0 = std::min(t.z_x0, sx);
                t.z_y0 = std::min(t.z_y0, sy);
                t.z_x1 = std::max(t.z_x1, sx + sw);
                t.z_y1 = std::max(t.z_y1, sy + sh);
            }
            const std::uint32_t dp =
                push_params({prim_offset, setup_offset, attribute_offset, rt_wh, atlas_offset, zmax_val, sc_xy, sc_wh, pk | (fix << 16)});
            g_commands.push_back({kHwDraw, first * 3u, count * 3u, dp});
            any_hw_draw = true;
        };
        for (std::uint32_t si = 1; si < b.setup_count; ++si) {
            std::uint32_t pk = 0, xy = 0, wh = 0, fix = 128u;
            setup_draw_state(si, pk, xy, wh, fix);
            if (pk != cur_pk || xy != cur_xy || wh != cur_wh || (pk >= 512u && pk < 2560u && fix != cur_fix)) {
                const auto i = b.setup_starts[si - 1];
                emit_hw_run(run_start, i - run_start, cur_pk, cur_xy, cur_wh, cur_fix);
                run_start = i;
                cur_pk = pk;
                cur_xy = xy;
                cur_wh = wh;
                cur_fix = fix;
            }
        }
        emit_hw_run(run_start, prims - run_start, cur_pk, cur_xy, cur_wh, cur_fix);
        if (any_hw_draw) {
            t.fb_dirty = true;
            if (b.zwrite) t.z_dirty = true;
        }
    } else {
        {
            HwTarget &t = g_hw.target;
            bool sf = false, sz = false;
            auto check_r = [&](const Range &r) {
                if (!t.active || r.lo >= r.hi) return;
                if (r.hi > kMemorySize) {
                    sf |= t.fb_dirty;
                    sz |= t.z_dirty;
                } else {
                    sf |= t.fb_dirty && t.fb_range.overlaps(r.lo, r.hi);
                    sz |= t.z_dirty && t.z_range.overlaps(r.lo, r.hi);
                }
            };
            check_r(fb);
            if (b.zte) check_r(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy));
            for (const Range &tr : g_batch_reads) check_r(tr);
            if (sf || sz) sync_hw_to_vram(sf, sz);
        }
        const auto grid = build_grid(prims);
        std::uint32_t snapshot_lo = 0, snapshot_hi = 0;
        const std::uint32_t snapshot = use_decoded ? 0u : snapshot_batch(prims, fb, z, snapshot_lo, snapshot_hi);
        const std::uint32_t param = push_params({grid.origin, prim_offset, setup_offset, grid.tiles, grid.list, snapshot_lo, snapshot_hi,
                                                 grid.mode | (no_wrap ? 4u : 0u), attribute_offset});
        note_raster(prims, grid.tiles, grid.entries, snapshot);
        // The general shader can also sample decoded textures. Compact
        // coverage only when the tile lists amortize the extra edge pass.
        const bool dense = use_decoded && grid.entries >= 4u * grid.tiles;
        g_commands.push_back({dense ? kDecodedRaster : kRaster, grid.width, grid.height, param});
        invalidate_hw_range(fb);
        if (b.zwrite) invalidate_hw_range(z);
    }
    mark_rendered(fb);
    invalidate_decoded_range(fb);
    if (g_last_clut.valid && g_last_clut.range.overlaps(fb.lo, fb.hi)) g_last_clut.valid = false;
    if (b.zwrite) {
        mark_rendered(z);
        invalidate_decoded_range(z);
        if (g_last_clut.valid && g_last_clut.range.overlaps(z.lo, z.hi)) g_last_clut.valid = false;
    }
#ifdef __EMSCRIPTEN__
    if (recovery.enabled) {
        recovery.dirty.add(fb_span.first, fb_span.end);
        recovery.dirty.add(z_span.first, z_span.end);
    }
#endif
    b.prims.words = 0;
    b.attributes.clear();
    b.setups.clear();
    b.setup_starts.clear();
    b.setup_count = b.prepared_setups = b.prepared_prims = 0;
    b.independent_rows = 0;
    g_batch_reads.clear();
    g_batch_atlas_xy.clear();
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
}

void batch_ranges() {
    Batch &b = g_batch;
    const bool same_box = b.rx0 == b.minx && b.ry0 == b.miny && b.rx1 == b.maxx && b.ry1 == b.maxy;
    if (same_box && (!b.zte || b.rz)) return;
    if (!same_box) {
        b.rx0 = b.minx;
        b.ry0 = b.miny;
        b.rx1 = b.maxx;
        b.ry1 = b.maxy;
        b.fb_range = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
        b.rz = false;
    }
    if (b.zte && !b.rz) {
        b.z_range = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
        b.rz = true;
    }
}

bool touches_target(const Range &r) {
    Batch &b = g_batch;
    if (b.prims.empty()) return false;
    batch_ranges();
    return b.fb_range.overlaps(r.lo, r.hi) || (b.zte && b.z_range.overlaps(r.lo, r.hi));
}

// Native 32/24-bit targets span 64 x 32 pixels per GS page. Exclude
// wrapping and color/depth aliasing even if later draws extend the box.
int independent_rows(const Batch &b) {
    if (!g_decode || g_scale != 1 || (g_hw.enabled && b.hw_eligible) || !b.fbw || b.fpsm != PSMCT32 ||
        (b.zpsm != PSMZ24 && b.zpsm != PSMZ32) || b.prims.size() / kPrimWords - b.prepared_prims <= kDecodePrims)
        return 0;
    const auto first = std::min(b.fbp, b.zbp), last = std::max(b.fbp, b.zbp);
    const auto blocks = std::min(last - first, kMemorySize / 256u - last);
    const int rows = static_cast<int>((blocks / b.fbw) & ~31u);
    if (b.maxx >= static_cast<int>(b.fbw * 64u) || b.maxy >= rows) return 0;
    for (const auto &t : g_batch_reads)
        if (t.hi > kMemorySize || touches_target(t)) return 0;
    return rows;
}

void emit_pre() {
    std::size_t i = 0;
    while (i < g_pre.size()) {
        const bool clut = g_pre[i].clut;
        std::size_t j = i + 1;
        if (!clut) {
            DirtyVram seen;
            seen.add(g_pre[i].range.lo, g_pre[i].range.hi);
            const std::uint32_t img = g_pre[i].image;
            bool same_image = img != 0 && g_pre[i].range.hi <= kMemorySize && g_pre[i].y1 < 2048;
            std::uint32_t view_width = 0;
            if (same_image) {
                const auto layout = page_layout(g_pre[i].rec[2]);
                view_width = std::min(2048u, layout.pages_per_row(g_pre[i].rec[1]) << layout.x_shift);
                same_image = g_pre[i].x1 < view_width;
            }
            while (j < g_pre.size() && !g_pre[j].clut) {
                const PreOp &cur = g_pre[j];
                DirtyVram cur_bits;
                cur_bits.add(cur.range.lo, cur.range.hi);
                if (seen.bits & cur_bits.bits) {
                    const bool cur_same_image = same_image && cur.image == img && cur.rec[0] == g_pre[i].rec[0] &&
                                                cur.rec[1] == g_pre[i].rec[1] && cur.rec[2] == g_pre[i].rec[2] &&
                                                cur.range.hi <= kMemorySize && cur.x1 < view_width && cur.y1 < 2048;
                    if (!cur_same_image) {
                        bool overlap = false;
                        for (std::size_t k = i; k < j && !overlap; ++k) overlap = uploads_overlap(g_pre[k], cur);
                        if (overlap) break;
                    }
                }
                seen.bits |= cur_bits.bits;
                if (same_image) {
                    same_image = cur.image == img && cur.rec[0] == g_pre[i].rec[0] && cur.rec[1] == g_pre[i].rec[1] &&
                                 cur.rec[2] == g_pre[i].rec[2] && cur.range.hi <= kMemorySize && cur.x1 < view_width && cur.y1 < 2048;
                }
                ++j;
            }
        } else {
            while (j < g_pre.size() && g_pre[j].clut) ++j;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(j - i);
        std::uint32_t *records = g_arena.grow(count * 12u);
        const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
        std::uint32_t total = 0;
        for (std::size_t k = i; k < j; ++k) {
            std::memcpy(records + (k - i) * 12, g_pre[k].rec, sizeof g_pre[k].rec);
            if (!clut) {
                records[(k - i) * 12 + 11] = total;
                total += g_pre[k].rec[7];
            }
        }
        if (clut) {
            DirtyVram sources;
            for (std::uint32_t k = 0; k < count; ++k) {
                const auto &r = g_pre[i + k].range;
                sync_hw_range(r);
                sources.add(r.lo, r.hi);
                records[k * 12 + 10] = offset + (k + 1) * 12;
            }
            g_palettes.append(offset, count, sources);
        } else {
            for (std::size_t k = i; k < j; ++k) {
                sync_hw_range(g_pre[k].range);
                invalidate_hw_range(g_pre[k].range);
            }
            dispatch_linear(kUpload, total, push_params({offset, count, total}));
            for (std::size_t k = i; k < j; ++k) invalidate_decoded_range(g_pre[k].range);
        }
        i = j;
    }
    g_pre.clear();
}

[[gnu::noinline]] void emit_all(int independent_rows = 0) {
    // Exempt from production Asyncify: command preparation and its allocator/
    // proxy callbacks must stay synchronous. Submit/wait outside this scope.
    if (independent_rows) g_batch.prims.before_upload();
    emit_pre();
    flush_batch(independent_rows);
}

void queue_pre(const PreOp &op) {
    if (!op.clut) {
        g_readback_cache.invalidate(op.range.lo, op.range.hi);
        if (g_last_clut.valid && g_last_clut.range.overlaps(op.range.lo, op.range.hi)) g_last_clut.valid = false;
    }
    const auto overlaps = [&](const Range &t) { return t.overlaps(op.range.lo, op.range.hi); };
    if (touches_target(op.range) || (g_batch.prepared_setups && op.range.hi > kMemorySize)) {
        emit_all();
    } else if (!op.clut && std::any_of(g_batch_reads.begin(), g_batch_reads.end(), overlaps)) {
        emit_all(op.range.hi <= kMemorySize ? independent_rows(g_batch) : 0);
    }
    g_pre.push_back(op);
}

std::uint64_t queue_upload(const std::uint8_t *bytes, std::size_t size, std::uint32_t lead_bits) {
    // Also exempt from production Asyncify. Cache writes are synchronous;
    // GPU submission/readback and suspending callbacks belong outside here.
    Image &im = g_image;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8;
    if (bits <= lead_bits) return 0;
    const std::uint32_t pixels = static_cast<std::uint32_t>(std::min<std::uint64_t>((bits - lead_bits) / im.bpp, im.total - im.done));
    if (!pixels) return 0;
    const std::uint64_t used = lead_bits + static_cast<std::uint64_t>(pixels) * im.bpp;
    PreOp op;
    const auto n = static_cast<std::size_t>((used + 7) / 8);
    std::uint32_t offset = 0, source = 0;
    if (n >= kCacheMinBytes) {
        const std::uint64_t key = content_key(bytes, n);
        if (cache_find(key, bytes, n, offset) || (g_cache_seen.seen_before(key) && cache_insert(key, bytes, n, offset)))
            source = 0x80000000u;
    }
    if (!source) {
        g_batch.prims.before_upload();
        offset = arena_append(bytes, n);
    }
    const std::uint32_t rec[11] = {im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, offset, lead_bits, im.bpp | source};
    std::memcpy(op.rec, rec, sizeof rec);
    const std::uint32_t first = im.done / im.rrw, last = (im.done + pixels - 1) / im.rrw;
    const auto span = page_span(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay),
                                static_cast<int>(im.dsax + im.rrw - 1), static_cast<int>(im.dsay + last));
    op.range = span.hazards();
#ifdef __EMSCRIPTEN__
    if (recovery.enabled) recovery.dirty.add(span.first, span.end);
#endif
    op.x0 = im.dsax;
    op.x1 = im.dsax + im.rrw - 1;
    op.y0 = im.dsay + first;
    op.y1 = im.dsay + last;
    op.image = im.id;
    queue_pre(op);
    im.done += pixels;
    return used;
}

void finish_image_if_done() {
    Image &im = g_image;
    if (im.done < im.total) return;
    im.active = false;
    im.pending.clear();
    // Only scaled texture decoding uses these marks. A transfer starting
    // partway through a page cannot clear either partially covered page.
    if (g_scale == 1 || (im.dbp & 31u)) return;
    const std::uint32_t psm = im.dpsm;
    if (psm != PSMCT32 && psm != PSMCT16 && psm != PSMCT16S && psm != PSMT8 && psm != PSMT4 && psm != PSMZ32 && psm != PSMZ16 &&
        psm != PSMZ16S)
        return;
    const auto layout = page_layout(psm);
    const std::uint32_t pw = 1u << layout.x_shift, ph = 1u << layout.y_shift;
    const std::uint32_t per_row = layout.pages_per_row(im.dbw), rows = im.rrw ? im.total / im.rrw : 0;
    if (im.dsax + im.rrw > 2048 || im.dsay + rows > 2048) return;
    for (std::uint32_t py = (im.dsay + ph - 1) / ph; py < (im.dsay + rows) / ph; ++py)
        for (std::uint32_t px = (im.dsax + pw - 1) / pw; px < (im.dsax + im.rrw) / pw; ++px)
            g_rendered[((im.dbp * 256 + (px + py * per_row) * 8192) >> 13) & 511u] = false;
}

void flush_image() {
    Image &im = g_image;
    if (!im.active || im.pending.empty()) return;
    const std::uint64_t used = queue_upload(im.pending.data(), im.pending.size(), im.lead_bits);
    if (!used) return;
    im.pending.erase(im.pending.begin(), im.pending.begin() + static_cast<std::ptrdiff_t>(used / 8));
    im.lead_bits = static_cast<std::uint32_t>(used % 8);
    finish_image_if_done();
}

void flush_all() {
    flush_image();
    emit_all();
}

void on_error(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *) {
    std::fprintf(stderr, "[gpu] error %d: %.*s\n", static_cast<int>(type),
                 static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
#ifdef __EMSCRIPTEN__
    EM_ASM({ if (Module.onHalt) Module.onHalt('The graphics device reported an error. Export your memory card, then reload.'); });
#endif
}

void pump() {
#ifdef __EMSCRIPTEN__
    browser_yield();
    wgpuInstanceProcessEvents(g_instance);
#else
    if (g_device)
        wgpuDevicePoll(g_device, true, nullptr);
    else
        wgpuInstanceProcessEvents(g_instance);
#endif
}

void wait_until(const bool &flag, WGPUFuture future) {
#ifdef __EMSCRIPTEN__
    // JSPI suspends this stack on the GPU promise instead of posting thousands
    // of MessageChannel tasks while the browser completes a readback.
    if (!flag) {
        WGPUFutureWaitInfo info = WGPU_FUTURE_WAIT_INFO_INIT;
        info.future = future;
        wgpuInstanceWaitAny(g_instance, 1, &info, UINT64_MAX);
    }
#else
    (void)future;
#endif
    while (!flag) pump();
}

WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    return wgpuDeviceCreateBuffer(g_device, &d);
}

// All users of a replaced buffer have already been submitted (or, for
// readbacks, unmapped). Destroy releases its storage without awaiting JS GC;
// WebGPU retains the allocation until any submitted GPU work is finished.
void retire_buffer(WGPUBuffer buffer) {
    if (!buffer) return;
    wgpuBufferDestroy(buffer);
    wgpuBufferRelease(buffer);
}

void rebuild_hw_target_bind_groups() {
    HwTarget &t = g_hw.target;
    if (!g_hw.enabled || !t.color_view || !t.depth_view) return;
    if (t.import_color_bg) wgpuBindGroupRelease(t.import_color_bg);
    if (t.export_bg) wgpuBindGroupRelease(t.export_bg);
    if (t.display_bg) wgpuBindGroupRelease(t.display_bg);
    {
        WGPUBindGroupEntry e[4] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
                                   WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].buffer = g_vram;
        e[0].size = WGPU_WHOLE_SIZE;
        e[1].binding = 1;
        e[1].buffer = g_tables;
        e[1].size = WGPU_WHOLE_SIZE;
        e[2].binding = 2;
        e[2].buffer = g_params;
        e[2].size = kParamStride;
        e[3].binding = 3;
        e[3].textureView = t.color_view;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = g_hw.import_color_bgl;
        d.entryCount = 4;
        d.entries = e;
        t.import_color_bg = wgpuDeviceCreateBindGroup(g_device, &d);
    }
    {
        WGPUBindGroupEntry e[5] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
                                   WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].buffer = g_vram;
        e[0].size = WGPU_WHOLE_SIZE;
        e[1].binding = 1;
        e[1].buffer = g_tables;
        e[1].size = WGPU_WHOLE_SIZE;
        e[2].binding = 2;
        e[2].buffer = g_params;
        e[2].size = kParamStride;
        e[3].binding = 3;
        e[3].textureView = t.color_view;
        e[4].binding = 4;
        e[4].textureView = t.depth_view;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = g_hw.export_bgl;
        d.entryCount = 5;
        d.entries = e;
        t.export_bg = wgpuDeviceCreateBindGroup(g_device, &d);
    }
    {
        WGPUBindGroupEntry e[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].textureView = t.color_view;
        e[1].binding = 1;
        e[1].buffer = g_scratch;
        e[1].size = WGPU_WHOLE_SIZE;
        e[2].binding = 2;
        e[2].buffer = g_params;
        e[2].size = kParamStride;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = g_hw.display_bgl;
        d.entryCount = 3;
        d.entries = e;
        t.display_bg = wgpuDeviceCreateBindGroup(g_device, &d);
    }
}

void ensure_hw_target_textures(std::uint32_t rt_w, std::uint32_t rt_h, std::vector<WGPUTexture> *retired = nullptr) {
    HwTarget &t = g_hw.target;
    if (t.color_tex && t.rt_w == rt_w && t.rt_h == rt_h) return;
    if (t.import_color_bg) {
        wgpuBindGroupRelease(t.import_color_bg);
        t.import_color_bg = nullptr;
    }
    if (t.export_bg) {
        wgpuBindGroupRelease(t.export_bg);
        t.export_bg = nullptr;
    }
    if (t.display_bg) {
        wgpuBindGroupRelease(t.display_bg);
        t.display_bg = nullptr;
    }
    if (t.color_view) {
        wgpuTextureViewRelease(t.color_view);
        t.color_view = nullptr;
    }
    if (t.depth_view) {
        wgpuTextureViewRelease(t.depth_view);
        t.depth_view = nullptr;
    }
    auto retire_tex = [&](WGPUTexture &tex) {
        if (!tex) return;
        if (retired) {
            retired->push_back(tex);
        } else {
            wgpuTextureDestroy(tex);
            wgpuTextureRelease(tex);
        }
        tex = nullptr;
    };
    retire_tex(t.color_tex);
    retire_tex(t.depth_tex);

    WGPUTextureDescriptor cd = WGPU_TEXTURE_DESCRIPTOR_INIT;
    cd.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_StorageBinding;
    cd.dimension = WGPUTextureDimension_2D;
    cd.size = {rt_w, rt_h, 1};
    cd.format = WGPUTextureFormat_RGBA8Unorm;
    cd.mipLevelCount = 1;
    cd.sampleCount = 1;
    t.color_tex = wgpuDeviceCreateTexture(g_device, &cd);
    t.color_view = wgpuTextureCreateView(t.color_tex, nullptr);

    WGPUTextureDescriptor dd = WGPU_TEXTURE_DESCRIPTOR_INIT;
    dd.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    dd.dimension = WGPUTextureDimension_2D;
    dd.size = {rt_w, rt_h, 1};
    dd.format = WGPUTextureFormat_Depth32Float;
    dd.mipLevelCount = 1;
    dd.sampleCount = 1;
    t.depth_tex = wgpuDeviceCreateTexture(g_device, &dd);
    t.depth_view = wgpuTextureCreateView(t.depth_tex, nullptr);

    t.rt_w = rt_w;
    t.rt_h = rt_h;
    rebuild_hw_target_bind_groups();
}

void rebuild_hw_bind_groups() {
    if (!g_hw.enabled) return;
    if (g_hw.import_depth_bg) wgpuBindGroupRelease(g_hw.import_depth_bg);
    if (g_hw.draw_bg) wgpuBindGroupRelease(g_hw.draw_bg);
    if (g_hw.atlas_pack_bg) wgpuBindGroupRelease(g_hw.atlas_pack_bg);
    {
        WGPUBindGroupEntry e[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].buffer = g_vram;
        e[0].size = WGPU_WHOLE_SIZE;
        e[1].binding = 1;
        e[1].buffer = g_tables;
        e[1].size = WGPU_WHOLE_SIZE;
        e[2].binding = 2;
        e[2].buffer = g_params;
        e[2].size = kParamStride;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = g_hw.import_depth_bgl;
        d.entryCount = 3;
        d.entries = e;
        g_hw.import_depth_bg = wgpuDeviceCreateBindGroup(g_device, &d);
    }
    {
        WGPUBindGroupEntry e[5] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
                                   WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].buffer = g_data;
        e[0].size = WGPU_WHOLE_SIZE;
        e[1].binding = 1;
        e[1].buffer = g_decoded;
        e[1].size = WGPU_WHOLE_SIZE;
        e[2].binding = 2;
        e[2].buffer = g_params;
        e[2].size = WGPU_WHOLE_SIZE;
        e[3].binding = 3;
        e[3].textureView = g_hw.atlas_view;
        e[4].binding = 4;
        e[4].sampler = g_hw.atlas_sampler;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = g_hw.draw_bgl;
        d.entryCount = 5;
        d.entries = e;
        g_hw.draw_bg = wgpuDeviceCreateBindGroup(g_device, &d);
    }
    if (g_hw.atlas_pack_bgl && g_hw.atlas_view) {
        WGPUBindGroupEntry e[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].buffer = g_decoded;
        e[0].size = WGPU_WHOLE_SIZE;
        e[1].binding = 1;
        e[1].buffer = g_params;
        e[1].size = kParamStride;
        e[2].binding = 2;
        e[2].textureView = g_hw.atlas_view;
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = g_hw.atlas_pack_bgl;
        d.entryCount = 3;
        d.entries = e;
        g_hw.atlas_pack_bg = wgpuDeviceCreateBindGroup(g_device, &d);
    }
    rebuild_hw_target_bind_groups();
}

WGPURenderPipeline get_hw_draw_pipeline(std::uint32_t key) {
    const std::uint32_t idx = key < kHwDrawPipelines ? key : 0u;
    if (g_hw.draw_pipelines[idx]) return g_hw.draw_pipelines[idx];
    const std::uint32_t bm = idx / 512u;
    const std::uint32_t base = idx % 512u;
    WGPUConstantEntry scale_const = WGPU_CONSTANT_ENTRY_INIT;
    scale_const.key = view("SCALE");
    scale_const.value = static_cast<double>(g_scale);

    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = WGPUTextureFormat_RGBA8Unorm;
    WGPUColorWriteMask mask = WGPUColorWriteMask_None;
    if (base & 1u) mask |= WGPUColorWriteMask_Red;
    if (base & 2u) mask |= WGPUColorWriteMask_Green;
    if (base & 4u) mask |= WGPUColorWriteMask_Blue;
    if (base & 8u) mask |= WGPUColorWriteMask_Alpha;
    color.writeMask = mask;
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    WGPUShaderModule frag_mod = g_hw.draw_module;
    const bool may_discard = (base & 256u) != 0;
    const char *frag_entry = may_discard ? "hw_fs" : "hw_fs_opaque";
    if (bm != 0u) {
        blend.alpha.operation = WGPUBlendOperation_Add;
        blend.alpha.srcFactor = WGPUBlendFactor_One;
        blend.alpha.dstFactor = WGPUBlendFactor_Zero;
        if (bm == 1u) {
            blend.color.operation = WGPUBlendOperation_Add;
            blend.color.srcFactor = WGPUBlendFactor_Constant;
            blend.color.dstFactor = WGPUBlendFactor_OneMinusConstant;
        } else if (bm == 2u) {
            blend.color.operation = WGPUBlendOperation_Add;
            blend.color.srcFactor = WGPUBlendFactor_Constant;
            blend.color.dstFactor = WGPUBlendFactor_One;
        } else if (bm == 3u) {
            blend.color.operation = WGPUBlendOperation_ReverseSubtract;
            blend.color.srcFactor = WGPUBlendFactor_Constant;
            blend.color.dstFactor = WGPUBlendFactor_One;
        } else if (bm == 4u) {
            blend.color.operation = WGPUBlendOperation_Add;
            blend.color.srcFactor = WGPUBlendFactor_Constant;
            blend.color.dstFactor = WGPUBlendFactor_Zero;
        } else if (bm == 5u) {
            blend.color.operation = WGPUBlendOperation_Add;
            blend.color.srcFactor = WGPUBlendFactor_One;
            blend.color.dstFactor = WGPUBlendFactor_One;
            frag_entry = may_discard ? "hw_fs_as_add" : "hw_fs_as_add_opaque";
        } else if (bm == 6u) {
            blend.color.operation = WGPUBlendOperation_ReverseSubtract;
            blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
            blend.color.dstFactor = WGPUBlendFactor_SrcAlpha;
            frag_entry = may_discard ? "hw_fs_as_srca" : "hw_fs_as_srca_opaque";
        } else if (bm == 7u || bm == 8u) {
            blend.color.operation = WGPUBlendOperation_Add;
            blend.color.srcFactor = WGPUBlendFactor_Src1;
            blend.color.dstFactor = WGPUBlendFactor_OneMinusSrc1;
            frag_mod = g_hw.draw_ds_module;
            frag_entry = bm == 7u ? (may_discard ? "hw_fs_ds_lerp" : "hw_fs_ds_lerp_opaque")
                                  : (may_discard ? "hw_fs_ds_lerp_rev" : "hw_fs_ds_lerp_rev_opaque");
        }
        color.blend = &blend;
    }

    WGPUFragmentState frag = WGPU_FRAGMENT_STATE_INIT;
    frag.module = frag_mod;
    frag.entryPoint = view(frag_entry);
    frag.constantCount = 1;
    frag.constants = &scale_const;
    frag.targetCount = 1;
    frag.targets = &color;

    static constexpr WGPUCompareFunction kCompare[4] = {
        WGPUCompareFunction_Never,
        WGPUCompareFunction_Always,
        WGPUCompareFunction_GreaterEqual,
        WGPUCompareFunction_Greater,
    };
    const bool z_en = (base & 128u) != 0;
    const bool z_wr = z_en && (base & 64u) != 0;
    WGPUDepthStencilState ds = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds.format = WGPUTextureFormat_Depth32Float;
    ds.depthWriteEnabled = z_wr ? WGPUOptionalBool_True : WGPUOptionalBool_False;
    ds.depthCompare = z_en ? kCompare[(base >> 4) & 3u] : WGPUCompareFunction_Always;

    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = g_hw.draw_pl;
    rd.vertex.module = g_hw.draw_module;
    rd.vertex.entryPoint = view("hw_vs");
    rd.vertex.constantCount = 1;
    rd.vertex.constants = &scale_const;
    rd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    rd.primitive.cullMode = WGPUCullMode_None;
    rd.depthStencil = &ds;
    rd.fragment = &frag;
    g_hw.draw_pipelines[idx] = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    return g_hw.draw_pipelines[idx];
}

void release_hw() {
    auto &t = g_hw.target;
    if (t.import_color_bg) wgpuBindGroupRelease(t.import_color_bg);
    if (t.export_bg) wgpuBindGroupRelease(t.export_bg);
    if (t.display_bg) wgpuBindGroupRelease(t.display_bg);
    if (t.color_view) wgpuTextureViewRelease(t.color_view);
    if (t.depth_view) wgpuTextureViewRelease(t.depth_view);
    if (t.color_tex) {
        wgpuTextureDestroy(t.color_tex);
        wgpuTextureRelease(t.color_tex);
    }
    if (t.depth_tex) {
        wgpuTextureDestroy(t.depth_tex);
        wgpuTextureRelease(t.depth_tex);
    }
    t = {};
    for (auto &p : g_hw.draw_pipelines) {
        if (p) wgpuRenderPipelineRelease(p);
        p = nullptr;
    }
    if (g_hw.import_depth_bg) wgpuBindGroupRelease(g_hw.import_depth_bg);
    if (g_hw.draw_bg) wgpuBindGroupRelease(g_hw.draw_bg);
    if (g_hw.atlas_pack_bg) wgpuBindGroupRelease(g_hw.atlas_pack_bg);
    if (g_hw.import_color_pipeline) wgpuComputePipelineRelease(g_hw.import_color_pipeline);
    if (g_hw.import_depth_pipeline) wgpuRenderPipelineRelease(g_hw.import_depth_pipeline);
    if (g_hw.export_pipeline) wgpuComputePipelineRelease(g_hw.export_pipeline);
    if (g_hw.display_pipeline) wgpuComputePipelineRelease(g_hw.display_pipeline);
    if (g_hw.atlas_pack_pipeline) wgpuComputePipelineRelease(g_hw.atlas_pack_pipeline);
    if (g_hw.draw_module) wgpuShaderModuleRelease(g_hw.draw_module);
    if (g_hw.draw_ds_module) wgpuShaderModuleRelease(g_hw.draw_ds_module);
    if (g_hw.atlas_sampler) wgpuSamplerRelease(g_hw.atlas_sampler);
    if (g_hw.atlas_view) wgpuTextureViewRelease(g_hw.atlas_view);
    if (g_hw.atlas_tex) {
        wgpuTextureDestroy(g_hw.atlas_tex);
        wgpuTextureRelease(g_hw.atlas_tex);
    }
    if (g_hw.import_color_pl) wgpuPipelineLayoutRelease(g_hw.import_color_pl);
    if (g_hw.import_depth_pl) wgpuPipelineLayoutRelease(g_hw.import_depth_pl);
    if (g_hw.export_pl) wgpuPipelineLayoutRelease(g_hw.export_pl);
    if (g_hw.draw_pl) wgpuPipelineLayoutRelease(g_hw.draw_pl);
    if (g_hw.display_pl) wgpuPipelineLayoutRelease(g_hw.display_pl);
    if (g_hw.atlas_pack_pl) wgpuPipelineLayoutRelease(g_hw.atlas_pack_pl);
    if (g_hw.import_color_bgl) wgpuBindGroupLayoutRelease(g_hw.import_color_bgl);
    if (g_hw.import_depth_bgl) wgpuBindGroupLayoutRelease(g_hw.import_depth_bgl);
    if (g_hw.export_bgl) wgpuBindGroupLayoutRelease(g_hw.export_bgl);
    if (g_hw.draw_bgl) wgpuBindGroupLayoutRelease(g_hw.draw_bgl);
    if (g_hw.display_bgl) wgpuBindGroupLayoutRelease(g_hw.display_bgl);
    if (g_hw.atlas_pack_bgl) wgpuBindGroupLayoutRelease(g_hw.atlas_pack_bgl);
    g_hw = {};
}

void init_hw() {
    g_hw = {};
    bool env_enabled = true;
    if (const char *v = std::getenv("PS2_GPU_HW_RASTER")) env_enabled = std::atoi(v) != 0;
    if (!env_enabled) return;
    WGPULimits dev_limits = WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(g_device, &dev_limits) != WGPUStatus_Success) return;
    if (dev_limits.maxStorageBuffersPerShaderStage < 3 || dev_limits.maxStorageTexturesPerShaderStage < 1 ||
        dev_limits.maxSampledTexturesPerShaderStage < 2 || dev_limits.maxColorAttachments < 1)
        return;
    g_hw.max_tex_dim = dev_limits.maxTextureDimension2D >= 2048 ? dev_limits.maxTextureDimension2D : 2048u;

    WGPUConstantEntry scale_const = WGPU_CONSTANT_ENTRY_INIT;
    scale_const.key = view("SCALE");
    scale_const.value = static_cast<double>(g_scale);

    auto make_shader = [](const char *code) {
        WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
        src.code = view(code);
        WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain = &src.chain;
        return wgpuDeviceCreateShaderModule(g_device, &md);
    };

    // 1. vram_to_rt_color
    {
        WGPUBindGroupLayoutEntry le[4] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        le[0].binding = 0;
        le[0].visibility = WGPUShaderStage_Compute;
        le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[1].binding = 1;
        le[1].visibility = WGPUShaderStage_Compute;
        le[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[2].binding = 2;
        le[2].visibility = WGPUShaderStage_Compute;
        le[2].buffer.type = WGPUBufferBindingType_Uniform;
        le[2].buffer.hasDynamicOffset = true;
        le[2].buffer.minBindingSize = kParamStride;
        le[3].binding = 3;
        le[3].visibility = WGPUShaderStage_Compute;
        le[3].storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
        le[3].storageTexture.format = WGPUTextureFormat_RGBA8Unorm;
        le[3].storageTexture.viewDimension = WGPUTextureViewDimension_2D;
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 4;
        ld.entries = le;
        g_hw.import_color_bgl = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &g_hw.import_color_bgl;
        g_hw.import_color_pl = wgpuDeviceCreatePipelineLayout(g_device, &pld);
        WGPUShaderModule mod = make_shader(kHwImportColorShader);
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = g_hw.import_color_pl;
        cd.compute.module = mod;
        cd.compute.entryPoint = view("vram_to_rt_color");
        cd.compute.constantCount = 1;
        cd.compute.constants = &scale_const;
        g_hw.import_color_pipeline = wgpuDeviceCreateComputePipeline(g_device, &cd);
        wgpuShaderModuleRelease(mod);
    }

    // 2. vram_to_rt_depth
    {
        WGPUBindGroupLayoutEntry le[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        le[0].binding = 0;
        le[0].visibility = WGPUShaderStage_Fragment;
        le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[1].binding = 1;
        le[1].visibility = WGPUShaderStage_Fragment;
        le[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[2].binding = 2;
        le[2].visibility = WGPUShaderStage_Fragment;
        le[2].buffer.type = WGPUBufferBindingType_Uniform;
        le[2].buffer.hasDynamicOffset = true;
        le[2].buffer.minBindingSize = kParamStride;
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 3;
        ld.entries = le;
        g_hw.import_depth_bgl = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &g_hw.import_depth_bgl;
        g_hw.import_depth_pl = wgpuDeviceCreatePipelineLayout(g_device, &pld);
        WGPUShaderModule mod = make_shader(kHwImportDepthShader);
        WGPUFragmentState frag = WGPU_FRAGMENT_STATE_INIT;
        frag.module = mod;
        frag.entryPoint = view("vram_to_rt_depth_fs");
        frag.constantCount = 1;
        frag.constants = &scale_const;
        frag.targetCount = 0;
        frag.targets = nullptr;
        WGPUDepthStencilState ds = WGPU_DEPTH_STENCIL_STATE_INIT;
        ds.format = WGPUTextureFormat_Depth32Float;
        ds.depthWriteEnabled = WGPUOptionalBool_True;
        ds.depthCompare = WGPUCompareFunction_Always;
        WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        rd.layout = g_hw.import_depth_pl;
        rd.vertex.module = mod;
        rd.vertex.entryPoint = view("vram_to_rt_depth_vs");
        rd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        rd.primitive.cullMode = WGPUCullMode_None;
        rd.depthStencil = &ds;
        rd.fragment = &frag;
        g_hw.import_depth_pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
        wgpuShaderModuleRelease(mod);
    }

    // 3. rt_to_vram
    {
        WGPUBindGroupLayoutEntry le[5] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        le[0].binding = 0;
        le[0].visibility = WGPUShaderStage_Compute;
        le[0].buffer.type = WGPUBufferBindingType_Storage;
        le[1].binding = 1;
        le[1].visibility = WGPUShaderStage_Compute;
        le[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[2].binding = 2;
        le[2].visibility = WGPUShaderStage_Compute;
        le[2].buffer.type = WGPUBufferBindingType_Uniform;
        le[2].buffer.hasDynamicOffset = true;
        le[2].buffer.minBindingSize = kParamStride;
        le[3].binding = 3;
        le[3].visibility = WGPUShaderStage_Compute;
        le[3].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        le[3].texture.viewDimension = WGPUTextureViewDimension_2D;
        le[4].binding = 4;
        le[4].visibility = WGPUShaderStage_Compute;
        le[4].texture.sampleType = WGPUTextureSampleType_Depth;
        le[4].texture.viewDimension = WGPUTextureViewDimension_2D;
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 5;
        ld.entries = le;
        g_hw.export_bgl = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &g_hw.export_bgl;
        g_hw.export_pl = wgpuDeviceCreatePipelineLayout(g_device, &pld);
        WGPUShaderModule mod = make_shader(kHwExportShader);
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = g_hw.export_pl;
        cd.compute.module = mod;
        cd.compute.entryPoint = view("rt_to_vram");
        cd.compute.constantCount = 1;
        cd.compute.constants = &scale_const;
        g_hw.export_pipeline = wgpuDeviceCreateComputePipeline(g_device, &cd);
        wgpuShaderModuleRelease(mod);
    }

    // 4. hw_draw + texture atlas
    {
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.size = {kHwAtlasSize, kHwAtlasSize, 1};
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        td.dimension = WGPUTextureDimension_2D;
        td.format = WGPUTextureFormat_RGBA8Unorm;
        td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_StorageBinding;
        g_hw.atlas_tex = wgpuDeviceCreateTexture(g_device, &td);
        if (g_hw.atlas_tex) g_hw.atlas_view = wgpuTextureCreateView(g_hw.atlas_tex, nullptr);
        WGPUSamplerDescriptor sd = WGPU_SAMPLER_DESCRIPTOR_INIT;
        sd.addressModeU = WGPUAddressMode_ClampToEdge;
        sd.addressModeV = WGPUAddressMode_ClampToEdge;
        sd.addressModeW = WGPUAddressMode_ClampToEdge;
        sd.magFilter = WGPUFilterMode_Linear;
        sd.minFilter = WGPUFilterMode_Linear;
        sd.mipmapFilter = WGPUMipmapFilterMode_Nearest;
        sd.maxAnisotropy = 1;
        g_hw.atlas_sampler = wgpuDeviceCreateSampler(g_device, &sd);

        WGPUBindGroupLayoutEntry pe[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        pe[0].binding = 0;
        pe[0].visibility = WGPUShaderStage_Compute;
        pe[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        pe[1].binding = 1;
        pe[1].visibility = WGPUShaderStage_Compute;
        pe[1].buffer.type = WGPUBufferBindingType_Uniform;
        pe[1].buffer.hasDynamicOffset = true;
        pe[1].buffer.minBindingSize = kParamStride;
        pe[2].binding = 2;
        pe[2].visibility = WGPUShaderStage_Compute;
        pe[2].storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
        pe[2].storageTexture.format = WGPUTextureFormat_RGBA8Unorm;
        pe[2].storageTexture.viewDimension = WGPUTextureViewDimension_2D;
        WGPUBindGroupLayoutDescriptor pld0 = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        pld0.entryCount = 3;
        pld0.entries = pe;
        g_hw.atlas_pack_bgl = wgpuDeviceCreateBindGroupLayout(g_device, &pld0);
        WGPUPipelineLayoutDescriptor ppld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        ppld.bindGroupLayoutCount = 1;
        ppld.bindGroupLayouts = &g_hw.atlas_pack_bgl;
        g_hw.atlas_pack_pl = wgpuDeviceCreatePipelineLayout(g_device, &ppld);
        WGPUShaderModule pmod = make_shader(kHwAtlasPackShader);
        WGPUComputePipelineDescriptor pcd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        pcd.layout = g_hw.atlas_pack_pl;
        pcd.compute.module = pmod;
        pcd.compute.entryPoint = view("pack_atlas");
        g_hw.atlas_pack_pipeline = wgpuDeviceCreateComputePipeline(g_device, &pcd);
        wgpuShaderModuleRelease(pmod);

        WGPUBindGroupLayoutEntry le[5] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        le[0].binding = 0;
        le[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
        le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[1].binding = 1;
        le[1].visibility = WGPUShaderStage_Fragment;
        le[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[2].binding = 2;
        le[2].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
        le[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        le[2].buffer.hasDynamicOffset = false;
        le[2].buffer.minBindingSize = 0;
        le[3].binding = 3;
        le[3].visibility = WGPUShaderStage_Fragment;
        le[3].texture.sampleType = WGPUTextureSampleType_Float;
        le[3].texture.viewDimension = WGPUTextureViewDimension_2D;
        le[4].binding = 4;
        le[4].visibility = WGPUShaderStage_Fragment;
        le[4].sampler.type = WGPUSamplerBindingType_Filtering;
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 5;
        ld.entries = le;
        g_hw.draw_bgl = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &g_hw.draw_bgl;
        g_hw.draw_pl = wgpuDeviceCreatePipelineLayout(g_device, &pld);
        g_hw.draw_module = make_shader(kHwDrawShader);
        if (g_dual_source) g_hw.draw_ds_module = make_shader(kHwDrawDsShader);
        g_hw.dual_source = g_hw.draw_ds_module != nullptr;
    }

    // 5. hw_display
    {
        WGPUBindGroupLayoutEntry le[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                          WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        le[0].binding = 0;
        le[0].visibility = WGPUShaderStage_Compute;
        le[0].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        le[0].texture.viewDimension = WGPUTextureViewDimension_2D;
        le[1].binding = 1;
        le[1].visibility = WGPUShaderStage_Compute;
        le[1].buffer.type = WGPUBufferBindingType_Storage;
        le[2].binding = 2;
        le[2].visibility = WGPUShaderStage_Compute;
        le[2].buffer.type = WGPUBufferBindingType_Uniform;
        le[2].buffer.hasDynamicOffset = true;
        le[2].buffer.minBindingSize = kParamStride;
        WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 3;
        ld.entries = le;
        g_hw.display_bgl = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
        WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &g_hw.display_bgl;
        g_hw.display_pl = wgpuDeviceCreatePipelineLayout(g_device, &pld);
        WGPUShaderModule mod = make_shader(kHwDisplayShader);
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = g_hw.display_pl;
        cd.compute.module = mod;
        cd.compute.entryPoint = view("hw_display");
        cd.compute.constantCount = 1;
        cd.compute.constants = &scale_const;
        g_hw.display_pipeline = wgpuDeviceCreateComputePipeline(g_device, &cd);
        wgpuShaderModuleRelease(mod);
    }

    if (!g_hw.import_color_pipeline || !g_hw.import_depth_pipeline || !g_hw.export_pipeline || !g_hw.draw_module ||
        !g_hw.display_pipeline || !g_hw.atlas_tex || !g_hw.atlas_view || !g_hw.atlas_sampler || !g_hw.atlas_pack_pipeline) {
        release_hw();
        return;
    }
    g_hw.enabled = true;
    // Pre-warm the hottest opaque render pipelines to avoid mid-race compilation stalls.
    for (std::uint32_t cwm : {7u, 15u})
        for (std::uint32_t ztst : {1u, 2u})
            for (std::uint32_t zw : {0u, 1u})
                for (std::uint32_t disc : {0u, 256u}) (void)get_hw_draw_pipeline(cwm | (ztst << 4) | (zw << 6) | (1u << 7) | disc);
}

void rebuild_group() {
    if (g_group) wgpuBindGroupRelease(g_group);
    if (g_ro_group) wgpuBindGroupRelease(g_ro_group);
    WGPUBindGroupEntry e[8] = {};
    WGPUBuffer buffers[8] = {g_vram, g_tables, g_params, g_data, g_clut, g_scratch, g_cache, g_decoded};
    for (int i = 0; i < 8; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = static_cast<std::uint32_t>(i);
        e[i].buffer = buffers[i];
        e[i].size = i == 2 ? kParamStride : WGPU_WHOLE_SIZE;
    }
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_layout;
    d.entryCount = 8;
    d.entries = e;
    g_group = wgpuDeviceCreateBindGroup(g_device, &d);
    d.layout = g_ro_layout;
    g_ro_group = wgpuDeviceCreateBindGroup(g_device, &d);
    rebuild_hw_bind_groups();
}

void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>(g_arena.size() * 4, 16);
    if (data_bytes > g_data_size) {
        retire_buffer(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        retire_buffer(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, WGPUBufferUsage_Uniform | WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
void profile_submit() {
    constexpr std::uint32_t kMax = 2048;
    if (!g_profile_queries) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = kMax * 2;
        g_profile_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_profile_resolve = make_buffer(kMax * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_profile_read = make_buffer(kMax * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    ensure_capacity();
    wgpuQueueWriteBuffer(g_queue, g_data, 0, g_arena.data(), g_arena.size() * 4);
    wgpuQueueWriteBuffer(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(g_commands.size(), kMax));
    for (std::uint32_t i = 0; i < g_commands.size(); ++i) {
        const Command &c = g_commands[i];
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_profile_queries;
        writes.beginningOfPassWriteIndex = i * 2;
        writes.endOfPassWriteIndex = i * 2 + 1;
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        if (i < n) cd.timestampWrites = &writes;
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
        wgpuComputePassEncoderSetPipeline(pass, g_pipelines[c.pipeline]);
        const std::uint32_t offset = c.param * kParamStride;
        WGPUBindGroup group = ((kRoPipelineMask >> c.pipeline) & 1u) ? g_ro_group : g_group;
        wgpuComputePassEncoderSetBindGroup(pass, 0, group, 1, &offset);
        if (c.x && c.y) wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (n) {
        wgpuCommandEncoderResolveQuerySet(enc, g_profile_queries, 0, n * 2, g_profile_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_profile_resolve, 0, g_profile_read, 0, n * 16);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    submit_command(cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (n) {
        bool done = false;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
        cb.userdata1 = &done;
        const WGPUFuture future = wgpuBufferMapAsync(g_profile_read, WGPUMapMode_Read, 0, n * 16, cb);
        wait_until(done, future);
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_profile_read, 0, n * 16));
        std::size_t info = 0;
        for (std::uint32_t i = 0; t && i < n; ++i) {
            while (info < g_command_info.size() && g_command_info[info].index < i) ++info;
            std::fprintf(g_profile_out, "%llu %u %s %llu %u %u", static_cast<unsigned long long>(frame_count()), i,
                         kEntryPoints[g_commands[i].pipeline],
                         static_cast<unsigned long long>(t[i * 2 + 1] > t[i * 2] ? t[i * 2 + 1] - t[i * 2] : 0), g_commands[i].x,
                         g_commands[i].y);
            if (info < g_command_info.size() && g_command_info[info].index == i)
                for (std::uint32_t v : g_command_info[info].values) std::fprintf(g_profile_out, " %u", v);
            std::fprintf(g_profile_out, "\n");
        }
        wgpuBufferUnmap(g_profile_read);
    }
    g_palettes = {};
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_decoded_used = 0;
    g_decoded_cache.clear();
    g_decoded_index.clear();
    reset_hw_atlas();
    g_clut_loads = 0;
}
#endif

// Reuse mapped upload buffers on the selected browser path. Their GPU copies
// share the compute command buffer; unavailable slots keep normal queue writes.
#ifdef __EMSCRIPTEN__
void finish_checkpoint() {
    auto &r = recovery;
    if (!r.pending || !r.complete) return;
    r.pending = false;
    if (!r.mapped) {
        r.dirty.bits |= r.captured.bits;
        return;
    }
    if (!r.snapshot) r.snapshot = std::make_unique_for_overwrite<std::uint32_t[]>(g_copy_words + kClutEntries);
    // At most 32 disjoint VRAM runs, followed by the active palette.
    unsigned runs[2 * 33], count = 0;
    const unsigned samples = g_scale * g_scale;
    r.captured.visit([&](unsigned first, unsigned bytes) {
        runs[count++] = first * samples;
        runs[count++] = bytes * samples;
    });
    runs[count++] = g_copy_words * 4;
    runs[count++] = kClutEntries * 4;
    const bool ok = ps2_webgpu_read_checkpoint(r.staging, r.snapshot.get(), runs, count / 2, r.capture_bytes);
    wgpuBufferUnmap(r.staging);
    if (!ok) {
        r.dirty.bits |= r.captured.bits;
        r.pending_hw = {};
        r.pending_decodes.clear();
        return;
    }
    r.have_snapshot = r.valid = true;
    r.slot = r.pending_slot;
    r.snapshot_hw = r.pending_hw;
    r.snapshot_decodes = std::move(r.pending_decodes);
    r.snapshot_atlas_x = r.pending_atlas_x;
    r.snapshot_atlas_y = r.pending_atlas_y;
    r.snapshot_atlas_row_h = r.pending_atlas_row_h;
    r.pending_decodes.clear();
    r.pending_hw = {};
    const unsigned first = r.cut == r.records.size() ? r.used : r.records[r.cut].start;
    r.records.erase(r.records.begin(), r.records.begin() + r.cut);
    r.log.discard(first, r.used);
    r.used -= first;
    for (auto &record : r.records) record.start -= first;
}

bool checkpoint(WGPUCommandEncoder encoder) {
    auto &r = recovery;
    if (g_hw.target.active && (g_hw.target.fb_dirty || g_hw.target.z_dirty)) return false;
    if (r.pending || (!r.overflow && r.used < Recovery::threshold && r.records.size() < 32768)) return false;
    if (r.overflow) {
        // Never replay a partial history. Re-arm after the next complete map.
        r.valid = r.overflow = false;
        r.records.clear();
        r.log.discard(r.used, r.used);
        r.used = 0;
    }
    const unsigned bytes = g_copy_words * 4, palette = kClutEntries * 4;
    if (!r.staging) r.staging = make_buffer(bytes + palette, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    r.captured = r.dirty;
    r.dirty = {};
    unsigned cursor = 0, samples = g_scale * g_scale;
    r.captured.visit([&](unsigned first, unsigned length) {
        wgpuCommandEncoderCopyBufferToBuffer(encoder, g_vram, first * samples, r.staging, cursor, length * samples);
        cursor += length * samples;
    });
    wgpuCommandEncoderCopyBufferToBuffer(encoder, g_clut, g_clut_slot * palette, r.staging, cursor, palette);
    r.capture_bytes = cursor + palette;
    r.pending_slot = g_clut_slot;
    r.cut = r.records.size();
    const HwTarget &t = g_hw.target;
    r.pending_hw = {t.active,   t.fb_valid, t.z_valid,  t.key.fbp,     t.key.fbw,     t.key.fpsm,   t.key.zbp,
                    t.key.zpsm, t.native_w, t.native_h, t.fb_range.lo, t.fb_range.hi, t.z_range.lo, t.z_range.hi};
    r.pending_decodes.clear();
    return true;
}

void map_checkpoint() {
    auto &r = recovery;
    r.pending = true;
    r.complete = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
        recovery.mapped = status == WGPUMapAsyncStatus_Success;
        recovery.complete = true;
    };
    r.future = wgpuBufferMapAsync(r.staging, WGPUMapMode_Read, 0, r.capture_bytes, cb);
}
#endif

void submit(WGPUTextureView present_view = nullptr, WGPUBuffer copy_target = nullptr, std::uint64_t copy_bytes = 0,
            WGPUBuffer copy_source = nullptr, std::uint64_t copy_offset = 0, [[maybe_unused]] bool surface_frame = false,
            const BlitTexCopy *tex_copy = nullptr) {
    WGPUBuffer src_buf = copy_source ? copy_source : g_scratch;
    if (g_commands.empty() && !present_view) {
        if (copy_target) submit_copy(src_buf, copy_target, copy_bytes, copy_offset);
        return;
    }
    flush_cache_writes();
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    bool has_hw = false;
    for (const Command &c : g_commands) {
        if (c.pipeline >= kComputePipelines) {
            has_hw = true;
            break;
        }
    }
    if (!has_hw && g_profile_out && !present_view && g_timestamps && frame_count() >= g_profile_from && frame_count() < g_profile_to) {
        profile_submit();
        // Profiling waits for its timestamp readback before the display copy,
        // preserving the diagnostic path's existing submission order.
        if (copy_target) submit_copy(src_buf, copy_target, copy_bytes, copy_offset);
        return;
    }
#else
    bool has_hw = false;
    for (const Command &c : g_commands) {
        if (c.pipeline >= kComputePipelines) {
            has_hw = true;
            break;
        }
    }
#endif
    ensure_capacity();
    WGPUCommandEncoder enc = nullptr;
#ifdef __EMSCRIPTEN__
    int upload = 0;
    if (g_staged_uploads) {
        enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        upload = ps2_webgpu_stage_uploads(g_device, enc, g_data, g_params, g_arena.data(), g_arena.size() * 4, g_param_records.data(),
                                          g_param_records.size() * kParamStride);
    }
    if (!upload)
#endif
    {
        if (!g_arena.empty()) wgpuQueueWriteBuffer(g_queue, g_data, 0, g_arena.data(), g_arena.size() * 4);
        if (!g_param_records.empty())
            wgpuQueueWriteBuffer(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    }
    if (g_query_ready) {
        const void *mapped = wgpuBufferGetConstMappedRange(g_query_read, 0, 16);
        if (mapped) {
            std::uint64_t t[2];
            std::memcpy(t, mapped, sizeof t);
            if (t[1] > t[0]) {
                g_measured_ns += t[1] - t[0];
                ++g_measured;
            }
        }
        wgpuBufferUnmap(g_query_read);
        g_query_ready = g_query_pending = false;
    }
    const bool measure = g_timestamps && !g_query_pending && !has_hw;
    if (!enc) enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    std::vector<WGPUTexture> retired_textures;
    auto encode_compute_run = [&](std::size_t begin, std::size_t end, const WGPUComputePassDescriptor *desc) {
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, desc);
        ++g_total_passes;
#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
        static_assert(sizeof(WGPUComputePipeline) == 4 && sizeof(Command) == 16 && sizeof(Pipeline) == 4);
        static_assert(offsetof(Command, pipeline) == 0 && offsetof(Command, x) == 4 && offsetof(Command, y) == 8 &&
                      offsetof(Command, param) == 12);
        unsigned offset;
        ps2_webgpu_encode_pass(pass, g_group, g_ro_group, kRoPipelineMask, g_pipelines, g_commands.data() + begin,
                               static_cast<unsigned>(end - begin), kParamStride, &offset);
#else
        Pipeline current = kPipelines;
        for (std::size_t k = begin; k < end; ++k) {
            const Command &c = g_commands[k];
            if constexpr (kDiagnostics) ++g_dispatches[c.pipeline];
            if (c.pipeline != current) {
                wgpuComputePassEncoderSetPipeline(pass, g_pipelines[c.pipeline]);
                current = c.pipeline;
            }
            const std::uint32_t offset = c.param * kParamStride;
            WGPUBindGroup group = ((kRoPipelineMask >> c.pipeline) & 1u) ? g_ro_group : g_group;
            wgpuComputePassEncoderSetBindGroup(pass, 0, group, 1, &offset);
            if (c.x && c.y) wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        }
#endif
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    };
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    if constexpr (kDiagnostics) ++g_submits;
#endif
    if (!has_hw) {
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_queries;
        writes.beginningOfPassWriteIndex = 0;
        writes.endOfPassWriteIndex = 1;
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        if (measure) cd.timestampWrites = &writes;
        encode_compute_run(0, g_commands.size(), &cd);
    } else {
        std::size_t i = 0;
        while (i < g_commands.size()) {
            const Pipeline kind = g_commands[i].pipeline;
            if (kind < kComputePipelines) {
                std::size_t j = i + 1;
                while (j < g_commands.size() && g_commands[j].pipeline < kComputePipelines) ++j;
                WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
                encode_compute_run(i, j, &cd);
                i = j;
            } else if (kind == kHwImportColor) {
                const Command &c = g_commands[i];
                const auto &p = g_param_records[c.param];
                ensure_hw_target_textures(p[3], p[4], &retired_textures);
                WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
                WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
                ++g_total_passes;
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
                if constexpr (kDiagnostics) ++g_dispatches[kind];
#endif
                wgpuComputePassEncoderSetPipeline(pass, g_hw.import_color_pipeline);
                const std::uint32_t offset = c.param * kParamStride;
                wgpuComputePassEncoderSetBindGroup(pass, 0, g_hw.target.import_color_bg, 1, &offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                ++i;
            } else if (kind == kHwImportDepth) {
                const Command &c = g_commands[i];
                const auto &p = g_param_records[c.param];
                ensure_hw_target_textures(p[3], p[4], &retired_textures);
                WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                da.view = g_hw.target.depth_view;
                da.depthLoadOp = WGPULoadOp_Clear;
                da.depthStoreOp = WGPUStoreOp_Store;
                da.depthClearValue = 0.0f;
                WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                rd.colorAttachmentCount = 0;
                rd.colorAttachments = nullptr;
                rd.depthStencilAttachment = &da;
                WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
                ++g_total_passes;
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
                if constexpr (kDiagnostics) ++g_dispatches[kind];
#endif
                wgpuRenderPassEncoderSetViewport(rp, 0.0f, 0.0f, static_cast<float>(p[3]), static_cast<float>(p[4]), 0.0f, 1.0f);
                wgpuRenderPassEncoderSetPipeline(rp, g_hw.import_depth_pipeline);
                const std::uint32_t offset = c.param * kParamStride;
                wgpuRenderPassEncoderSetBindGroup(rp, 0, g_hw.import_depth_bg, 1, &offset);
                wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
                wgpuRenderPassEncoderEnd(rp);
                wgpuRenderPassEncoderRelease(rp);
                ++i;
            } else if (kind == kHwDraw) {
                const auto &p0 = g_param_records[g_commands[i].param];
                const std::uint32_t rt_wh = p0[3];
                const std::uint32_t rt_w = rt_wh & 0xFFFFu, rt_h = rt_wh >> 16;
                ensure_hw_target_textures(rt_w, rt_h, &retired_textures);
                std::size_t j = i + 1;
                while (j < g_commands.size() && g_commands[j].pipeline == kHwDraw) {
                    if (g_param_records[g_commands[j].param][3] != rt_wh) break;
                    ++j;
                }
                WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                color.view = g_hw.target.color_view;
                color.loadOp = WGPULoadOp_Load;
                color.storeOp = WGPUStoreOp_Store;
                WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                da.view = g_hw.target.depth_view;
                da.depthLoadOp = WGPULoadOp_Load;
                da.depthStoreOp = WGPUStoreOp_Store;
                da.depthClearValue = 0.0f;
                WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                rd.colorAttachmentCount = 1;
                rd.colorAttachments = &color;
                rd.depthStencilAttachment = &da;
                WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
                ++g_total_passes;
                wgpuRenderPassEncoderSetViewport(rp, 0.0f, 0.0f, static_cast<float>(rt_w), static_cast<float>(rt_h), 0.0f, 1.0f);
#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
                for (std::size_t k = i; k < j; ++k) {
                    const std::uint32_t pk = g_param_records[g_commands[k].param][8] & 0xFFFFu;
                    if (!g_hw.draw_pipelines[pk]) get_hw_draw_pipeline(pk);
                }
                static_assert(sizeof(WGPURenderPipeline) == 4 && sizeof(Command) == 16 && sizeof(Pipeline) == 4);
                static_assert(sizeof(g_param_records[0]) == kParamStride);
                ps2_webgpu_encode_hw_pass(rp, g_hw.draw_bg, g_hw.draw_pipelines, g_param_records.data(), kParamStride / 4,
                                          g_commands.data() + i, static_cast<unsigned>(j - i));
#else
                wgpuRenderPassEncoderSetBindGroup(rp, 0, g_hw.draw_bg, 0, nullptr);
                std::uint32_t cur_pipe = ~0u, cur_fix = ~0u;
                for (std::size_t k = i; k < j; ++k) {
                    const Command &c = g_commands[k];
                    const auto &p = g_param_records[c.param];
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
                    if constexpr (kDiagnostics) ++g_dispatches[kind];
#endif
                    const std::uint32_t pk = p[8] & 0xFFFFu;
                    if (pk != cur_pipe) {
                        cur_pipe = pk;
                        wgpuRenderPassEncoderSetPipeline(rp, get_hw_draw_pipeline(cur_pipe));
                    }
                    if (cur_pipe >= 512u && cur_pipe < 2560u) {
                        const std::uint32_t fix = p[8] >> 16;
                        if (fix != cur_fix) {
                            cur_fix = fix;
                            const double f = static_cast<double>(cur_fix) / 128.0;
                            const WGPUColor bc = {f, f, f, 1.0};
                            wgpuRenderPassEncoderSetBlendConstant(rp, &bc);
                        }
                    }
                    wgpuRenderPassEncoderSetScissorRect(rp, p[6] & 0xFFFFu, p[6] >> 16, p[7] & 0xFFFFu, p[7] >> 16);
                    wgpuRenderPassEncoderDraw(rp, c.y, 1, c.x, c.param);
                }
#endif
                wgpuRenderPassEncoderEnd(rp);
                wgpuRenderPassEncoderRelease(rp);
                i = j;
            } else if (kind == kHwExport) {
                const Command &c = g_commands[i];
                const auto &p = g_param_records[c.param];
                ensure_hw_target_textures(p[5] & 0xFFFFu, p[5] >> 16, &retired_textures);
                WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
                WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
                ++g_total_passes;
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
                if constexpr (kDiagnostics) ++g_dispatches[kind];
#endif
                wgpuComputePassEncoderSetPipeline(pass, g_hw.export_pipeline);
                const std::uint32_t offset = c.param * kParamStride;
                wgpuComputePassEncoderSetBindGroup(pass, 0, g_hw.target.export_bg, 1, &offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                ++i;
            } else if (kind == kHwAtlasPack) {
                WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
                WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
                ++g_total_passes;
                wgpuComputePassEncoderSetPipeline(pass, g_hw.atlas_pack_pipeline);
                std::size_t j = i;
                while (j < g_commands.size() && g_commands[j].pipeline == kHwAtlasPack) {
                    const Command &c = g_commands[j];
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
                    if constexpr (kDiagnostics) ++g_dispatches[kind];
#endif
                    const std::uint32_t offset = c.param * kParamStride;
                    wgpuComputePassEncoderSetBindGroup(pass, 0, g_hw.atlas_pack_bg, 1, &offset);
                    wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
                    ++j;
                }
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                i = j;
            } else { // kHwDisplay
                const Command &c = g_commands[i];
                const auto &p = g_param_records[c.param];
                ensure_hw_target_textures(p[0], p[1], &retired_textures);
                WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
                WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
                ++g_total_passes;
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
                if constexpr (kDiagnostics) ++g_dispatches[kind];
#endif
                wgpuComputePassEncoderSetPipeline(pass, g_hw.display_pipeline);
                const std::uint32_t offset = c.param * kParamStride;
                wgpuComputePassEncoderSetBindGroup(pass, 0, g_hw.target.display_bg, 1, &offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                ++i;
            }
        }
    }
    if (measure) {
        wgpuCommandEncoderResolveQuerySet(enc, g_queries, 0, 2, g_query_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_query_resolve, 0, g_query_read, 0, 16);
    }
    // The display or download compute pass has ended. Copy its output before
    // finishing this encoder, so readback needs no second command buffer.
    if (copy_target) wgpuCommandEncoderCopyBufferToBuffer(enc, src_buf, copy_offset, copy_target, 0, copy_bytes);
#ifdef __EMSCRIPTEN__
    bool capture = false;
    if (recovery.enabled) {
        if (!recovery.lost) finish_checkpoint();
        recovery.append(g_arena.data(), g_arena.size(), 0, true);
        // Display submissions have flushed all pending palette changes.
        if ((surface_frame || (copy_target && !copy_source)) && !recovery.lost) capture = checkpoint(enc);
    }
#endif
    if (tex_copy) {
        WGPUTexelCopyBufferInfo src_info = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        src_info.buffer = g_scratch;
        src_info.layout.offset = tex_copy->offset;
        src_info.layout.bytesPerRow = tex_copy->width * 4u;
        src_info.layout.rowsPerImage = tex_copy->height;
        WGPUTexelCopyTextureInfo dst_info = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst_info.texture = g_blit_tex[tex_copy->slot];
        dst_info.origin = {0, 0, 0};
        const WGPUExtent3D extent = {tex_copy->width, tex_copy->height, 1};
        wgpuCommandEncoderCopyBufferToTexture(enc, &src_info, &dst_info, &extent);
        if (tex_copy->copy_prev) {
            src_info.layout.offset = tex_copy->prev_offset;
            dst_info.texture = g_blit_tex[1u - tex_copy->slot];
            wgpuCommandEncoderCopyBufferToTexture(enc, &src_info, &dst_info, &extent);
        }
    }
    if (present_view) {
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = present_view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = WGPUColor{0.0, 0.0, 0.0, 1.0};
        WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount = 1;
        rd.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
        const float w = static_cast<float>(g_surface_width), h = static_cast<float>(g_surface_height);
        const float aspect = g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
        const float vw = std::min(w, h * aspect), vh = vw / aspect;
        wgpuRenderPassEncoderSetViewport(rp, (w - vw) * 0.5f, (h - vh) * 0.5f, vw, vh, 0.0f, 1.0f);
        if (tex_copy) {
            wgpuRenderPassEncoderSetPipeline(rp, g_blit_tex_pipeline);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, g_blit_tex_group[tex_copy->slot], 0, nullptr);
        } else {
            wgpuRenderPassEncoderSetPipeline(rp, g_blit);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, g_blit_group, 0, nullptr);
        }
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    submit_command(cmd);
    for (WGPUTexture tex : retired_textures) {
        wgpuTextureDestroy(tex);
        wgpuTextureRelease(tex);
    }
#ifdef __EMSCRIPTEN__
    if (capture) map_checkpoint();
    if (upload) ps2_webgpu_uploads_submitted(upload);
#endif
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (measure) {
        g_query_pending = true;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
            if (status == WGPUMapAsyncStatus_Success)
                g_query_ready = true;
            else
                g_query_pending = false;
        };
        wgpuBufferMapAsync(g_query_read, WGPUMapMode_Read, 0, 16, cb);
    }
#ifdef __EMSCRIPTEN__
    wgpuInstanceProcessEvents(g_instance);
#else
    wgpuDevicePoll(g_device, false, nullptr);
#endif
    g_palettes = {};
    g_commands.clear();
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    g_command_info.clear();
#endif
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    const bool reset_decoded = g_decoded_used > (kDecodedWords * 7u) / 8u;
    if (reset_decoded) {
        g_decoded_used = 0;
        g_decoded_cache.clear();
        g_decoded_index.clear();
        reset_hw_atlas();
#ifdef __EMSCRIPTEN__
        if (recovery.enabled && capture) {
            recovery.pending_decodes.clear();
            recovery.pending_atlas_x = recovery.pending_atlas_y = recovery.pending_atlas_row_h = 0;
        }
#endif
    }
#ifdef __EMSCRIPTEN__
    else if (recovery.enabled && capture) {
        recovery.pending_decodes.clear();
        recovery.pending_decodes.reserve(g_decoded_cache.size());
        recovery.pending_atlas_x = g_hw.atlas_x;
        recovery.pending_atlas_y = g_hw.atlas_y;
        recovery.pending_atlas_row_h = g_hw.atlas_row_h;
        const bool evict_other_clut = !g_batch.prepared_setups;
        bool removed = false;
        for (std::size_t i = 0; i < g_decoded_cache.size();) {
            const CachedDecode &c = g_decoded_cache[i];
            if (c.key[8] == kClutSlots || c.key[8] == g_clut_slot) {
                Recovery::SnapshotDecode sd{};
                std::memcpy(sd.key, c.key, sizeof sd.key);
                sd.offset = c.offset;
                sd.atlas_xy = c.atlas_xy;
                recovery.pending_decodes.push_back(sd);
                ++i;
            } else if (evict_other_clut) {
                g_decoded_cache[i] = g_decoded_cache.back();
                g_decoded_cache.pop_back();
                removed = true;
            } else {
                ++i;
            }
        }
        if (removed) g_decoded_index.rebuild(g_decoded_cache);
    }
#endif
    g_clut_loads = 0;
}

bool copy_mapped(WGPUBuffer buffer, std::uint64_t bytes, void *out) {
#ifdef __EMSCRIPTEN__
    // Emdawn's pointer-returning API allocates and copies into temporary Wasm
    // memory. Read directly into the caller's storage to avoid that allocation
    // and a second full-frame copy on every browser readback.
    return wgpuBufferReadMappedRange(buffer, 0, out, bytes) == WGPUStatus_Success;
#else
    const void *mapped = wgpuBufferGetConstMappedRange(buffer, 0, bytes);
    if (mapped) std::memcpy(out, mapped, bytes);
    return mapped != nullptr;
#endif
}

void ensure_readback_buffer(std::uint64_t bytes) {
    if (bytes > g_readback_size) {
        retire_buffer(g_readback);
        g_readback_size = std::max(bytes, g_readback_size * 2);
        g_readback = make_buffer(g_readback_size, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
}

bool read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0, bool already_submitted = false) {
    // Display readbacks use their own asynchronous slots. Reserve synchronous
    // storage only on demand, growing to the largest actual read so far.
    if (!already_submitted) {
        ensure_readback_buffer(bytes);
        submit_copy(source, g_readback, bytes, offset);
    }
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *flag, void *) {
        if (status != WGPUMapAsyncStatus_Success) {
#ifdef __EMSCRIPTEN__
            map_failed = true;
#endif
            std::fprintf(stderr, "[gpu] map failed %d\n", static_cast<int>(status));
        }
        *static_cast<bool *>(flag) = true;
    };
    cb.userdata1 = &done;
    const WGPUFuture future = wgpuBufferMapAsync(g_readback, WGPUMapMode_Read, 0, bytes, cb);
    wait_until(done, future);
#ifdef __EMSCRIPTEN__
    if (map_failed || recovery.lost) {
        const bool attempted = recovery.attempted;
        const bool vram = source == g_vram, palette = source == g_clut;
        if (!check_device()) return false;
        if (attempted == recovery.attempted) return false;
        return read_back(vram ? g_vram : palette ? g_clut : g_scratch, bytes, out, offset);
    }
#endif
    const bool copied = copy_mapped(g_readback, bytes, out);
    wgpuBufferUnmap(g_readback);
    return copied;
}

std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w) {
    const Context &c = st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    w[0] = flags;
    w[1] = (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u;
    w[2] = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    w[3] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[4] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u;
    w[6] = zpsm;
    w[7] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[8] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[9] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    w[10] = (static_cast<std::uint32_t>(c.scissor) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 16) & 0x7FFu) << 16);
    w[11] = (static_cast<std::uint32_t>(c.scissor >> 32) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 48) & 0x7FFu) << 16);
    w[12] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    w[13] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    w[14] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[15] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) |
            (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[16] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[17] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[18] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[19] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[20] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[21] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = g_clut_slot;
    w[23] = z_max(zpsm);
    w[24] = 0xFFFFFFFFu;
    return flags;
}

bool texel_rect(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, int rect[4]) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
    for (int i = 0; i < count; ++i) {
        float u, t;
        if (fst) {
            u = static_cast<float>(v[i].u) / 16.0f;
            t = static_cast<float>(v[i].v) / 16.0f;
        } else {
            const float q = prim == 6 ? v[count - 1].q : v[i].q;
            if (!(q > 0.0f) || !(v[0].q > 0.0f) || !(v[count - 1].q > 0.0f)) return false;
            u = v[i].s / q * static_cast<float>(tw);
            t = v[i].t / q * static_cast<float>(th);
        }
        if (!std::isfinite(u) || !std::isfinite(t)) return false;
        u0 = std::min(u0, u);
        u1 = std::max(u1, u);
        v0 = std::min(v0, t);
        v1 = std::max(v1, t);
    }
    const auto axis = [](std::uint32_t mode, float lo, float hi, int size, std::uint32_t clamp, int &a, int &b) {
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::ceil(hi)) + 1;
        switch (mode) {
        case 0:
            if (a < 0 || b >= size) {
                a = 0;
                b = size - 1;
            }
            return true;
        case 1:
            a = std::clamp(a, 0, size - 1);
            b = std::clamp(b, 0, size - 1);
            return true;
        case 2: {
            const int minv = static_cast<int>(clamp & 0x3FFu), maxv = static_cast<int>(clamp >> 16);
            a = std::clamp(a, minv, std::max(minv, maxv));
            b = std::clamp(b, minv, std::max(minv, maxv));
            return true;
        }
        default: return false;
        }
    };
    int ua, ub, va, vb;
    if (!axis((setup[7] >> 24) & 3u, u0, u1, tw, setup[18], ua, ub) || !axis((setup[7] >> 26) & 3u, v0, v1, th, setup[19], va, vb))
        return false;
    rect[0] = std::max(ua, 0);
    rect[1] = std::max(va, 0);
    rect[2] = std::max(ub, 0);
    rect[3] = std::max(vb, 0);
    return true;
}

bool shares_frame(const std::uint32_t *setup, const Batch &b) {
    const auto wide = [](std::uint32_t psm) {
        return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH;
    };
    return setup[12] == b.fbp && setup[13] == b.fbw && (setup[14] == b.fpsm || (wide(setup[14]) && wide(b.fpsm)));
}

bool drawn_under(const Batch &b, const int rect[4]) {
    const auto hits = [&](int x0, int y0, int x1, int y1) { return rect[0] <= x1 && x0 <= rect[2] && rect[1] <= y1 && y0 <= rect[3]; };
    const std::size_t prims = b.prims.size() / kPrimWords;
    if (prims > 64) return hits(b.minx, b.miny, b.maxx, b.maxy);
    for (std::size_t i = 0; i < prims; ++i) {
        const auto *rec = b.prims.data() + i * kPrimWords;
        const auto lo = rec[2], hi = rec[3];
        if (hits(static_cast<int>(lo & 0xFFFFu), static_cast<int>(lo >> 16), static_cast<int>(hi & 0xFFFFu), static_cast<int>(hi >> 16)))
            return true;
    }
    return false;
}

void attributes(std::uint32_t *rec, VertexAttributes &out, int n, const Vertex &v, bool textured, bool fst, const Vertex *color) {
    const Vertex &c = color ? *color : v;
    out[0] = c.rgba;
    if (textured) {
        if (fst) {
            out[1] = v.u | (v.v << 16);
        } else {
            out[1] = f2u(v.s);
            out[2] = f2u(v.t);
            out[3] = f2u(v.q);
        }
    }
    rec[11] |= static_cast<std::uint32_t>(v.f) << (8 * n);
}

} // namespace

Mode mode() { return g_mode; }

bool init(Mode m) {
    if (m == Mode::off) return false;
#ifdef __EMSCRIPTEN__
    // clang-format off
    if (!recovery.attempted)
        recovery.enabled = EM_ASM_INT({ return (typeof Module.transferFrame === 'function' || Module.recoverSurface) && Module.gpuRecovery !== false; });
    // clang-format on
    ps2_webgpu_manage_futures();
    const WGPUInstanceFeatureName timed_wait = WGPUInstanceFeatureName_TimedWaitAny;
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT;
    id.requiredFeatureCount = 1;
    id.requiredFeatures = &timed_wait;
    g_instance = wgpuCreateInstance(&id);
#else
    WGPUInstanceExtras extras = {};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = WGPUInstanceBackend_Primary;
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT;
    id.nextInChain = &extras.chain;
    g_instance = wgpuCreateInstance(&id);
#endif
    if (!g_instance) return false;
    WGPUAdapter adapter = nullptr;
    bool adapter_done = false;
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.powerPreference = std::getenv("PS2_GPU_LOW_POWER") ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance;
    options.forceFallbackAdapter = std::getenv("PS2_GPU_FALLBACK") != nullptr;
    WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode = WGPUCallbackMode_AllowSpontaneous;
    acb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter a, WGPUStringView, void *out, void *done) {
        if (status == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(out) = a;
        *static_cast<bool *>(done) = true;
    };
    acb.userdata1 = &adapter;
    acb.userdata2 = &adapter_done;
    const WGPUFuture adapter_future = wgpuInstanceRequestAdapter(g_instance, &options, acb);
    wait_until(adapter_done, adapter_future);
    if (!adapter) {
        std::fprintf(stderr, "[gpu] no adapter\n");
        return false;
    }
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        std::fprintf(stderr, "[gpu] %.*s (%.*s)\n", static_cast<int>(info.device.length), info.device.data,
                     static_cast<int>(info.description.length), info.description.data);
        wgpuAdapterInfoFreeMembers(info);
    }
    WGPULimits supported = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter, &supported);
    WGPULimits limits = WGPU_LIMITS_INIT;
    limits.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
    limits.maxBufferSize = supported.maxBufferSize;
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    WGPUFeatureName required_features[2]{};
    std::size_t required_feature_count = 0;
#ifdef __EMSCRIPTEN__
    // Timing readbacks add asynchronous GPU work; browser play opts in for diagnostics.
    bool timestamps = false;
#else
    bool timestamps = true;
#endif
    if (const char *value = std::getenv("PS2_GPU_TIMESTAMPS")) timestamps = std::atoi(value) != 0;
    timestamps = timestamps || (kDiagnostics && std::getenv("PS2_GPU_PROFILE") != nullptr);
    g_timestamps = timestamps && wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
    if (g_timestamps) required_features[required_feature_count++] = WGPUFeatureName_TimestampQuery;
    g_dual_source = wgpuAdapterHasFeature(adapter, WGPUFeatureName_DualSourceBlending);
    if (g_dual_source) required_features[required_feature_count++] = WGPUFeatureName_DualSourceBlending;
    if (required_feature_count) {
        dd.requiredFeatureCount = required_feature_count;
        dd.requiredFeatures = required_features;
    }
    dd.uncapturedErrorCallbackInfo.callback = on_error;
#ifdef __EMSCRIPTEN__
    dd.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dd.deviceLostCallbackInfo.callback = [](WGPUDevice const *, WGPUDeviceLostReason reason, WGPUStringView, void *, void *) {
        if (reason == WGPUDeviceLostReason_CallbackCancelled) return;
        if (recovery.enabled && !recovery.attempted) {
            recovery.lost = true;
            return;
        }
        EM_ASM({ if (Module.onHalt) Module.onHalt('The graphics connection was lost. Export your memory card, then reload.'); });
    };
#endif
    bool device_done = false;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowSpontaneous;
    dcb.callback = [](WGPURequestDeviceStatus status, WGPUDevice d, WGPUStringView message, void *out, void *done) {
        if (status == WGPURequestDeviceStatus_Success)
            *static_cast<WGPUDevice *>(out) = d;
        else
            std::fprintf(stderr, "[gpu] device: %.*s\n", static_cast<int>(message.length), message.data);
        *static_cast<bool *>(done) = true;
    };
    dcb.userdata1 = &g_device;
    dcb.userdata2 = &device_done;
    const WGPUFuture device_future = wgpuAdapterRequestDevice(adapter, &dd, dcb);
    wait_until(device_done, device_future);
    g_adapter = adapter;
    if (!g_device) return false;
    g_queue = wgpuDeviceGetQueue(g_device);

#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    if (const char *spec = std::getenv("PS2_GPU_PROFILE")) {
        char path[512] = {};
        unsigned long long a = 0, z = 0;
        if (std::sscanf(spec, "%llu,%llu,%511s", &a, &z, path) == 3) {
            g_profile_out = std::fopen(path, "w");
            g_profile_from = a;
            g_profile_to = z;
        }
    }
#endif
    if (const char *scale = std::getenv("PS2_SCALE"))
        g_scale = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(scale)), 1u, 3u);
    g_scale_bias = 15u / g_scale;
    g_copy_words = (1u << 20) * g_scale * g_scale;
    g_tiles_per_row = (2048 * static_cast<int>(g_scale) + 15) / 16;
    g_tile_count.assign(static_cast<std::size_t>(g_tiles_per_row) * g_tiles_per_row, 0);
    g_tile_fill.assign(static_cast<std::size_t>(g_tiles_per_row) * g_tiles_per_row, 0);
    g_field_words = (1u << 19) * g_scale * g_scale;
#ifdef __EMSCRIPTEN__
    g_buffered_surface = EM_ASM_INT({ return Module['bufferedSurface'] ? 1 : 0; });
#endif
    g_readback_cache.reset_zero();
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale,
                         WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    g_tables = make_buffer(tables.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);
    g_clut = make_buffer(static_cast<std::uint64_t>(kClutSlots) * kClutEntries * 4,
                         WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + (g_buffered_surface ? 4ull : 2ull) * g_field_words) * 4,
                            WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    g_cache = make_buffer(static_cast<std::uint64_t>(kCacheWords) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    g_decoded = make_buffer(static_cast<std::uint64_t>(kDecodedWords) * 4, WGPUBufferUsage_Storage);
    if (const char *decode = std::getenv("PS2_DECODE")) g_decode = std::atoi(decode) != 0;
    // Recovery rewinds entire cache ranges, including previously unused words.
    // Other paths only read initialized entries and their guards.
    if (!g_cache_copy) {
        g_cache_copy = std::make_unique_for_overwrite<std::uint32_t[]>(kCacheWords);
#ifdef __EMSCRIPTEN__
        if (recovery.enabled) std::fill_n(g_cache_copy.get(), kCacheWords, 0);
#endif
    }
    if (g_timestamps) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = 2;
        g_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_query_resolve = make_buffer(16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_query_read = make_buffer(16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }

    WGPUBindGroupLayoutEntry le[8] = {};
    const WGPUBufferBindingType types[8] = {WGPUBufferBindingType_Storage,         WGPUBufferBindingType_ReadOnlyStorage,
                                            WGPUBufferBindingType_Uniform,         WGPUBufferBindingType_ReadOnlyStorage,
                                            WGPUBufferBindingType_Storage,         WGPUBufferBindingType_Storage,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage};
    for (int i = 0; i < 8; ++i) {
        le[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le[i].binding = static_cast<std::uint32_t>(i);
        le[i].visibility = WGPUShaderStage_Compute;
        le[i].buffer.type = types[i];
        le[i].buffer.hasDynamicOffset = i == 2;
        le[i].buffer.minBindingSize = i == 2 ? kParamStride : 0;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 8;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    g_ro_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    pld.bindGroupLayouts = &g_ro_layout;
    g_ro_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    auto slice_between = [](const std::string &src, const char *a, const char *b, std::string &out) -> bool {
        const std::size_t i = src.find(a);
        if (i == std::string::npos) return false;
        const std::size_t j = src.find(b, i);
        if (j == std::string::npos) return false;
        out.append(src, i, j - i);
        return true;
    };
    auto erase_between = [](std::string &src, const char *a, const char *b) -> bool {
        const std::size_t i = src.find(a);
        if (i == std::string::npos) return false;
        const std::size_t j = src.find(b, i);
        if (j == std::string::npos) return false;
        src.erase(i, j - i);
        return true;
    };
    const std::string full_shader(kGsShader);
    constexpr const char *kCopyReadStart = "@compute @workgroup_size(64)\nfn copy_read(";
    constexpr const char *kCopyWriteStart = "@compute @workgroup_size(64)\nfn copy_write(";
    constexpr const char *kLoadClutStart = "@compute @workgroup_size(256)\nfn load_clut(";
    constexpr const char *kDecodeStart = "@compute @workgroup_size(64)\nfn decode(";
    constexpr const char *kRasterStart = "@compute @workgroup_size(16, 16)\nfn raster(";

    std::string rw_code = full_shader;
    if (!erase_between(rw_code, kCopyReadStart, kCopyWriteStart) || !erase_between(rw_code, kLoadClutStart, "struct Setup {") ||
        !erase_between(rw_code, kDecodeStart, kRasterStart))
        return false;

    std::string ro_code;
    const std::size_t store_pos = full_shader.find("fn store(");
    if (store_pos == std::string::npos) return false;
    ro_code.append(full_shader, 0, store_pos);
    if (!slice_between(full_shader, kCopyReadStart, kCopyWriteStart, ro_code) ||
        !slice_between(full_shader, kLoadClutStart, "struct Setup {", ro_code) ||
        !slice_between(full_shader, "struct Setup {", "fn load_setup(", ro_code) ||
        !slice_between(full_shader, "fn has(", "fn mode(", ro_code) ||
        !slice_between(full_shader, "fn expand16(", "fn wrap_coord(", ro_code) ||
        !slice_between(full_shader, "fn convert(", "fn sample(", ro_code) ||
        !slice_between(full_shader, kDecodeStart, kRasterStart, ro_code))
        return false;
    constexpr const char *kAtomicVramDecl = "var<storage, read_write> vram: array<atomic<u32>>;";
    const std::size_t decl_pos = ro_code.find(kAtomicVramDecl);
    if (decl_pos == std::string::npos) return false;
    ro_code.replace(decl_pos, std::strlen(kAtomicVramDecl), "var<storage, read> vram: array<u32>;");
    constexpr const char *kAtomicLoadPrefix = "atomicLoad(&vram[";
    const std::size_t prefix_len = std::strlen(kAtomicLoadPrefix);
    std::size_t load_pos = 0;
    while ((load_pos = ro_code.find(kAtomicLoadPrefix, load_pos)) != std::string::npos) {
        const std::size_t close_pos = ro_code.find("])", load_pos + prefix_len);
        if (close_pos == std::string::npos) return false;
        ro_code.replace(close_pos, 2, "]");
        ro_code.replace(load_pos, prefix_len, "vram[");
        load_pos += 5;
    }

    WGPUShaderSourceWGSL rw_source = WGPU_SHADER_SOURCE_WGSL_INIT;
    rw_source.code = view(rw_code.c_str());
    WGPUShaderModuleDescriptor rw_md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    rw_md.nextInChain = &rw_source.chain;
    WGPUShaderModule rw_module = wgpuDeviceCreateShaderModule(g_device, &rw_md);

    WGPUShaderSourceWGSL ro_source = WGPU_SHADER_SOURCE_WGSL_INIT;
    ro_source.code = view(ro_code.c_str());
    WGPUShaderModuleDescriptor ro_md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    ro_md.nextInChain = &ro_source.chain;
    WGPUShaderModule ro_module = wgpuDeviceCreateShaderModule(g_device, &ro_md);

    for (int i = 0; i < kComputePipelines; ++i) {
        const bool is_ro = ((kRoPipelineMask >> i) & 1u) != 0;
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = is_ro ? g_ro_pipeline_layout : g_pipeline_layout;
        cd.compute.module = is_ro ? ro_module : rw_module;
        cd.compute.entryPoint = view(kEntryPoints[i]);
        WGPUConstantEntry constants[] = {WGPU_CONSTANT_ENTRY_INIT, WGPU_CONSTANT_ENTRY_INIT};
        constants[0].key = view("SCALE");
        constants[0].value = static_cast<double>(g_scale);
        constants[1].key = view("DECODED_ONLY");
        constants[1].value = 1;
        cd.compute.constantCount = i == kDecodedRaster ? 2 : 1;
        cd.compute.constants = constants;
        g_pipelines[i] = wgpuDeviceCreateComputePipeline(g_device, &cd);
        if (!g_pipelines[i]) return false;
    }
    wgpuShaderModuleRelease(rw_module);
    wgpuShaderModuleRelease(ro_module);
    init_hw();
    ensure_capacity();
    g_mode = m;
#ifdef __EMSCRIPTEN__
    g_staged_uploads = EM_ASM_INT({ return Module.stagedUploads ? 1 : 0; });
#endif
    return true;
}

void draw(const State &st, const Vertex *v, int count) {
    if (g_image.active && !g_image.pending.empty()) flush_image();
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    const std::uint64_t setup_attr = attr & 0x378u;
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != setup_attr || cache.clut != g_clut_slot) {
        // Every rewrite gets a new identity, including state and CLUT changes.
        ++cache.version;
        cache.generation = g_setup_generation;
        cache.attr = setup_attr;
        cache.clut = g_clut_slot;
        const std::uint32_t *w = cache.setup;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.hw_eligible = hw_setup_eligible(w);
        cache.key = static_cast<std::uint64_t>(w[1]) | (static_cast<std::uint64_t>(w[2]) << 14) | (static_cast<std::uint64_t>(w[3]) << 20) |
                    (static_cast<std::uint64_t>(w[5]) << 26) | (static_cast<std::uint64_t>(w[6]) << 40);
        if (cache.flags & 2u) {
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const int tex_w = std::max(1 << tw, static_cast<int>(w[18] >> 16) + 1),
                      tex_h = std::max(1 << th, static_cast<int>(w[19] >> 16) + 1);
            cache.tex = region(w[12], w[13], w[14], tex_w - 1, tex_h - 1);
        }
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    const bool fst = flags & 16u, iip = flags & 1u, textured = flags & 2u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    std::uint32_t rec[kPrimWords];
    VertexAttributes vertex_attributes[3];
    unsigned attribute_count;
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3:
    case 4:
    case 5: {
        if (count < 3) return;
        const std::int64_t dx1 = static_cast<int>(v[1].x) - static_cast<int>(v[0].x);
        const std::int64_t dy1 = static_cast<int>(v[1].y) - static_cast<int>(v[0].y);
        const std::int64_t dx2 = static_cast<int>(v[2].x) - static_cast<int>(v[0].x);
        const std::int64_t dy2 = static_cast<int>(v[2].y) - static_cast<int>(v[0].y);
        const std::int64_t area256 = dx1 * dy2 - dx2 * dy1;
        if (!area256) return;
        // GS positions and offsets are unsigned 12.4 fixed point. For a
        // signed difference d, floor(ceil(d * scale / 16) / scale) equals
        // (d + floor(15 / scale)) >> 4. The upper bound is exclusive.
        const int bias = static_cast<int>(g_scale_bias);
        const auto low = [bias](unsigned a, unsigned b, unsigned c, int offset) {
            return (static_cast<int>(std::min({a, b, c})) - offset + bias) >> 4;
        };
        const auto high = [](unsigned a, unsigned b, unsigned c, int offset) {
            return (static_cast<int>(std::max({a, b, c})) - offset - 1) >> 4;
        };
        minx = std::max(scax0, low(v[0].x, v[1].x, v[2].x, ofx));
        maxx = std::min(scax1, high(v[0].x, v[1].x, v[2].x, ofx));
        miny = std::max(scay0, low(v[0].y, v[1].y, v[2].y, ofy));
        maxy = std::min(scay1, high(v[0].y, v[1].y, v[2].y, ofy));
        if (minx > maxx || miny > maxy) return;
        // Skip empty microtriangles before packing attributes or building tile lists.
        // Multisampling and hardware rasterization have their own coverage rules.
        if (g_scale == 1 && !(g_hw.enabled && cache.hw_eligible) && (maxx - minx + 1) * (maxy - miny + 1) <= 16 &&
            !covers_sample(v, area256 < 0, ofx + 16 * minx, ofy + 16 * miny, maxx - minx + 1, maxy - miny + 1))
            return;
        // Store the original unsigned 12.4 components and their origin.
        // Subtract after unpacking so negative positions need no truncation.
        for (int i = 0; i < 3; ++i) rec[4 + i] = v[i].x | (v[i].y << 16);
        rec[7] = static_cast<unsigned>(ofx) | (static_cast<unsigned>(ofy) << 16);
        rec[10] = f2u(256.0f / static_cast<float>(area256));
        // Translation and positive scaling preserve the edge order. Pack
        // the 12.4 coordinates by increasing Y, breaking ties by decreasing X.
        // A nonzero area excludes ties between complete vertex positions.
        const auto edge_key = [](const Vertex &p) { return (p.y << 16) | (p.x ^ 0xffffu); };
        const auto a = edge_key(v[0]), b = edge_key(v[1]), c = edge_key(v[2]);
        const unsigned edges = (b > c ? 1u : 0u) | (c > a ? 2u : 0u) | (a > b ? 4u : 0u);
        rec[11] = (area256 > 0 ? edges : edges ^ 7u) << 26;
        attribute_count = 3;
        for (int i = 0; i < 3; ++i) attributes(rec, vertex_attributes[i], i, v[i], textured, fst, iip ? nullptr : &v[2]);
        rec[1] = v[0].z;
        rec[8] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        rec[9] = f2u(static_cast<float>(static_cast<std::int64_t>(v[2].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 6: {
        minx = std::max(scax0, (static_cast<int>(std::min(v[0].x, v[1].x)) - ofx + 15) >> 4);
        maxx = std::min(scax1, (static_cast<int>(std::max(v[0].x, v[1].x)) - ofx - 1) >> 4);
        miny = std::max(scay0, (static_cast<int>(std::min(v[0].y, v[1].y)) - ofy + 15) >> 4);
        maxy = std::min(scay1, (static_cast<int>(std::max(v[0].y, v[1].y)) - ofy - 1) >> 4);
        if (minx > maxx || miny > maxy) return;
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        rec[8] = rec[9] = rec[10] = 0;
        rec[11] = 1u << 24;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1 - x0);
        rec[7] = f2u(y1 - y0);
        attribute_count = 2;
        attributes(rec, vertex_attributes[0], 0, v[0], textured, fst, nullptr);
        attributes(rec, vertex_attributes[1], 1, v[1], textured, fst, nullptr);
        rec[1] = v[1].z;
        break;
    }
    case 1:
    case 2: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
        minx = std::max(scax0, static_cast<int>(std::floor(std::min(x0, x1))) - 1);
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) + 1);
        miny = std::max(scay0, static_cast<int>(std::floor(std::min(y0, y1))) - 1);
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) + 1);
        rec[10] = 0;
        rec[11] = 2u << 24;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1);
        rec[7] = f2u(y1);
        rec[9] = static_cast<std::uint32_t>(steps);
        attribute_count = 2;
        attributes(rec, vertex_attributes[0], 0, v[0], textured, fst, iip ? nullptr : &v[1]);
        attributes(rec, vertex_attributes[1], 1, v[1], textured, fst, nullptr);
        rec[1] = v[0].z;
        rec[8] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 0: {
        const int x = static_cast<int>(sx(v[0])), y = static_cast<int>(sy(v[0]));
        minx = maxx = x;
        miny = maxy = y;
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return;
        rec[6] = rec[7] = rec[8] = rec[9] = rec[10] = 0;
        rec[11] = 3u << 24;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attribute_count = 1;
        attributes(rec, vertex_attributes[0], 0, v[0], textured, fst, nullptr);
        rec[1] = v[0].z;
        break;
    }
    default: return;
    }
    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) return;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    const unsigned attribute_width = textured ? (fst ? 2 : 4) : 1;
    const bool hw_ok = g_hw.enabled && cache.hw_eligible && primitive_kind(rec) == 0;
    if (g_hw.enabled && !b.prims.empty()) {
        if (hw_ok && !b.hw_eligible)
            emit_all();
        else if (!hw_ok && b.hw_eligible && b.prims.size() >= kPrimWords * 16)
            emit_all();
    }
    if ((b.key != ~0ull && b.key != key) || b.attributes.used + attribute_width * attribute_count > AttributeTable::capacity ||
        (b.independent_rows && (maxx >= static_cast<int>(b.fbw * 64u) || maxy >= b.independent_rows)))
        emit_all();
    const Range &tex = cache.tex;
    if (flags & 2u) {
        if (b.prepared_setups && tex.hi > kMemorySize) emit_all();
        if (!b.prims.empty()) {
            batch_ranges();
            const auto written = [&](const Range &t) {
                return t.overlaps(b.fb_range.lo, b.fb_range.hi) || (b.zwrite && t.overlaps(b.z_range.lo, b.z_range.hi));
            };
            int rect[4];
            const auto reads_written = [&] {
                if (!written(tex)) return false;
                if (prim != 6 || !fst || b.fb_range.hi > kMemorySize || (b.zwrite && b.z_range.hi > kMemorySize)) return true;
                Range copy;
                return !copy_read_range(rec, setup, vertex_attributes[0][1], vertex_attributes[1][1], copy) || written(copy);
            };
            if (reads_written()) {
                if (b.prepared_setups || !texel_rect(setup, v, count, prim, fst, rect)) {
                    emit_all();
                } else {
                    const Range used = region(setup[12], setup[13], setup[14], rect[2], rect[3]);
                    const bool small = rect[2] - rect[0] < 64 && rect[3] - rect[1] < 64;
                    const bool cached = b.texflushes == g_texflushes && small && shares_frame(setup, b);
                    const bool frame =
                        !cached && (shares_frame(setup, b) ? drawn_under(b, rect) : used.overlaps(b.fb_range.lo, b.fb_range.hi));
                    if (frame || (b.zwrite && used.overlaps(b.z_range.lo, b.z_range.hi))) emit_all();
                }
            }
        }
    }
    if (b.prims.empty()) {
        b.texflushes = g_texflushes;
        b.key = key;
        b.fbp = setup[1];
        b.fbw = setup[2];
        b.fpsm = setup[3];
        b.zbp = setup[5];
        b.zpsm = setup[6];
        b.zte = false;
        b.zwrite = false;
        b.hw_eligible = hw_ok;
        b.rx0 = -2;
    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    b.hw_eligible &= hw_ok;
    const std::uint32_t setups = b.setup_count;
    // Identical texture registers can refer to a new upload at the same address.
    const bool have_setup = setups > b.prepared_setups;
    const bool same_setup = have_setup && b.setup_version == cache.version;
    std::uint32_t setup_index;
    if (same_setup ||
        (have_setup && std::memcmp(b.setups.data() + static_cast<std::size_t>(setups - 1) * kSetupWords, setup, kSetupWords * 4) == 0)) {
        setup_index = setups - 1;
    } else {
        setup_index = setups;
        if (setups && b.hw_eligible) b.setup_starts.push_back(static_cast<std::uint32_t>(b.prims.size() / kPrimWords));
        b.setups.insert(b.setups.end(), setup, setup + kSetupWords);
        ++b.setup_count;
    }
    b.setup_version = cache.version;
    if ((flags & 2u) && !same_setup) {
        if (g_batch_reads.empty() || g_batch_reads.back().lo != tex.lo || g_batch_reads.back().hi != tex.hi) {
            bool known = false;
            for (const Range &t : g_batch_reads)
                if (t.lo <= tex.lo && tex.hi <= t.hi) {
                    known = true;
                    break;
                }
            if (!known) g_batch_reads.push_back(tex);
        }
    }
    const auto indices = attribute_width == 1   ? b.attributes.append<1>(vertex_attributes, attribute_count)
                         : attribute_width == 2 ? b.attributes.append<2>(vertex_attributes, attribute_count)
                                                : b.attributes.append<4>(vertex_attributes, attribute_count);
    rec[0] = setup_index | (indices[2] << 16);
    rec[12] = indices[0] | (indices[1] << 16);
    b.prims.append(rec);
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) emit_all();
}

void image_begin(const State &s) {
    flush_image();
    Image &im = g_image;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    im = Image{};
    im.dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    im.dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    im.dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    im.dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    im.dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    im.rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    im.total = im.rrw * (static_cast<std::uint32_t>(reg >> 32) & 0xFFFu);
    im.bpp = bits_per_pixel(im.dpsm);
    im.id = ++g_image_ids ? g_image_ids : ++g_image_ids;
    im.active = im.total != 0;
}

void image_data(const std::uint8_t *data, std::size_t bytes) {
    Image &im = g_image;
    if (!im.active) return;
    if (im.pending.empty() && !im.lead_bits) {
        const std::uint64_t used = queue_upload(data, bytes, 0);
        const std::size_t whole = static_cast<std::size_t>(used / 8);
        if (im.done < im.total && whole < bytes) im.pending.assign(data + whole, data + bytes);
        im.lead_bits = static_cast<std::uint32_t>(used % 8);
        finish_image_if_done();
        return;
    }
    im.pending.insert(im.pending.end(), data, data + bytes);
}

void local_copy(const State &s) {
    flush_all();
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h) return;
    const Range src_pages =
        pages(static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu,
              static_cast<std::uint32_t>(buf >> 24) & 0x3Fu, static_cast<int>(pos) & 0x7FF, static_cast<int>(pos >> 16) & 0x7FF,
              (static_cast<int>(pos) & 0x7FF) + static_cast<int>(w) - 1, (static_cast<int>(pos >> 16) & 0x7FF) + static_cast<int>(h) - 1);
    const auto dst_span = page_span(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu,
                                    static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, static_cast<int>(pos >> 32) & 0x7FF,
                                    static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                                    (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1);
    const Range dst_pages = dst_span.hazards();
    sync_hw_range(src_pages);
    sync_hw_range(dst_pages);
    invalidate_hw_range(dst_pages);
    mark_rendered(dst_pages);
    invalidate_decoded_range(dst_pages);
    g_last_clut.valid = false;
#ifdef __EMSCRIPTEN__
    if (recovery.enabled) recovery.dirty.add(dst_span.first, dst_span.end);
#endif
    const std::uint32_t read = push_params({static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu,
                                            static_cast<std::uint32_t>(buf >> 24) & 0x3Fu, static_cast<std::uint32_t>(pos) & 0x7FFu,
                                            static_cast<std::uint32_t>(pos >> 16) & 0x7FFu, w, h});
    const std::uint32_t write =
        push_params({static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu,
                     static_cast<std::uint32_t>(buf >> 56) & 0x3Fu, static_cast<std::uint32_t>(pos >> 32) & 0x7FFu,
                     static_cast<std::uint32_t>(pos >> 48) & 0x7FFu, w, h, static_cast<std::uint32_t>(pos >> 59) & 3u});
    dispatch_linear(kCopyRead, w * h * g_scale * g_scale, read);
    dispatch_linear(kCopyWrite, w * h * g_scale * g_scale, write);
}

void load_clut(std::uint64_t tex0, std::uint64_t texclut) {
    flush_image();
    if (g_clut_loads + 2 >= kClutSlots) {
        emit_all();
        submit();
    }
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm =
        (static_cast<std::uint32_t>(tex0 >> 51) & 0xFu) == 0 ? PSMCT32 : static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t next = (g_clut_slot + 1) % kClutSlots;
    const std::uint32_t tc = static_cast<std::uint32_t>(texclut);
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu, csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t cbw = tc & 0x3Fu, cou = (tc >> 6) & 0x3Fu, cov = (tc >> 12) & 0x3FFu;
    PreOp op;
    op.clut = true;
    const std::uint32_t rec[10] = {
        g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u,
        cbw,         cou,  cov};
    op.range = csm ? region(cbp, cbw, cpsm, static_cast<int>(cou * 16 + 255), static_cast<int>(cov)) : region(cbp, 1, cpsm, 15, 15);
    if (g_last_clut.valid && std::memcmp(g_last_clut.params, rec + 2, sizeof g_last_clut.params) == 0 && !touches_target(op.range)) return;
    std::memcpy(op.rec, rec, sizeof rec);
    queue_pre(op);
    g_last_clut.valid = true;
    std::memcpy(g_last_clut.params, rec + 2, sizeof g_last_clut.params);
    g_last_clut.range = op.range;
    bool removed_decoded = false;
    for (std::size_t i = 0; i < g_decoded_cache.size();) {
        if (g_decoded_cache[i].key[8] == next) {
            g_decoded_cache[i] = g_decoded_cache.back();
            g_decoded_cache.pop_back();
            removed_decoded = true;
        } else {
            ++i;
        }
    }
    if (removed_decoded) g_decoded_index.rebuild(g_decoded_cache);
    g_clut_slot = next;
    ++g_clut_loads;
}

void texflush() { ++g_texflushes; }

void flush() {
    if (g_mode == Mode::off) return;
    flush_all();
    submit();
}

bool flush_pending() {
    // Submit at a packet boundary, then let the browser flush its WebGPU IPC
    // while the next packet is prepared. No arena offsets survive flush_all.
    static const std::size_t limit = [] {
        const char *value = std::getenv("PS2_GPU_SUBMIT_COMMANDS");
        return value ? static_cast<std::size_t>(std::clamp(std::atoi(value), 1, 4096)) : 128u;
    }();
    if (g_commands.size() < limit) return false;
    flush_all();
    submit();
    return true;
}

void wait_idle() {
    flush_all();
    submit();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    const WGPUFuture future = wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done, future);
}

void download(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t prefetch_base) {
    flush_all();
    sync_hw_to_vram(true, true);
    if (g_readback_cache.copy(offset, bytes, memory + offset)) return;
    // Amortize small depth-rectangle reads over a coherent surface window.
    // Cache invalidation still follows every GPU write, including uploads.
    const std::uint32_t first = prefetch_base < kMemorySize ? std::min(offset, prefetch_base) & ~8191u : 0;
    const std::uint32_t last =
        prefetch_base < kMemorySize ? std::min(kMemorySize, std::max(offset + bytes, first + (1u << 20))) : kMemorySize;
    const std::uint32_t count = last - first;
    if (g_scale != 1) dispatch_linear(kResolve, count / 4, push_params({first / 4}));
    WGPUBuffer src = g_scale == 1 ? g_vram : g_scratch;
    ensure_readback_buffer(count);
    submit(nullptr, g_readback, count, src, first);
    if (read_back(src, count, memory + first, first, true)) g_readback_cache.store(first, count, memory + first);
}

void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut) {
    flush_all();
    sync_hw_to_vram(true, true);
    submit();
    scale = g_scale;
    vram.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    clut.resize(kClutEntries);
    read_back(g_clut, kClutEntries * 4, clut.data(), static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4);
}

void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut) {
    wait_idle();
    g_hw.target.fb_valid = g_hw.target.z_valid = g_hw.target.fb_dirty = g_hw.target.z_dirty = false;
#ifdef __EMSCRIPTEN__
    if (recovery.enabled) recovery.dirty.bits = ~0ull;
#endif
    g_readback_cache.clear();
    g_decoded_used = 0;
    g_decoded_cache.clear();
    g_decoded_index.clear();
    reset_hw_atlas();
    g_last_clut.valid = false;
    const std::size_t words = kMemorySize / 4;
    const std::uint32_t from = scale * scale, to = g_scale * g_scale;
    std::fill(std::begin(g_rendered), std::end(g_rendered), from == to && to > 1);
    if (from == 1 && vram.size() == words) g_readback_cache.store(0, kMemorySize, vram.data());
    if (from == to && vram.size() == words * to) {
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);
    } else {
        std::vector<std::uint32_t> layers(words * to);
        for (std::size_t w = 0; w < words; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
    }
    if (clut.size() >= kClutEntries)
        wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
    wait_idle();
}

void stats() {
#if !defined(__EMSCRIPTEN__) || defined(PS2_DEVELOPER_TOOLS)
    if (g_mode == Mode::off) return;
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i)
        std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
#endif
}

void configure_surface() {
    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    config.alphaMode = WGPUCompositeAlphaMode_Auto;
    wgpuSurfaceConfigure(g_surface, &config);
}

bool attach_surface(const SurfaceTarget &target) {
    if (g_mode != Mode::primary || !g_device) return false;
    WGPUSurfaceDescriptor sd = WGPU_SURFACE_DESCRIPTOR_INIT;
#ifdef __EMSCRIPTEN__
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = view(target.selector ? target.selector : "#canvas");
    sd.nextInChain = &canvas.chain;
#else
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
    if (target.kind == SurfaceTarget::X11) {
        xlib.display = target.display;
        xlib.window = target.window;
        sd.nextInChain = &xlib.chain;
    } else if (target.kind == SurfaceTarget::Wayland) {
        wayland.display = target.display;
        wayland.surface = target.surface;
        sd.nextInChain = &wayland.chain;
    } else {
        return false;
    }
#endif
    g_surface = wgpuInstanceCreateSurface(g_instance, &sd);
    if (!g_surface) return false;
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(g_surface, g_adapter, &caps) != WGPUStatus_Success || !caps.formatCount) {
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_format = caps.formats[0];
    for (std::size_t i = 0; i < caps.formatCount; ++i)
        if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
            g_surface_format = caps.formats[i];
            break;
        }
    g_present_mode = WGPUPresentMode_Fifo;
    for (const WGPUPresentMode wanted : {WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox})
        for (std::size_t i = 0; i < caps.presentModeCount; ++i)
            if (caps.presentModes[i] == wanted) g_present_mode = wanted;
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    g_surface_width = target.width;
    g_surface_height = target.height;
    configure_surface();

    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kBlitShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_blit = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_blit_params = make_buffer(32, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    be[0].binding = 0;
    be[0].buffer = g_scratch;
    be[0].size = WGPU_WHOLE_SIZE;
    be[1].binding = 1;
    be[1].buffer = g_blit_params;
    be[1].size = 32;
    WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = layout;
    bd.entryCount = 2;
    bd.entries = be;
    g_blit_group = wgpuDeviceCreateBindGroup(g_device, &bd);
    wgpuBindGroupLayoutRelease(layout);

    {
        WGPUBindGroupLayoutEntry tle[4] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                                           WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        tle[0].binding = 1;
        tle[0].visibility = WGPUShaderStage_Fragment;
        tle[0].buffer.type = WGPUBufferBindingType_Uniform;
        tle[1].binding = 2;
        tle[1].visibility = WGPUShaderStage_Fragment;
        tle[1].texture.sampleType = WGPUTextureSampleType_Float;
        tle[1].texture.viewDimension = WGPUTextureViewDimension_2D;
        tle[2].binding = 3;
        tle[2].visibility = WGPUShaderStage_Fragment;
        tle[2].texture.sampleType = WGPUTextureSampleType_Float;
        tle[2].texture.viewDimension = WGPUTextureViewDimension_2D;
        tle[3].binding = 4;
        tle[3].visibility = WGPUShaderStage_Fragment;
        tle[3].sampler.type = WGPUSamplerBindingType_Filtering;
        WGPUBindGroupLayoutDescriptor tld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        tld.entryCount = 4;
        tld.entries = tle;
        g_blit_tex_layout = wgpuDeviceCreateBindGroupLayout(g_device, &tld);
        WGPUPipelineLayoutDescriptor tpld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        tpld.bindGroupLayoutCount = 1;
        tpld.bindGroupLayouts = &g_blit_tex_layout;
        WGPUPipelineLayout tex_pl = wgpuDeviceCreatePipelineLayout(g_device, &tpld);
        fragment.entryPoint = view("fs_tex");
        rd.layout = tex_pl;
        g_blit_tex_pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
        wgpuPipelineLayoutRelease(tex_pl);
        WGPUSamplerDescriptor sd = WGPU_SAMPLER_DESCRIPTOR_INIT;
        sd.addressModeU = WGPUAddressMode_ClampToEdge;
        sd.addressModeV = WGPUAddressMode_ClampToEdge;
        sd.magFilter = WGPUFilterMode_Linear;
        sd.minFilter = WGPUFilterMode_Linear;
        g_blit_sampler = wgpuDeviceCreateSampler(g_device, &sd);
    }
    wgpuShaderModuleRelease(module);
    return g_blit != nullptr;
}

void release_blit_tex() {
    for (int i = 0; i < 2; ++i) {
        if (g_blit_tex_group[i]) wgpuBindGroupRelease(g_blit_tex_group[i]);
        if (g_blit_tex_view[i]) wgpuTextureViewRelease(g_blit_tex_view[i]);
        if (g_blit_tex[i]) {
            wgpuTextureDestroy(g_blit_tex[i]);
            wgpuTextureRelease(g_blit_tex[i]);
        }
        g_blit_tex_group[i] = nullptr;
        g_blit_tex_view[i] = nullptr;
        g_blit_tex[i] = nullptr;
    }
    g_blit_tex_w = g_blit_tex_h = 0;
    g_blit_tex_last_offset = ~0u;
    g_blit_tex_last_slot = 0;
}

bool ensure_blit_tex(std::uint32_t w, std::uint32_t h) {
    if (!g_blit_tex_pipeline || !g_blit_tex_layout || !g_blit_sampler || !w || !h || (w % 64) != 0) return false;
    if (g_blit_tex_w == w && g_blit_tex_h == h && g_blit_tex_group[0] && g_blit_tex_group[1]) return true;
    release_blit_tex();
    for (int i = 0; i < 2; ++i) {
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {w, h, 1};
        td.format = WGPUTextureFormat_RGBA8Unorm;
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        g_blit_tex[i] = wgpuDeviceCreateTexture(g_device, &td);
        if (!g_blit_tex[i]) {
            release_blit_tex();
            return false;
        }
        g_blit_tex_view[i] = wgpuTextureCreateView(g_blit_tex[i], nullptr);
    }
    for (int i = 0; i < 2; ++i) {
        WGPUBindGroupEntry tbe[4] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
                                     WGPU_BIND_GROUP_ENTRY_INIT};
        tbe[0].binding = 1;
        tbe[0].buffer = g_blit_params;
        tbe[0].size = 32;
        tbe[1].binding = 2;
        tbe[1].textureView = g_blit_tex_view[i];
        tbe[2].binding = 3;
        tbe[2].textureView = g_blit_tex_view[1 - i];
        tbe[3].binding = 4;
        tbe[3].sampler = g_blit_sampler;
        WGPUBindGroupDescriptor tbd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        tbd.layout = g_blit_tex_layout;
        tbd.entryCount = 4;
        tbd.entries = tbe;
        g_blit_tex_group[i] = wgpuDeviceCreateBindGroup(g_device, &tbd);
    }
    g_blit_tex_w = w;
    g_blit_tex_h = h;
    return true;
}

void resize_surface(std::uint32_t width, std::uint32_t height) {
    if (!g_surface || (width == g_surface_width && height == g_surface_height)) return;
    g_surface_width = width;
    g_surface_height = height;
    configure_surface();
}

bool has_surface() { return g_surface != nullptr; }

bool present(const DisplaySource &src) {
    if (!g_surface) return false;
#ifdef __EMSCRIPTEN__
    if (g_buffered_surface && !check_device()) return false;
#endif
    flush_all();
    const std::uint32_t current = field_base(g_field), previous = field_base(g_field - 1);
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    const bool blend = src.halved && g_have_previous && g_last_width == src.width && g_last_height == src.height && !weave_off;
    queue_display(src, src.halved ? 1u : 0u, current);
    ++g_field;
    g_have_previous = true;
    g_last_width = src.width;
    g_last_height = src.height;
#ifdef __EMSCRIPTEN__
    if (g_buffered_surface) {
        submit(nullptr, nullptr, 0, nullptr, 0, true);
        ps2_webgpu_queue_frame(reinterpret_cast<std::uintptr_t>(g_device), reinterpret_cast<std::uintptr_t>(g_queue),
                               reinterpret_cast<std::uintptr_t>(g_blit), reinterpret_cast<std::uintptr_t>(g_blit_tex_pipeline),
                               reinterpret_cast<std::uintptr_t>(g_blit_sampler), reinterpret_cast<std::uintptr_t>(g_scratch),
                               src.width * g_scale, src.height * g_scale, current, previous, blend ? 1 : 0, g_options.widescreen ? 1 : 0);
        return true;
    }
#endif
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    const float aspect = g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const float vw = std::min(sw, sh * aspect), vh = vw / aspect;
    const std::uint32_t blit[8] = {src.width * g_scale,
                                   src.height * g_scale,
                                   current,
                                   previous,
                                   blend ? 1u : 0u,
                                   static_cast<std::uint32_t>(vw),
                                   static_cast<std::uint32_t>(vh),
                                   0};
    wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, blit, sizeof blit);
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(g_surface, &st);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
        st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        submit();
        configure_surface();
        return true;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    BlitTexCopy tex_copy{};
    const bool use_tex_blit = ensure_blit_tex(src.width * g_scale, src.height * g_scale);
    if (use_tex_blit) {
        const std::uint32_t slot = g_blit_tex_last_offset == previous ? 1u - g_blit_tex_last_slot : 0u;
        const bool copy_prev = blend && g_blit_tex_last_offset != previous;
        tex_copy = {src.width * g_scale, src.height * g_scale, current * 4u, slot, previous * 4u, copy_prev};
        g_blit_tex_last_offset = current;
        g_blit_tex_last_slot = slot;
    }
    submit(target, nullptr, 0, nullptr, 0, false, use_tex_blit ? &tex_copy : nullptr);
#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(g_surface);
#endif
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
    return true;
}

double busy_ms() {
    if (!g_measured) return 0.0;
    return static_cast<double>(g_measured_ns) / static_cast<double>(g_measured) * static_cast<double>(g_total_passes) / 1e6;
}

struct Copy {
    WGPUBuffer buffer = nullptr;
    WGPUFuture future{};
    std::uint64_t size = 0, order = 0;
    std::uint32_t width = 0, height = 0, rows = 0;
    bool busy = false, ready = false, complete = false, halved = false;
};
Copy g_copies[3];
std::uint64_t g_copy_order = 0;

#ifdef __EMSCRIPTEN__
namespace {
bool restore_device() {
    auto &r = recovery;
    if (!r.lost) return true;
    if (r.attempted) return false;
    r.attempted = true;
    r.enabled = false;
    const auto fail = [] {
        EM_ASM({ if (Module.onHalt) Module.onHalt('Could not restore graphics. Export your memory card, then reload.'); });
        return false;
    };
    if (!r.valid || r.overflow || (g_surface && !g_buffered_surface) || g_timestamps) return fail();
    // The replay restores completed commands. The unsubmitted batch can
    // still reference earlier decoded pixels or commands waiting to fill
    // them. Reserve their offsets until its raster has been recorded.
    const auto pending_decoded = g_batch.prepared_setups ? g_decoded_used : 0u;
    const bool restore_surface = g_surface != nullptr;
    if (restore_surface) {
        // A scheduled animation callback must never submit old field bindings
        // to the replacement canvas. The next frame starts a fresh RAF loop.
        EM_ASM({
            // The canvas can be attached before the first field creates its queue.
            if (Module.surfaceFrames) Module.surfaceFrames.length = 0;
            if (Module.surfaceTextures) {
                for (const t of Module.surfaceTextures) t.destroy();
                Module.surfaceTextures = undefined;
            }
            Module.surfaceFrames = Module.surfaceClock = Module.surfaceFree = undefined;
            Module.presentIfDue = undefined;
            // The retired RAF cannot acknowledge an outstanding refresh.
            const ack = Module.surfaceAck;
            const wake = Module.surfaceYield;
            Module.surfaceAck = undefined;
            Module.surfaceYield = undefined;
            if (ack) ack();
            if (wake) wake();
        });
        wgpuBindGroupRelease(g_blit_group);
        wgpuRenderPipelineRelease(g_blit);
        release_blit_tex();
        if (g_blit_tex_pipeline) {
            wgpuRenderPipelineRelease(g_blit_tex_pipeline);
            g_blit_tex_pipeline = nullptr;
        }
        if (g_blit_sampler) {
            wgpuSamplerRelease(g_blit_sampler);
            g_blit_sampler = nullptr;
        }
        if (g_blit_tex_layout) {
            wgpuBindGroupLayoutRelease(g_blit_tex_layout);
            g_blit_tex_layout = nullptr;
        }
        retire_buffer(g_blit_params);
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        g_have_previous = false;
    }
    // Settle old callbacks before reusing their slots on the new device.
    for (auto &c : g_copies) {
        if (c.busy && !c.complete) wait_until(c.complete, c.future);
        retire_buffer(c.buffer);
        c = {};
    }
    if (r.pending && !r.complete) wait_until(r.complete, r.future);
    map_failed = false;
    retire_buffer(r.staging);
    EM_ASM({ Module.uploadBuffers?.dispose(); Module.uploadBuffers = undefined; });
    struct SavedHwTarget {
        bool active = false, fb_valid = false, z_valid = false, fb_dirty = false, z_dirty = false;
        HwKey key{};
        std::uint32_t native_w = 0, native_h = 0;
        std::uint32_t fb_x0 = ~0u, fb_y0 = ~0u, fb_x1 = 0, fb_y1 = 0;
        std::uint32_t z_x0 = ~0u, z_y0 = ~0u, z_x1 = 0, z_y1 = 0;
        Range fb_range{}, z_range{};
    };
    const SavedHwTarget saved_hw{
        g_hw.target.active,   g_hw.target.fb_valid, g_hw.target.z_valid, g_hw.target.fb_dirty, g_hw.target.z_dirty,  g_hw.target.key,
        g_hw.target.native_w, g_hw.target.native_h, g_hw.target.fb_x0,   g_hw.target.fb_y0,    g_hw.target.fb_x1,    g_hw.target.fb_y1,
        g_hw.target.z_x0,     g_hw.target.z_y0,     g_hw.target.z_x1,    g_hw.target.z_y1,     g_hw.target.fb_range, g_hw.target.z_range,
    };
    release_hw();
    wgpuBindGroupRelease(g_group);
    g_group = nullptr;
    wgpuBindGroupRelease(g_ro_group);
    g_ro_group = nullptr;
    for (auto pipeline : g_pipelines) wgpuComputePipelineRelease(pipeline);
    wgpuPipelineLayoutRelease(g_pipeline_layout);
    wgpuPipelineLayoutRelease(g_ro_pipeline_layout);
    wgpuBindGroupLayoutRelease(g_layout);
    wgpuBindGroupLayoutRelease(g_ro_layout);
    for (auto b : {g_vram, g_tables, g_params, g_data, g_clut, g_scratch, g_cache, g_decoded, g_readback}) retire_buffer(b);
    g_params = g_data = g_readback = nullptr;
    g_params_size = g_data_size = g_readback_size = 0;
    wgpuQueueRelease(g_queue);
    wgpuDeviceRelease(g_device);
    g_device = nullptr;
    wgpuAdapterRelease(g_adapter);
    wgpuInstanceRelease(g_instance);
    if (!init(g_mode)) return fail();
    if (restore_surface && !attach_surface({SurfaceTarget::Canvas, nullptr, 0, nullptr, "#canvas", g_surface_width, g_surface_height}))
        return fail();
    g_readback_cache.clear();
    g_decoded_used = 0;
    g_decoded_cache.clear();
    g_decoded_index.clear();
    reset_hw_atlas();
    g_last_clut.valid = false;
    if (r.have_snapshot) {
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, r.snapshot.get(), g_copy_words * 4);
        wgpuQueueWriteBuffer(g_queue, g_clut, r.slot * kClutEntries * 4, r.snapshot.get() + g_copy_words, kClutEntries * 4);
    }
    for (auto it = r.records.rbegin(); it != r.records.rend(); ++it)
        if (!it->commands) r.log.exchange(it->start, g_cache_copy.get() + it->offset, it->words);
    wgpuQueueWriteBuffer(g_queue, g_cache, 0, g_cache_copy.get(), kCacheWords * 4);
    // The full mirror and replay include any unflushed cache tail.
    g_cache_flushed = g_cache_head;
    // Preserve the unsubmitted batch and all CPU-side cache generations.
    auto arena = std::move(g_arena);
    g_arena = {};
    auto params = std::move(g_param_records);
    g_palettes = {};
    auto commands = std::move(g_commands);
    const auto serial = g_serial;
    const auto loads = g_clut_loads;
    if (r.have_snapshot &&
        (!r.snapshot_decodes.empty() || (g_hw.enabled && r.snapshot_hw.active && (r.snapshot_hw.fb_valid || r.snapshot_hw.z_valid)))) {
        if (!r.snapshot_decodes.empty()) {
            const auto count = static_cast<std::uint32_t>(r.snapshot_decodes.size());
            std::uint32_t *records = g_arena.grow(count * 4u);
            const auto records_offset = static_cast<std::uint32_t>(records - g_arena.data());
            std::uint32_t total = 0;
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto &sd = r.snapshot_decodes[i];
                std::uint32_t *setup = g_arena.grow(kSetupWords);
                const auto setup_offset = static_cast<std::uint32_t>(setup - g_arena.data());
                std::memset(setup, 0, kSetupWords * 4u);
                static const int kKey[] = {12, 13, 14, 15, 16, 17, 20, 22};
                setup[0] = sd.key[0];
                for (int j = 0; j < 8; ++j) setup[kKey[j]] = sd.key[j + 1];
                const std::uint32_t tw = sd.key[4] & 0xFFu, th = sd.key[4] >> 8;
                const std::uint32_t words = 1u << (tw + th);
                records = g_arena.data() + records_offset;
                records[i * 4 + 0] = setup_offset;
                records[i * 4 + 1] = sd.offset;
                records[i * 4 + 2] = words;
                records[i * 4 + 3] = total;
                total += words;
            }
            if (total) {
                dispatch_linear(kDecode, total, push_params({records_offset, count, total}));
                if (g_hw.enabled && g_hw.atlas_pack_pipeline) {
                    g_hw.atlas_x = r.snapshot_atlas_x;
                    g_hw.atlas_y = r.snapshot_atlas_y;
                    g_hw.atlas_row_h = r.snapshot_atlas_row_h;
                    for (const auto &sd : r.snapshot_decodes) {
                        if (sd.atlas_xy == 0xFFFFFFFFu) continue;
                        const std::uint32_t tw = sd.key[4] & 0xFFu, th = sd.key[4] >> 8;
                        const std::uint32_t w = 1u << tw, h = 1u << th;
                        const std::uint32_t dst_x = (sd.atlas_xy & 0xFFFFu) - 1u;
                        const std::uint32_t dst_y = (sd.atlas_xy >> 16) - 1u;
                        const std::uint32_t p = push_params({sd.offset, w, h, dst_x, dst_y});
                        g_commands.push_back({kHwAtlasPack, (w + 9u) / 8u, (h + 9u) / 8u, p});
                    }
                }
            }
        }
        if (g_hw.enabled && r.snapshot_hw.active && (r.snapshot_hw.fb_valid || r.snapshot_hw.z_valid)) {
            const auto &sh = r.snapshot_hw;
            g_hw.target.active = true;
            g_hw.target.key = {sh.fbp, sh.fbw, sh.fpsm, sh.zbp, sh.zpsm};
            g_hw.target.native_w = sh.native_w;
            g_hw.target.native_h = sh.native_h;
            g_hw.target.fb_range = {sh.fb_lo, sh.fb_hi};
            g_hw.target.z_range = {sh.z_lo, sh.z_hi};
            g_hw.target.fb_valid = sh.fb_valid;
            g_hw.target.z_valid = sh.z_valid;
            g_hw.target.fb_dirty = false;
            g_hw.target.z_dirty = false;
            const std::uint32_t rt_w = sh.native_w * g_scale, rt_h = sh.native_h * g_scale;
            if (sh.fb_valid) {
                const std::uint32_t iparam = push_params({sh.fbp, sh.fbw, sh.fpsm, rt_w, rt_h});
                g_commands.push_back({kHwImportColor, (rt_w + 7) / 8, (rt_h + 7) / 8, iparam});
            }
            if (sh.z_valid) {
                const std::uint32_t dparam = push_params({sh.zbp, sh.fbw, sh.zpsm, rt_w, rt_h, z_max(sh.zpsm)});
                g_commands.push_back({kHwImportDepth, rt_w, rt_h, dparam});
            }
        }
        submit();
    }
    for (const auto &rec : r.records) {
        if (!rec.commands) {
            auto *data = g_cache_copy.get() + rec.offset;
            r.log.read(rec.start, data, rec.words);
            wgpuQueueWriteBuffer(g_queue, g_cache, rec.offset * 4, data, rec.words * 4);
            continue;
        }
        if (rec.words) r.log.read(rec.start, g_arena.grow(rec.words), rec.words);
        g_param_records.resize(rec.params);
        // resize value-initializes the padding for the aligned GPU upload.
        for (unsigned i = 0; i < rec.params; ++i)
            r.log.read(rec.start + rec.words + i * kParamWords, g_param_records[i].data(), kParamWords);
        g_commands.resize(rec.commands);
        r.log.read(rec.start + rec.words + rec.params * kParamWords, g_commands.data(), rec.commands * (sizeof(Command) / 4));
        if (!g_hw.enabled) {
            for (const Command &c : g_commands)
                if (c.pipeline >= kComputePipelines) return fail();
        }
        submit();
    }
    if (!g_hw.enabled) {
        for (const Command &c : commands)
            if (c.pipeline >= kComputePipelines) return fail();
    }
    if (saved_hw.active && g_hw.target.color_tex) {
        g_hw.target.active = true;
        g_hw.target.key = saved_hw.key;
        g_hw.target.native_w = saved_hw.native_w;
        g_hw.target.native_h = saved_hw.native_h;
        g_hw.target.fb_valid = saved_hw.fb_valid;
        g_hw.target.z_valid = saved_hw.z_valid;
        g_hw.target.fb_dirty = saved_hw.fb_dirty;
        g_hw.target.z_dirty = saved_hw.z_dirty;
        g_hw.target.fb_x0 = saved_hw.fb_x0;
        g_hw.target.fb_y0 = saved_hw.fb_y0;
        g_hw.target.fb_x1 = saved_hw.fb_x1;
        g_hw.target.fb_y1 = saved_hw.fb_y1;
        g_hw.target.z_x0 = saved_hw.z_x0;
        g_hw.target.z_y0 = saved_hw.z_y0;
        g_hw.target.z_x1 = saved_hw.z_x1;
        g_hw.target.z_y1 = saved_hw.z_y1;
        g_hw.target.fb_range = saved_hw.fb_range;
        g_hw.target.z_range = saved_hw.z_range;
    }
    g_arena = std::move(arena);
    g_param_records = std::move(params);
    g_commands = std::move(commands);
    g_serial = serial;
    g_clut_loads = loads;
    g_decoded_used = pending_decoded;
    r.log = {};
    r.snapshot.reset();
    r.records.clear();
    r.pending_hw = {};
    r.snapshot_hw = {};
    r.pending_decodes.clear();
    r.snapshot_decodes.clear();
    r.lost = false;
    return true;
}
} // namespace
#endif

#ifdef __EMSCRIPTEN__
// A missed display must not defer recovery until the journal overflows.
void service_recovery() {
    wgpuInstanceProcessEvents(g_instance);
    check_device();
}
#endif

// Claim a completed readback once. A dry presenter can use it between
// submissions without waiting for a new display request or advancing the GPU.
bool take_ready_display(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height, bool &halved, bool *compact_halved) {
#ifdef __EMSCRIPTEN__
    if (recovery.lost || map_failed) return false;
#endif
    Copy *newest = nullptr;
    for (Copy &c : g_copies)
        if (c.ready && (!newest || c.order > newest->order)) newest = &c;
    if (!newest) return false;
    const std::uint32_t read_rows = newest->rows ? newest->rows : newest->height;
    const std::uint64_t bytes = static_cast<std::uint64_t>(newest->width) * read_rows * 4;
    const bool is_compact = newest->halved && read_rows < newest->height;
    rgba.resize(static_cast<std::size_t>(newest->width) * (compact_halved && is_compact ? read_rows : newest->height));
    const bool copied = copy_mapped(newest->buffer, bytes, rgba.data());
    if (copied) {
        halved = newest->halved;
        width = newest->width;
        height = newest->height;
        if (compact_halved) {
            *compact_halved = is_compact;
        } else if (is_compact) {
            const std::size_t row_w = newest->width;
            for (std::uint32_t y = read_rows; y-- > 0;) {
                const std::uint32_t *src = rgba.data() + static_cast<std::size_t>(y) * row_w;
                if (y * 2u + 1u < newest->height) std::memcpy(rgba.data() + static_cast<std::size_t>(y * 2u + 1u) * row_w, src, row_w * 4);
                if (y > 0) std::memcpy(rgba.data() + static_cast<std::size_t>(y * 2u) * row_w, src, row_w * 4);
            }
        }
    }
    for (Copy &c : g_copies)
        if (c.ready && c.order <= newest->order) {
            wgpuBufferUnmap(c.buffer);
            c.ready = c.busy = false;
        }
    return copied;
}

bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height,
                   bool *compact_halved) {
#ifdef __EMSCRIPTEN__
    wgpuInstanceProcessEvents(g_instance);
#else
    wgpuDevicePoll(g_device, false, nullptr);
#endif
#ifdef __EMSCRIPTEN__
    if (!check_device()) return false;
#endif
    Copy *oldest_pending = nullptr;
    for (Copy &c : g_copies) {
        if (c.ready) {
            oldest_pending = nullptr;
            break;
        }
        if (c.busy && (!oldest_pending || c.order < oldest_pending->order)) oldest_pending = &c;
    }
    if (oldest_pending) {
        wait_until(oldest_pending->complete, oldest_pending->future);
#ifdef __EMSCRIPTEN__
        if (!check_device()) return false;
#endif
    }
    bool halved = false;
    const bool copied = take_ready_display(rgba, width, height, halved, compact_halved);
    Copy *slot = nullptr;
    for (Copy &c : g_copies)
        if (!c.busy) slot = &c;
    if (slot) {
        const std::uint32_t disp_h = src.halved ? (src.height * g_scale + 1u) / 2u : src.height * g_scale;
        const std::uint64_t bytes = static_cast<std::uint64_t>(src.width) * g_scale * disp_h * 4;
        if (slot->size < bytes) {
            retire_buffer(slot->buffer);
            slot->size = bytes;
            slot->buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
        flush_all();
        queue_display(src, src.halved ? 2u : 0u, 0u);
        submit(nullptr, slot->buffer, bytes);
        slot->busy = true;
        slot->complete = false;
        slot->order = ++g_copy_order;
        slot->halved = src.halved;
        slot->width = src.width * g_scale;
        slot->height = src.height * g_scale;
        slot->rows = disp_h;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *copy, void *) {
            Copy &c = *static_cast<Copy *>(copy);
            if (status == WGPUMapAsyncStatus_Success)
                c.ready = true;
            else {
                c.busy = false;
#ifdef __EMSCRIPTEN__
                map_failed = true;
#endif
            }
            c.complete = true;
        };
        cb.userdata1 = slot;
        slot->future = wgpuBufferMapAsync(slot->buffer, WGPUMapMode_Read, 0, bytes, cb);
    }
    return copied;
}

bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    flush_all();
    queue_display(src, src.halved ? 1u : 0u, 0u);
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
    const std::uint64_t bytes = static_cast<std::uint64_t>(rgba.size()) * 4;
    ensure_readback_buffer(bytes);
    submit(nullptr, g_readback, bytes, g_scratch, 0);
    return read_back(g_scratch, bytes, rgba.data(), 0, true);
}

} // namespace ps2::gs::gpu
