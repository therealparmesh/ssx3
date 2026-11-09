# Release status

The owner-private site is version 90. It hosts the WebGPU/WebAssembly
worker player and compact game assets. Native applications and WebGL remain
parked. No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `fa2cdb20a6e9724fb53194dae90c398977fa13ef`.
- Site source: `7cc021cc1e1cc55cbc748d809f03a74a58872874`.
- Runtime release: `620a3028f4cb34c02b089ef0dcbb43f7424cf3deebfa6c9c3ef962d2aa876be2`.
- Wasm SHA-256: `c2b9cf51f406d2dec53240b4946aedd686c3ed074586f8d291b4283e0135eb37`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

## Measured reductions

The upload cache uses 4 MiB each on CPU/GPU instead of 16 MiB each, removing
24 MiB of combined allocations. Exact byte comparisons, collision handling,
bounded admission, eviction, initialized guards and uncached fallback remain.
Oversized payloads use the original arena. A fixed race uploaded 2.369 MB/frame
versus 2.370 MB previously; whole-browser CPU differed by less than 1%.
Unused synchronous readback storage (4 MiB in the measured race) and a separate
4 MiB VRAM-initialization temporary were also removed. Replaced GPU buffers are
explicitly destroyed. These are allocation sizes, not process/GPU resident memory.

Boot inputs and completed preload hooks are discarded after use. A diagnostic
heap snapshot showed backing storage falling from 4,112,109 to 221,303 bytes and
the package WeakRef expiring: exactly 3,890,806 bytes became collectible. Unlinking
files alone was insufficient. Production adds no garbage-collection calls.

The ELF loader reads validated segments directly into guest RAM. With the actual
executable, peak temporary C++ allocations fell from 6,295,552 to 4,096 bytes
(6 MiB), and 24 allocations became one. Complete 32 MiB loaded RAM, entry and
watch notifications match the old loader. Native/sanitized tests cover valid,
malformed, overlapping, aliased and missing inputs. This is not an RSS/FPS claim.

Both 32 MiB queue buffers remain allocated, but their unused initial clear is
gone. Two Chromium boots spent 24.159/24.510 ms in those allocations; a separate
clean candidate boot spent 0.015 ms. Another candidate startup overlapped a test
build and is retained separately. A native probe inspected all 64 MiB; the old
allocation overwrites poison with zero, while the new allocation preserves it.
This removes startup writes, not 64 MiB of allocated memory or gameplay work.

Renderer setup identity avoids about 16,805 redundant 100-byte comparisons/frame
(94.54% of eligible draws in one 601-frame capture). Optional GS/VIF/GIF counters
and tracing are omitted from production Wasm; native/developer diagnostics remain.
One race counted 33,974 EE-side VIF updates/frame (21,637 padding NOPs) and 2,434
GIF tag updates/frame. The unused VIF array is omitted (2 KiB); the 128-byte GIF
counter field stays in the save-state layout. The combined candidate shrank
Wasm by 1,091 raw / 447 gzip bytes versus version 88; JavaScript gzip grew 1 byte.

Four planned 90-second Chromium windows used control/candidate/candidate/control
order. Game-runtime plus two Wasm pthread workers averaged 17.508 versus 17.280
CPU ms/emulated frame, a 1.30% reduction; both candidate samples were below both
controls (control spread 0.81%). Whole-browser mean CPU fell 0.87%, within its
1.07% control spread, so no whole-browser CPU/FPS gain is claimed. All four
timing/audio gates passed: maximum intervals 20.055, 18.060, 19.360, 18.415 ms,
zero missing PCM. Tracing ended before measurement; no competing builds,
compression or GPU workloads ran. This describes one Linux AMD desktop.

Synchronous IOP/VIF/VU function families also omit Asyncify bookkeeping. Game
workers retain pre-unwind rejection; rendering-runtime waits stay instrumented.
This removes 174,324 raw / 37,146 gzip bytes. Four planned 45-second single-CPU
contention windows improved mean displayed FPS by 1.41% and missing PCM by 3.66%;
all stressed windows still failed. Four ordinary 60-second windows showed a
1.08% worker CPU reduction within 1.13% control spread, and essentially unchanged
whole-browser CPU (0.02%). No ordinary CPU/FPS improvement is claimed.

Canonical file URLs preserve unchanged data/helpers across compiled-game
updates. In fresh Chrome and Firefox contexts, both actual game versions booted
and presented at least 120 images; the second reused all eight common assets
with cache flags true and zero reported transfer size. Reused gzip payload was
1,542,492 bytes, 20.90% of the 7,380,609-byte runtime download. This excludes game
streaming and makes no load-time/FPS claim; the first migration is cold. Relative
imports stay grouped, old immutable URLs remain usable, and compression preserves
valid unchanged encodings. Ordinary full runtime GETs also use one object-store
lookup instead of two; HEAD, conditional and range paths retain their checks.

## Validation

The exact packaged document passed separate five-minute owner-private HTTPS
ordinary card/menu/race windows at 1280×800 DPR 1 on Linux, WebGPU explicitly
enabled and profiling disabled. Root HTML was staged against real authenticated
assets before deployment; live document, assets and access were verified afterward.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002398 | 59.999987 |
| Maximum interval | 19.145 ms | 18.100 ms |
| Missing stereo PCM frames | 0 | 0 |
| Terminal fetch failures | 0 | 0 |

