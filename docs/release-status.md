# Release status

The owner-private site is version 97. It adds a compiled, guarded VU0 register
routine with a measured Firefox/Linux CPU reduction. Brotli player activation
remains held after its earlier failed Chromium interval check. Native
applications and WebGL remain parked. No GitHub CI was run or triggered.

The reported M1 MacBook Pro/Firefox audio and lag issue remains unresolved.
Local checks reproduce intermittent audio starvation and stalls. A captured
missed refresh also exposed ready pixels waiting for a late frame notification.
The local V2 transport publishes frame metadata with the shared pixels and keeps
three owned slots. Delayed notifications, concurrent publication order, storage
growth, pause, viewport resize and device-loss checks pass; both browsers match 600 game
images. Full-game timing still fails the frame/audio gates, so it remains
unpublished. No CPU gain from that transport change is established. Earlier VIF and
audio prototypes also remain held outside the source tree.

Local source also omits production SPU tracing, voice statistics, diagnostic WAV
capture and stop-time audio dumps; native/developer builds retain them. Native
ASan/UBSan and SIMD/Asyncify Wasm match 32,768 PCM lanes, 16 complete SPU states,
64 IRQs and 528 scheduled events. The rebuilt canonical player passes one
30-second smoke per browser with no missing/clipped PCM. Wasm grows 133 raw bytes
and shrinks 449 gzip bytes; no CPU/FPS or resident-memory saving is established.
This cleanup remains unpublished and does not resolve the reported M1 issue.

Production memory watchpoints are also omitted, including the flag checks in
all generated guest stores. Native/developer watchpoints remain, and the CMake
developer definition now reaches generated code through the public runtime
interface. This removes 764,815 raw / 36,735 gzip Wasm bytes and preserves all
215 compiled VU1 registrations. Five production/developer/Wasm/sanitized
configurations match 39,040 memory checks each, including hardware routing and
VU invalidations; real compiled-cache regressions and 600 images/browser pass.
Four planned 90-second Chromium ABBA windows show a 9.53% lower worker CPU mean,
within 15.41% control spread, so no CPU/FPS gain is established. Both candidate
windows have zero missing PCM but miss frame timing; a separate Firefox window
also has starvation. This is a verified code-size cleanup, remains unpublished,
and does not fix the M1 report. The canonical player matches the tested Wasm
exactly, all 20 raw/gzip assets agree, all 29 native checks pass, and developer
macro propagation is verified for the runtime, generated game and host. Both
browsers also pass 28 keyboard/virtual-controller integration checks. Evidence:
`qa/memory-watchpoints-2026-11-09`.

Production 64/128-bit stores now handle the two ordinary RAM alias windows
without out-of-line dispatch. A real-race diagnostic counted about 19,000
RAM-alias slow calls/frame, mainly large stores; the targeted diagnostic
records no remaining large alias stores in that path. Other reads/stores and native/developer watchpoints
keep their existing paths. The all-width prototype remains held: it adds
1,757,814 raw bytes for an inconclusive ordinary-desktop CPU result. The targeted
version adds 278,366 raw / 11,510 gzip bytes instead.

Four planned 90-second Chromium ABBA windows restrict each owned browser to
the same four logical CPUs, an explicit CPU-contention experiment. Both
candidates have lower worker CPU than both controls; the mean is 20.27% lower
with 17.28% control spread. After-run PSS differs by 311 KiB against 1,473 KiB
control spread. These samples establish neither a general memory saving nor
ordinary-desktop/M1 performance. Both Chromium candidates still miss frame
timing; unrestricted Firefox also has missing PCM. This optimization is local
and unpublished, and the reported M1 issue remains unresolved.

Five native/Wasm configurations pass the memory, boundary and pointer-routing
checks; a widened-mask negative control fails. The real compiled-VU cache tests
and 600 prepared game images/browser pass. A public asset-free regression adds
200 alias-boundary cases plus hardware/VU routing. The canonical Wasm matches
the measured artifact exactly. All 30 native tests and 28 keyboard/virtual
controller checks per browser pass. The optional ten-second console diagnostic
was also verified on the normal Firefox page without enabling the debug HUD.
Evidence: `qa/memory-alias-stores-2026-11-09`;
`qa/memory-alias-2026-11-09` retains the all-width comparison and original counts.

