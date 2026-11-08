# Release status

The owner-private site is version 84. It hosts the WebGPU/WebAssembly worker
player and compact game assets. Native applications and WebGL remain parked.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `9fdc982ff241b8df6c2b02a2a937022b6ee08819`.
- Site source: `3787bf04750e4bd047d6d3f6bf88fe317abc070c`.
- Runtime release: `89b7110f1f07dd443cfb71779ee0620152e1358f8349a77587eb92c44d7447cb`.
- Wasm SHA-256: `c1ec40a709d58ce2ef42c3890336698206925d2aba743b4031e871d3772f88e5`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

## Allocation reductions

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

The version 84 candidate passed separate five-minute owner-private HTTPS Snow Jam
race/results windows at 1280×800, DPR 1 on Linux with WebGPU explicitly enabled.
The normal card/menu/startup path was used. Profiling was disabled.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002545 | 59.999943 |
| Maximum interval | 20.930 ms | 19.080 ms |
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
texture-cache initialization, decoded-texture scratch sizing, preload ELF metadata,
and duplicated hosted runtime storage as candidates requiring measurement and
correctness evidence. They are not counted as achieved gains. The goal stays open.

See [building](building.md) and [validation](validation.md) for local commands.