Both heaps stayed at 268,435,456 bytes; source-clock, ownership and three-slot
gates passed. All 20 raw/gzip objects matched hashes before publication and after
deployment. Live HTML exactly matches the packaged document, with no injected
challenge workload. Anonymous access is blocked and `/disc.iso` returns 404.
Firefox's host cookie-domain notices are recorded separately from app errors.

Both browsers match 600 exact race images on the current C++ build and pass all
28 keyboard/controller checkpoints on the final player. A QA-only game build
with nonzero poisoned queues also matches 600 images/browser. The actual queue
passes 500,000 poisoned pipeline packets under ASan/UBSan and Wasm wake/event-loop
tests. Controlled notification interleavings reproduce old missed wakes and
reject broken variants; only waiters now clear waiting flags. Native runtime
regressions pass with VIF/GIF diagnostics enabled/disabled, covering padding CODE,
interrupts, unpacking, deferred PATH3, snapshots and reset. Earlier retained
renderer checks cover eleven modes/browser and cache collision/poison/guard cases.

## Limits and remaining work

The unpublished audit removes production VU/IOP diagnostics and the unused
software-renderer branch, and stops native workers after failed GPU startup.
The old build starts two workers behind the error screen; the candidate starts
none and preserves every byte of an 8,650,752-byte card export in both browsers.
Its 108,081-byte raw Wasm reduction alone did not establish an overall CPU gain.

A subsequent vertex-only Asyncify exemption reduces worker CPU from 16.568 to
16.303 ms/frame (1.60%) and whole-browser CPU from 22.528 to 22.364 ms/frame
(0.73%) in four planned 90-second control/candidate/candidate/control windows.
Both candidate values are below both controls; control spreads were 0.63% and
0.27%, respectively. All four frame/audio gates pass. Both browsers match 600
exact reference images and pass all 28 keyboard/controller checkpoints on the
rebuilt player. Separate instrumented builds reject forced suspension
before unwind, detect a disabled-guard negative control, and service 123 Chrome /
115 Firefox native callbacks inside vertex processing without unexpected
suspension. This is a modest desktop CPU saving, not a laptop audio fix.

Publication is held. The pre-vertex private candidate's 300-second Chrome run
held 60.003 FPS with a maximum 18.120 ms interval and no missing/clipped PCM, but
its heap grew from 256 MiB to 307.25 MiB. The unchanged live control stayed at
256 MiB. A separate local diagnostic stayed at 256 MiB through five minutes;
boot/loading workloads differed, so causation and the allocation remain unknown.
The private site is still version 90. Evidence is retained under
`qa/runtime-diagnostics-2026-11-09` in the workspace.

The reported laptop lag/garbled audio remains unresolved. Whole-browser CPU
contention reproduced audio starvation alongside slow simulation/rendering; the
current smaller build still starves at about 44 FPS when restricted to one VM
logical CPU. This is a stress case, not that laptop's measured behavior. Its
browser, OS and model are still unknown. SIMD audio, bounds-first shader loading,
extra format pipelines and direct presentation did not establish a sufficient
full-game gain; those prototypes were not retained.

Earlier control/candidate captures include 26.690–33.880 ms presentation gaps and
one control with 832 missing PCM frames. Those failures remain unresolved.
A longer control capture located fifteen 26–29 ms gaps before display callbacks,
with three frames already queued and submission following within 0.7 ms. A
synthetic presenter without game/Wasm/audio/disc reproduced seven gaps, maximum
27.055 ms, with no empty queue; a bare 90-second animation loop stayed below
19.13 ms. These observations do not establish a browser/GPU root cause. Passing
bounded windows do not imply universal 60 FPS or bug-free play.

The iPhone 14 Firefox report of slow play/tab restarts with on-screen buttons
remains unverified; the user described iOS as latest without an exact build.
Physical testing was waived. Desktop checks do not qualify physical controllers,
phone stability, hardware audio/display delivery or a complete campaign.

ThinLTO, growable-buffer compatibility shims, adaptive decoded scratch,
early-clipping/partial-initialization and optional queue index/padding tuning
were rejected for inconsistent CPU gains or larger allocations/artifacts. One
clipping sample was flagged for overlapping compression and remains in evidence.
Disabling upload caching increased traffic about 75% (4.151 MB/frame). Earlier
smaller disc-cache/heap-growth candidates failed frame/audio gates; the 64 MiB
disc cache and geometric growth remain. The ring structure remains 320 bytes.

Queue capacity is still under audit: bounded normal-play captures peaked at
7,813,472 render bytes and 3,805,008 VU bytes. These producer-side upper bounds
are not whole-game limits; large-command wrapping/backpressure must be proved
before capacity cuts. Brotli delivery and fewer redundant publication requests
are unimplemented candidates. ELF metadata stripping saves only 66,156 raw /
2,495 gzip bytes and remains unpublished. The audit goal stays open.

The pack is 2,107,113,488 bytes, 29.89% smaller than the original image. Opening
movies/padding are removed; all 157 retained files matched checksums. The player
retains its non-affiliation notice, minimal controls with D-pad beside joystick,
bounded portrait layout, safe rotation/input cancellation and bounded streaming
retries. See [building](building.md) and [validation](validation.md).