A subsequent unrestricted Firefox/Linux ABBA comparison does not establish a
CPU gain: the browser CPU mean is 1.48% lower against 29.53% control spread.
Both candidates miss the frame interval gate, and one loses 384 stereo PCM
frames. The four original samples remain in
`qa/firefox-ram-stores-2026-11-09`. The constrained Chromium result above must
not be presented as an ordinary Firefox or M1 improvement.

Production Wasm also omits offline frame-image capture, per-frame timing and
shutdown RAM inspection/dumps. This saves only 4,707 raw / 1,248 gzip bytes;
there is no measured CPU/FPS benefit. Native and developer preprocessed code
is identical before/after, and native/developer fixtures still write the exact
frame image and run the timing callbacks. Stop-reason reporting, save states,
memory cards and input remain. Both browsers match 600 reference images and
pass separate 30-second smoke checks. The canonical Wasm matches the tested
artifact; all 20 raw/gzip assets agree. All 30 native checks pass after updating
the frame-counter fixture's source boundary for the new optional-timer guard;
the initial fixture failure is retained. This small cleanup remains local and
unpublished. Evidence: `qa/offline-captures-2026-11-09`.

A verified Firefox profile identifies substantial queue payload-copy CPU work.
Local Wasm now copies packets of at most 256 bytes, divisible by 16, with inline
quadword loads/stores; all other sizes retain `memcpy`. Queue publication,
capacity, wrap, growth and notification rules are unchanged. Four planned
90-second unrestricted Firefox/Linux ABBA windows show 3.22% lower whole-browser
CPU per guest field against 2.57% control spread; both candidates are below both
controls and pass the frame/audio gates. This bounded result is not statistical
proof, an M1 measurement or final release qualification.

Native ASan/UBSan and actual SIMD/Asyncify Wasm each pass 500,000 pipeline
packets, 8,856 size/position/growth cases and 16,928 unaligned payload cases.
Both browsers match 600 reference images. All 215 compiled VU1 registrations
remain, and the canonical Wasm matches the measured binary. All 30 native tests
and 20 raw/gzip assets pass. The linked player adds 240 raw / 62 gzip bytes.
The isolated JS differs from canonical only in three startup package-name
literals; the original measured JS is retained and all ten final raw runtime
assets match canonical. Chromium's smoke passes, but an unexpectedly expensive
JS diff overlaps that window, so it is excluded as clean timing evidence.
Both browsers pass 28 keyboard/virtual-controller checks with canonical assets.
No unchanged run is repeated to seek a pass. The optimization remains local
and unpublished; the M1 audio/lag report remains unresolved. Evidence:
`qa/queue-payload-copy-2026-11-09`.

Local binary file I/O now uses checked C stdio for states, ELF loading, memory
cards and missing-code logs. This removes 258,841 raw / 60,569 gzip Wasm bytes.
Save formats are unchanged; memory-card replacement waits for successful write
and close, and failed saves retain dirty status for retry. Native suite and
focused followups cover 32 tests, including byte-exact full-state round trips,
partial-card FF fill, failed-save preservation and real sparse ELF offsets above
2 GiB. Native sanitizers and actual SDK fixtures cover block boundaries,
read/flush/close failures and virtual 5 GiB offsets; four deliberately broken
close/offset variants are rejected. SDK runtime card and ELF checks pass.
GPU-backed full-state snapshots are tested natively; Node has no GPU adapter.

Both browsers match 600 images and pass 28 keyboard/virtual-controller checks.
The clean 90-second Chromium smoke passes, but Firefox fails with a 62.44 ms
submission interval and 12,256 missing stereo PCM frames. Heap/source-clock
checks pass, with no new disc waits or console errors. This single capture does
not establish whether the cleanup regressed performance. The failure remains
recorded and publication is held; no CPU/FPS/startup gain or M1 fix is claimed.
The canonical binary matches the tested Wasm, all 20 raw/gzip assets agree and
215 compiled VU1 registrations remain. Initial fixture failures, including the
diagnosed default-SDK-stack overflow corrected with a 16 KiB read block, are
retained in `qa/binary-file-io-2026-11-09`.

