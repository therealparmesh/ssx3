# Release status

The owner-private site is version 87. It hosts the WebGPU/WebAssembly worker
player and compact game assets. Native applications and WebGL remain parked.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `2626455d9d24b3e3c108b5698041be2cb35232d1`.
- Site source: `0c31c2e94c573ee0dae854e937079aaafa0a9b89`.
- Runtime release: `a4d13337dc90d5bbacb3493f93cb8ddc3b77ff789aab28f96e2dc3be2302f724`.
- Wasm SHA-256: `a2ecdc0e3200ad62b819ef7b3d9883628cb448a3404b6addc0ce99195b6b3fc6`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

## Measured reductions

Boot inputs are unlinked after their contents have been copied into guest RAM,
launch arguments and patches. Completed preload hooks are also discarded. A
Chromium heap snapshot showed that the hooks independently retained the package,
so unlinking files alone did not save memory. Diagnostic garbage collection
reduced backing storage from 4,112,109 to 221,303 bytes, and the package WeakRef
expired: exactly 3,890,806 bytes became collectible. The actual candidate passed
with the optional patch file absent and present. Production adds no GC calls.
This is backing-storage evidence, not a measured process-RSS or FPS improvement.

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

All 600 successive captured native race images matched version 86. The renderer
is unchanged; version 86's eleven-mode Chrome/Firefox checks cover ordered exact
pixels, doubled scale,
staged uploads, varying decoded textures, full decode capacity and fallback,
profiling, intentional shader faults and failed-readback recovery. Each browser
also passed 28 synthetic keyboard/controller checkpoints. The actual cache
functions passed poisoned-storage, collision, guard, wrap and pinned-entry checks
under ASan/UBSan and native CTest.

The version 87 candidate passed separate five-minute owner-private HTTPS Snow Jam
race/results windows at 1280×800, DPR 1 on Linux with WebGPU explicitly enabled.
The normal card/menu/startup path was used; profiling was disabled.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002433 | 60.000107 |
| Maximum interval | 18.085 ms | 18.860 ms |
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

ThinLTO was not adopted: four balanced fixed-race samples showed inconsistent
CPU savings, while compressed Wasm grew 144,267 bytes and startup CPU increased.
A compatible growable-memory prototype passed pixels but showed no paired CPU
saving; its extra WebGPU shims were reverted. Production remains version 87.

A named diagnostic profile identifies vertex processing, batch emission, GIF
parsing, VIF/VU execution and queue submission as useful CPU targets. Large futex
samples are blocked wall time, not busy CPU. The test used an AMD RDNA 3 adapter
and a stable 1280×800 viewport; it does not describe iPhone performance.

CPU setup reuse, hot-path diagnostics, direct ELF segment reads and shared runtime
file caching still require measurement and correctness checks. ELF metadata
stripping preserves loaded bytes and entry but saves only 2,495 gzip bytes
(66,156 raw); it remains unpublished. The audit goal stays open.
See [building](building.md) and [validation](validation.md) for local commands.
