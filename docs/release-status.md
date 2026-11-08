# Release status

The owner-private site is version 85. It hosts the WebGPU/WebAssembly worker
player and compact game assets. Native applications and WebGL remain parked.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `9f6732b609405f7fd56f36aabb4581c920f03716`.
- Site source: `254beca3cdd1662205f49f58246917cfc1151b50`.
- Runtime release: `1a2231a197c4945daef9b147e4f18760fe484ffa66ab48515d46e12e0318c1d6`.
- Wasm SHA-256: `0ff901720e113424a843e868bbed910397c2b364168b0b3c9b30e80975393c57`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

## Upload-shadow initialization and cache

Version 85 avoids clearing the 16 MiB CPU upload shadow at startup. Cache entries,
partial tail words and shader guards are initialized before publication, so the
unused bytes need no initial value. The allocation is retained; this is fewer
startup writes, not a claimed 16 MiB RAM saving. Ten fresh Node/V8 Wasm instances
per variant gave isolated initialization medians of 6.889 ms and 0.005 ms with
Emscripten -O3, pthreads and 256 MiB fixed linear memory. This does not measure
complete browser startup or iOS performance.

The cache now preserves entries behind its append head. Previously, a pinned
oldest entry could prevent a non-overlapping insertion despite available space.
The old implementation failed the new capacity check. The actual cache functions
passed poisoned-storage checks for 513 payload sizes, collisions, guard bytes,
wraparound and pinned-entry eviction, including ASan/UBSan and native CTest.
A fixed-race comparison found no meaningful upload traffic reduction; the cache
fix is counted as correctness, not a measured gameplay speedup.

Chrome and Firefox each passed eleven renderer modes. New checks cover varying
decoded textures, the full 16 MiB decode budget and overflow fallback. Deliberately
broken decoding and undersized decode storage were rejected with valid GPU calls.
Existing pixel, scale, staged upload, profiling and readback-failure checks passed.

An adaptive decoded-scratch candidate was rejected: the real race still required
16 MiB, with six additional retired allocations totaling 16,683,024 bytes. The
fixed decoder budget is retained. Passing pixels alone did not qualify that
candidate as a gain.

## Retained allocation reductions

Version 84 creates synchronous GPU readback storage only when needed, growing it
to actual read sizes. A local 60-second fixed-snapshot gameplay comparison used
4,194,304 fewer bytes of GPU buffer allocations than the control; the control's
reserved synchronous buffer was never mapped. Both windows passed frame/audio
checks. In the asset-free pixel fixture, retained readback allocations fell from
4,237,312 to 1,081,344 bytes, with identical output hashes.

Replaced GPU buffers are explicitly destroyed after their last submission or
unmap. A separate 4 MiB CPU temporary used to initialize the VRAM mirror is also
removed. These are allocation/resource counts and a removed temporary; they do
not measure iOS process/GPU resident memory. The fixed-snapshot Wasm heap remained
256 MiB in both variants. The compiled Wasm grew by 385 bytes.

Chrome and Firefox each passed eight renderer modes covering 64 exact ordered
frames, doubled scale, staged uploads, nonzero-offset reads, intentional shader
fault detection, and failed-readback recovery. The old build failed the new
allocation-bound regression. Cache initialization/invalidation and the existing
input/resume and worker-client checks passed.

Fifteen obsolete, ignored local build directories were removed, reclaiming
2,264,035,630 bytes. The active build, pack, original inputs, native branch and QA
evidence remain. This local cleanup does not affect browser download size.

## Retained behavior

The pack is 2,107,113,488 bytes, 29.89% smaller than the original image. Opening
movies and padding are removed; all 157 retained files matched their original
full-file checksums. The hosted ISO was deleted; `/disc.iso` returns 404.
The player includes the non-affiliation notice, compact touch controls with the
D-pad beside the joystick, aligned movement/action rows, and bounded portrait
padding. Touch output stays at CSS-pixel resolution; rotation/cancellation pauses
safely. Unchanged canvas dimensions are not reset.

Streaming reads share a four-attempt retry budget, honor bounded Retry-After and
reject oversized bodies before unbounded allocation. The 64 MiB disc cache and
geometric heap-growth policy remain: earlier smaller-cache/growth candidates
failed frame/audio checks. Pixel slots reserve 3 MiB at native size. Previous
menu and held-input diagnostics found no measured heap growth or new VU modules;
they did not establish the iOS restart cause.

## Desktop qualification

The version 85 candidate passed separate five-minute owner-private HTTPS Snow Jam
race/results windows at 1280×800, DPR 1 on Linux with WebGPU explicitly enabled.
The normal card/menu/startup path was used. Profiling was disabled.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002430 | 59.999975 |
| Maximum interval | 19.935 ms | 18.580 ms |
| Missing stereo PCM frames | 0 | 0 |
| Terminal fetch failures | 0 | 0 |

Heap stayed at 322,174,976 bytes in both windows. Ownership, source-clock and
three-slot gates passed. All 20 runtime objects were hash-verified before
publication. Earlier release runs contained timing outliers; the retained evidence
and rejected candidates prevent these bounded passing windows from implying
universal 60 FPS. Firefox's Cloudflare cookie-domain notices are recorded
separately from application errors.

## Remaining work

The user reports slow play and tab restarts with on-screen controls in Firefox on
an iPhone 14 running the latest iOS according to the user; the exact OS build was
not recorded. These remain unverified. Device access is disabled. Desktop checks
do not certify physical controllers, iOS stability, display/audio hardware or a
complete campaign playthrough.

The performance audit also identified CPU setup reuse, compiler tuning,
preload ELF metadata, redundant runtime-asset lookups,
and duplicated hosted runtime storage as candidates requiring measurement and
correctness evidence. The upload cache itself should be measured against its
32 MiB CPU/GPU allocation budget before altering or removing it. They are not counted as achieved gains. The goal stays open.

See [building](building.md) and [validation](validation.md) for local commands.