Local source fixes missing VU code-cache invalidation after 128-bit guest
stores. Thirty compiled-VU1 cases and three VU0 flag-cache aliases pass in
native, Wasm and ASan/UBSan builds; both pre-fix failures reproduce. All 29
native checks, 600 matching game images per browser and 28 keyboard/virtual
controller checks per browser pass. This correctness fix still awaits
performance qualification before private publication.

## Current release

- Runtime source: `7711e041bb1ee63c932492bcded49c14f51f90c0`.
- Site source: `bb2245bdb4cd6d8cf1b77c32b33130fd32a687ba`.
- Runtime release: `3d1f13ccb525f64acd3f940173cbde660a19b60694ea45190d2290fad329c1df`.
- Wasm SHA-256: `6c5fd9023164be27744912a2760ed75cd5db1e651bcb3478a78c00df14de396f`.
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

Browser command queues start at 16 MiB each, removing 32 MiB of initial
allocations. Individual large packets can grow either ring to its previous
32 MiB maximum after the consumer releases all pointers. The fixed-ring API and
native/developer defaults remain unchanged. Two fully grown rings still use
64 MiB; allocate-before-replace can briefly use 80 MiB during the second growth.
Earlier removal of their unused initial clear remains in place.

Four planned 90-second Chromium control/candidate/candidate/control windows all
passed the frame/audio gates with fixed 256 MiB heaps. Whole-browser PSS averaged
32.55 MiB lower before timing and 37.30 MiB lower afterward; it was sampled while
paused, outside the timed windows. End control spread was 9.38 MiB. These are
Linux process PSS observations, not GPU memory or a universal device saving.
Worker/browser mean CPU was 0.22%/0.03% higher, within control spreads of
1.04%/1.26%; no additional CPU/FPS improvement is established by this queue cut.
An earlier candidate's 0.52% worker CPU regression is retained in evidence.

A full-size wrapping packet previously deadlocked behind unpublished padding;
the old source reproduces that failure. Padding is now published separately
only when it and the command cannot fit together. The current queue passes
8,856 native ASan/UBSan packet/growth cases and 294 real Wasm/pthread/Asyncify
cases, including held consumer pointers, allocation failure, non-power-of-two
capacities and preserved maximum packet sizes. All 27 native checks pass.
ThreadSanitizer could not run because of the host's unexpected memory mapping.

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

The VU0 compiler admits complete register-only blocks with no branches,
memory operations or Q/hardware callbacks. Every call verifies the entire
4,096-byte image and canonical zero registers; other calls retain interpretation.
The direct hook is explicitly anchored through the generated VU1 registration
table, preserving all 215 compiled VU1 programs. Private recordings remain
ignored by Git and are retained for reproducible builds.

Four planned 90-second Firefox/Linux control/candidate/candidate/control windows
reduce whole-browser CPU/frame from 24.702 to 23.905 ms, or 3.23%. Both candidate
samples are below both controls; control spread is 2.41%. All frame/audio gates
pass. This is one Linux AMD desktop workload, not M1 or universal FPS proof.
The change adds 19,320 raw / 6,162 gzip Wasm bytes. It passes 28 native checks,
2,048 native ASan/UBSan and Wasm state comparisons, 9,224 rejection cases and
two disabled-guard negative controls. A private counter proves 4,096 direct
selector/public-run calls actually enter the compiled block.

A further isolated compiler admits two acyclic, register-only branched VU0
routines. Native ASan/UBSan and SIMD/Asyncify Wasm match 6,144 complete states
and 27,660 selector rejections; branch/flag/end-delay oracles and 600 game
images/browser pass. Weighted kernels improve, but four full-game windows and
80 balanced two-second windows within one VM establish no CPU saving. The
single-VM check verifies both native paths with counters and includes every
window; its paired interval crosses zero. The prototype stays outside source
and is not published. Evidence: `qa/vu0-acyclic-2026-11-09`.

