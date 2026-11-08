# Release status

The owner-private site is version 86. It hosts the WebGPU/WebAssembly worker
player and compact game assets. Native applications and WebGL remain parked.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `4fbba0f06c75e2efa54be55dc33f2392c7306307`.
- Site source: `e43db08a0a25eddd25a593fc9e0d04d23a59e386`.
- Runtime release: `77115ad6a2d88a8d6152b3c907b5d11ba47341d899196b41eae747308b7f2525`.
- Wasm SHA-256: `68fc0b52debada68458656398b0038c95369a3aafa5faaca1994acf7e8c5a993`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

## Measured reductions

The upload cache uses 4 MiB each on CPU and GPU instead of 16 MiB each, removing
24 MiB of combined allocations. Exact byte comparisons, collision handling,
bounded admission, eviction and uncached fallback remain. Oversized payloads use
the original arena path. Entries, partial tails and shader guards are initialized
before publication; unused CPU shadow bytes need no startup zero-fill.

A local fixed-snapshot Chromium race uploaded about 2.369 MB/frame with the
smaller cache and 2.370 MB/frame with the previous budget. Whole-browser CPU time
differed by less than 1%; no CPU speedup is claimed. Both fixed-snapshot heaps
stayed at 256 MiB. These are logical allocation sizes and upload counters, not
process/GPU resident memory.

Ordinary runtime GETs use metadata already returned by the object fetch, reducing
storage operations from two to one per raw or gzip download. HEAD, conditional
responses and validated ranges keep their existing paths. The new call-count
regression failed the old implementation; worker and packed-data checks pass.
No measured browser latency improvement is claimed from this change.

Earlier retained changes allocate synchronous readback storage only when needed,
removing an unused 4 MiB reservation in the measured race. Replaced GPU buffers
are explicitly destroyed after their last submission or unmap. A separate 4 MiB
CPU temporary used to initialize the VRAM mirror was removed. The cache also
preserves non-overlapping entries behind the append head.

## Validation

All 600 successive captured native race images matched the control. Chrome and
Firefox each passed eleven renderer modes: ordered exact pixels, doubled scale,
staged uploads, varying decoded textures, full decode capacity and fallback,
profiling, intentional shader faults and failed-readback recovery. Each browser
also passed 28 synthetic keyboard/controller checkpoints. The actual cache
functions passed poisoned-storage, collision, guard, wrap and pinned-entry checks
under ASan/UBSan and native CTest.

The version 86 candidate passed separate five-minute owner-private HTTPS Snow Jam
race/results windows at 1280×800, DPR 1 on Linux with WebGPU explicitly enabled.
The normal card/menu/startup path was used; profiling was disabled.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002506 | 60.000007 |
| Maximum interval | 18.505 ms | 19.100 ms |
| Missing stereo PCM frames | 0 | 0 |
| Terminal fetch failures | 0 | 0 |

Heap stayed at 268,435,456 bytes in both windows. Previous version 85 windows
with the same startup protocol allocated 322,174,976 bytes. These are Wasm linear
memory sizes, not measured process resident memory. Ownership, source-clock and
three-slot gates passed. All 20 raw/gzip runtime objects were hash-verified before
publication and after deployment. The live document exactly matches the embedded
candidate, with no injected challenge workload. Private access and the unavailable
ISO endpoint were checked. Firefox's host cookie-domain notices are recorded
separately from application errors.

## Rejected candidates and limits

Disabling the upload cache increased traffic to 4.151 MB/frame, about 75% more,
without a clear CPU benefit. An adaptive decoded-scratch candidate still needed
16 MiB in the real race and added six retired allocations totaling 16,683,024
bytes. Both were rejected. Smaller disc-cache and heap-growth candidates failed
earlier frame/audio checks; the 64 MiB disc cache and geometric growth remain.
Earlier timing failures remain in the local evidence. Bounded passing windows do
not imply universal 60 FPS or bug-free play.

## Retained behavior and remaining work

The pack is 2,107,113,488 bytes, 29.89% smaller than the original image. Opening
movies and padding are removed; all 157 retained files matched full-file checksums.
The hosted ISO was deleted; `/disc.iso` returns 404. The player retains the
non-affiliation notice, compact touch controls with the D-pad beside the joystick,
aligned rows, bounded portrait padding and CSS-pixel touch output. Rotation and
input cancellation pause safely. Streaming reads have bounded retries and bodies.

The user reports slow play and tab restarts with on-screen controls in Firefox on
an iPhone 14 running the latest iOS according to the user; the exact OS build was
not recorded. These remain unverified. Device access is disabled. Desktop checks
do not certify physical controllers, iOS stability, hardware audio/display delivery
or a complete campaign playthrough.

Preload-file lifetime, CPU setup reuse, compiler settings, ELF metadata and
duplicated hosted runtime storage still require measurement and correctness
checks. They are not counted as achieved gains. The audit goal stays open.
See [building](building.md) and [validation](validation.md) for local commands.