The indirect-callback integration is rejected: CPU increased 4.61% and one
interval reached 25.82 ms. A larger closed dispatcher also failed to establish
a CPU saving. All failures remain under `qa/vu0-programs-2026-11-09` in the
private workspace. An initial compressed-file attribution concern was corrected:
the server's existing timestamp guard served the correct raw candidate; HTTP
hashes prove that. Current browser checks also pin the actual fetched Wasm hash.

## Validation

The exact packaged document passed separate five-minute owner-private HTTPS
windows at 1280×800 DPR 1 on Linux, WebGPU explicitly enabled and profiling off.
Each began in a visually confirmed active race after ordinary card/menu startup
and continued through the natural results screen. Earlier five-minute windows
that stopped on instructions are retained as menu measurements and excluded
from this gameplay qualification. Frame/audio gates were not changed.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002426 | 59.999991 |
| Maximum interval | 20.050 ms | 18.620 ms |
| Missing/clipped stereo PCM frames | 0 / 0 | 0 / 0 |
| Terminal fetch failures | 0 | 0 |

Both heaps stayed at 268,435,456 bytes; source-clock, ownership and three-slot
gates passed. All 20 raw/gzip objects matched hashes before publication and after
deployment. Live HTML exactly matches the packaged document, with no injected
challenge workload. Anonymous access is blocked and `/disc.iso` returns 404.
Firefox's host cookie-domain notices are recorded separately from app errors.

Both browsers match 600 exact race images on the current C++ build and pass all
28 keyboard/virtual-controller checkpoints on the final player. A QA-only game build
with nonzero poisoned queues also matches 600 images/browser. The actual queue
passes 500,000 poisoned pipeline packets under ASan/UBSan and Wasm wake/event-loop
tests. Controlled notification interleavings reproduce old missed wakes and
reject broken variants; only waiters now clear waiting flags. Native runtime
regressions pass with VIF/GIF diagnostics enabled/disabled, covering padding CODE,
interrupts, unpacking, deferred PATH3, snapshots and reset. Earlier retained
renderer checks cover eleven modes/browser and cache collision/poison/guard cases.

## Limits and remaining work

The released audit removes production VU/IOP diagnostics and the unused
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

Two remaining hot command-preparation functions, GPU `emit_all` and
`queue_upload`, now omit Asyncify bookkeeping under the same synchronous
allocator/proxy contract. GPU submission, readback and renderer queue waits
remain instrumented. Four planned 90-second Chromium windows against version
91 reduced worker CPU from 16.345 to 16.001 ms/frame (2.11%, control spread 0.85%)
and whole-browser CPU from 22.429 to 22.048 ms/frame (1.70%, spread 1.19%). Both
candidate samples are below both controls and all frame/audio gates pass. This
is one Linux AMD desktop workload. Wasm is 6,059 raw / 2,267 gzip bytes smaller;
production SDK and helpers are unchanged. The final production Wasm exactly
matches the measured candidate.

Separate QA builds enter both real function scopes, catch four forced safe
suspension attempts and detect two disabled-guard negative controls per browser.
Native callbacks completed inside both scopes: Chrome 35/37 and Firefox 97/90,
with no unexpected suspension and 30 seconds of continued play. Positive waits
outside those scopes remain active. A real Wasm queue fixture also retains
timer progress while the browser/worker rendering runtime waits for work. This
instrumentation is excluded from production. Both browsers match 600 exact
images and pass all 28 keyboard/controller checkpoints on the candidate.

Four further planned 45-second whole-browser single-CPU stress windows all
fail the unchanged frame/audio gates. Mean displayed FPS is 44.731 control /
45.041 candidate (+0.69%, control spread 1.58%); missing PCM is 542,944 /
532,016 (-2.01%, spread 4.69%). These differences do not establish a pressure
or laptop audio improvement. All failures are retained in
`qa/renderer-preparation-2026-11-09`.

A pre-vertex private candidate failed its fixed-heap gate: its five-minute
Chrome window had no missing/clipped PCM and held 60.003 FPS, but its heap grew
from 256 MiB to 307.25 MiB. That failed result remains retained. A calibrated
named diagnostic did not reproduce growth during five minutes of private play;
its three native-worker growth hooks were verified on separate tiny memories.
The current smaller-queue release passes new planned five-minute private Chrome
and Firefox windows with fixed 256 MiB heaps. This does not identify the older
allocation or prove a leak was fixed. Evidence is retained under
`qa/runtime-diagnostics-2026-11-09` and `qa/runtime-allocation-2026-11-09`.

The reported laptop lag/garbled audio remains unresolved. Whole-browser CPU
contention reproduced audio starvation alongside slow simulation/rendering; the
current smaller build still starves at about 44 FPS when restricted to one VM
logical CPU. This is a stress case, not that laptop's measured behavior. The
reported target is an M1 MacBook Pro running current Firefox and macOS; exact
versions were not provided. No target-machine measurement is available here.
SIMD audio, bounds-first shader loading,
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

A subsequent fresh named profile matches 600 release images. Compute command
API calls are a small sampled cost (setBindGroup/setPipeline/dispatch total
70.074 ms in 30 seconds); separate wrapper-inclusive timing is 0.218 ms/frame.
No command-batching helper was adopted. A separate span diagnostic matches 600
images and finds only 13.67% of tile updates in full four-tile blocks, so no
wide-span SIMD path was added. An alternating VU branch-history prototype
matches 600 images/browser and 392 VU0/VU1 state/memory outcomes against the
unchanged scalar reference in three real Wasm variants. Four planned 90-second
windows all pass frame/audio checks, but worker/browser CPU falls only
0.27%/0.31%, within control spreads of 2.09%/1.81%; the prototype is not retained.
A subsequent selective-history prototype also passes 1,448 VU state/memory
outcomes per three real Wasm builds and 600 exact images/browser. Four 90-second
windows pass every frame/audio gate, but worker/browser CPU falls only
0.02%/0.17%, within control spreads of 0.33%/0.88%; it adds 1,216 raw Wasm bytes
and is rejected. Instrumented VU0 counts show 49.07% of instructions write VI
registers and 32.86% have delay-eligible writes; optimized LLVM still contains
history copies. Reduced source-level copying did not establish a CPU saving.

The apparent 3.6 MB saving from direct-object linking has a verified cause:
the linker selects the runtime's weak empty `register_generated_vu` instead of
the generated table, omitting its 215 compiled programs. Linker traces and
archive-extraction records reproduce both original binaries byte-for-byte;
the smaller build extracts no VU program objects. This loses acceleration and
is rejected. Symbol maps reorder executable indices and are used only with
their own emitted binaries. Evidence is in `qa/encoder-audit-2026-11-09` and
`qa/vu-history-2026-11-09`; that audit left version 92 unchanged.

The Wasm interpreter now uses the existing normalized four-lane arithmetic
for ADD/SUB/MUL/MADD/MSUB/MAX/MIN. Native arithmetic and conversion, clip and
outer-product cases keep their scalar rules. Four planned 90-second Chromium
control/candidate/candidate/control windows against version 92 reduce worker
CPU from 16.011 to 15.762 ms/frame (1.56%, control spread 1.04%) and whole-browser
CPU from 22.131 to 21.754 ms/frame (1.70%, spread 0.57%). Both candidates are below
both controls; all frame/audio gates pass. This is one Linux desktop workload.

The persistent fixture checks 106,496 whole interpreted instructions against
independent scalar arithmetic per three real Wasm configurations, including
raw denormals, signed zero, infinities/NaNs, masks, broadcasts and destination
aliasing. Existing VU worker states, exception recovery and asynchronous-import
rejection also pass. Separate QA checks cover 114,688 direct upper-operation
outcomes and 1,448 VU state/memory outcomes per configuration; a deliberately
broken SIMD ADD is rejected. Both final browsers match 600 exact race images
and pass 28 keyboard/controller checkpoints. All 27 native checks pass.

GPU file captures and shutdown counters are omitted from production Wasm.
Native/developer captures and basic optional debug timing remain. Six real-game
Chrome/Firefox modes verify ignored production capture settings, retained basic
timing and working developer output; the developer-only GPU change links to
exactly the old Wasm. A QA-only fflush export resolves buffered file tails and
is excluded from production. The cut saves 5,063 raw / 2,228 gzip bytes; its
0.13%/0.14% worker/browser CPU difference is within control variation and is
not a CPU gain. Combined with SIMD, the release is 9,411 raw / 2,614 gzip Wasm
bytes smaller than version 92 and exactly matches the combined prototype.

Four further planned 45-second single-CPU contention windows all fail. Mean
FPS is 44.669 control / 45.473 candidate (+1.80%, control spread 2.51%); missing
PCM is 545,280 / 516,256 (-5.32%, spread 7.45%). These do not establish a pressure
FPS or audio gain beyond control variation. The reported laptop issue remains
unresolved. Captures are retained in `qa/vu-vector-upper-2026-11-09` and
`qa/gpu-diagnostic-strip-2026-11-09`.

An initial passing private Chrome window is excluded from release qualification:
an unrelated expensive file comparison ran during its final minute. It was
stopped and the result retained. Exactly one replacement, with the same build
and gates, supplies the clean Chrome result in the table above. Firefox ran
separately; no competing builds, compression or GPU jobs ran during either
qualifying window.

A packed-vertex forwarding prototype passes 20,480 state/draw/generation/counter
comparisons in production and developer Wasm, retains general packed-readback
suspension, and matches 600 race images/browser. Four planned 90-second windows
pass frame/audio checks, but worker/browser CPU falls only 0.86%/0.85%, within
control spreads 1.10%/0.99%; it grows Wasm by 1,906 bytes and is rejected.
Frontend LLVM expands packed handling from 280 to 404 lines and inlines vertex
processing into the instrumented caller. That may bypass the separate vertex
Asyncify exemption; it is not a final-Wasm or root-cause proof. Evidence is in
`qa/packed-vertex-2026-11-09`.

The prepared Brotli release losslessly reduces ten startup runtime files from
7,316,350 gzip bytes to 5,844,588 Brotli bytes: 1,471,762 bytes (20.12%). Decoded
runtime and game-pack bytes are unchanged. Both native browsers decode all ten
Brotli responses to exact expected SHA-256 values. Packaging rejects stale or
corrupt encodings and pins raw/gzip/Brotli bytes in versioned dependency groups.
Normal full runtime GETs retain one object-store lookup. Existing URLs retain
their old layout; the first Brotli migration uses new URLs. This is a transfer
saving, not a measured startup-time, FPS or laptop-audio improvement.

The Sites gateway can transcode gzip requests, including identity fallback for
binary data. Publication verifies every stored object through the owner-private
verification route with no-transform/no-store, then checks exact decoded bytes
on negotiated responses. Brotli wire bytes also match the encoded SHA. All 30
objects pass. Original client encoding metadata is used when available. Initial
coded-wire verification failures and the exact Firefox host-cookie-notice
classification correction are retained; no frame/audio gates were relaxed.

Activation is held. The new staged Brotli document's five-minute Chromium run
averages 60.002400 FPS with zero missing/clipped PCM and a fixed 256 MiB heap,
but nine intervals reach 25.055–27.385 ms and fail the unchanged 25 ms gate.
Firefox passes 60.000115 FPS / 19.660 ms with zero missing/clipped PCM and the
same fixed heap. One planned subsequent Chromium control using the old gzip
document passes 60.002365 FPS / 22.965 ms. This single comparison does not identify
a cause or rule out regression. The failed Chromium capture is retained;
no unchanged-candidate repeat is used to obtain a pass. Activation remains held. Source `16217f18fd38a3f33d519e1164cf449c8f07019d`
and its frozen archive remain prepared. The live version 96 document is the
preceding exact player, still owner-private. Evidence and the next timing/GC
investigation are in `qa/runtime-brotli-2026-11-09`; the goal remains active.

A subsequent planned 300-second GC/callback diagnostic did not reproduce the
failure: maximum submission/page-callback/presenter-callback intervals were
19.985/19.920/19.915 ms, with zero missing/clipped PCM and no trace loss.
Separate paused explicit-GC calibration verified capture on all three distinct
realms. Maximum captured GC spans were 0.558/4.669/1.495 ms on the
page/runtime/presenter. This instrumented window cannot clear the prior failed
qualification or identify its cause. An initial marker setup blocked on a paused
native pthread; it was stopped and corrected to inspect JavaScript realms only.
No GC calls or presentation-clock changes were added to production.

The packed-vertex follow-up retained the existing synchronous vertex function
boundary with a production-Wasm noinline attribute. Its frontend packed-write
body falls from the previous prototype's 404 to 152 LLVM lines, and its Wasm is
844 raw bytes smaller than version 93. Production/developer Wasm each match
20,480 reference state/draw/generation outcomes; generic packed AD readback still
suspends and resumes. Nevertheless, four planned 90-second
control/candidate/candidate/control windows find mean worker/browser CPU cost
2.99%/2.33% higher, with inconsistent candidate results. All frame/audio gates
pass, but the prototype is rejected and no source change is adopted. Evidence
is in `qa/packed-vertex-boundary-2026-11-09`. Neither follow-up establishes a fix
for the reported laptop lag or audio.

A wake-counter prototype used sequentially consistent head/tail publication to
update progress tokens only for armed waiters, retaining unconditional explicit
wakes and waiter-owned flags. It passes 500,000 native ASan/UBSan pipeline
packets, 8,856 growth/wrap cases, 294 real Wasm cases, controlled early/late
producer/consumer interleavings and their four broken negative controls. Both
browsers match 600 images. Four planned 90-second ABBA windows pass frame/audio
gates, but worker/browser CPU reductions of 0.84%/0.99% remain within control
spreads of 1.84%/1.71%. Its one-byte raw Wasm cut is immaterial; it is rejected.
Evidence is in `qa/queue-wake-counter-2026-11-09`.

A separate instrumented capture records 17,755,040 VU0 writebacks: 66.33% write
all lanes, 24.13% only X, 9.47% XYZ and 0.07% only W; no VU1 interpreter writes
occur in that workload. A full-lane SIMD-store prototype retains scalar partial
writes and adds 18 raw Wasm bytes. It passes 106,496 arithmetic and 2,560
independent lower/upper alias, conversion and accumulator cases per three real
Wasm variants, plus worker-state, exception and suspension-guard checks. A
deliberately zeroed full store is rejected. Both browsers match 600 images.
Its four planned 90-second ABBA windows all pass frame/audio checks, but worker
CPU is 0.02% higher and browser CPU 0.30% lower, within control spreads of
0.63%/0.37%; it is rejected. Neither prototype is adopted or resampled to seek a
pass. `qa/vu-writeback-2026-11-09` retains the captures and a program-level VU0
compilation lead; unit-specific address/memory rules need explicit treatment
before any implementation. The laptop report remains unresolved.

ThinLTO, growable-buffer compatibility shims, adaptive decoded scratch,
early-clipping/partial-initialization and optional queue index/padding tuning
were rejected for inconsistent CPU gains or larger allocations/artifacts. One
clipping sample was flagged for overlapping compression and remains in evidence.
Disabling upload caching increased traffic about 75% (4.151 MB/frame). Earlier
smaller disc-cache/heap-growth candidates failed frame/audio gates; the 64 MiB
disc cache and geometric growth remain. The ring structure remains 320 bytes.

Bounded normal-play queue captures peaked at 7,813,472 render bytes and
3,805,008 VU bytes. These are not whole-game limits; on-demand growth preserves
the previous 32 MiB per-command capacity. Brotli activation is held as described above;
fewer redundant publication requests remain a candidate. ELF metadata stripping
saves only 66,156 raw / 2,495 gzip bytes and remains unpublished. The audit goal
stays open.

The pack is 2,107,113,488 bytes, 29.89% smaller than the original image. Opening
movies/padding are removed; all 157 retained files matched checksums. The player
retains its non-affiliation notice, minimal controls with D-pad beside joystick,
bounded portrait layout, safe rotation/input cancellation and bounded streaming
retries. See [building](building.md) and [validation](validation.md).
