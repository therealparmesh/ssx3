# Release status

The owner-private site is version 88. It hosts the WebGPU/WebAssembly worker
player and compact game assets. Native applications and WebGL remain parked.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `be5ed9dcfa4ac19dc9e34fce88d79defd739e904`.
- Site source: `e3c05d28abf380d75be7dfa86835c06d04e18367`.
- Runtime release: `66068c701a9239609da7071dd521d259739862c1f0a1c460264c3a146498263e`.
- Wasm SHA-256: `1888a75fa495606168b6e932bba4b868781fd5814885f8dcd4c37e742ca99fce`.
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

The final queue build matched all 600 successive native race images from the
frozen control in each browser. The renderer setup change also passed eleven
Chrome/Firefox modes covering ordered exact pixels, doubled scale,
staged uploads, varying decoded textures, full decode capacity and fallback,
profiling, intentional shader faults and failed-readback recovery. Each browser
also passed 28 synthetic keyboard/controller checkpoints. The actual cache
functions passed poisoned-storage, collision, guard, wrap and pinned-entry checks
under ASan/UBSan and native CTest.

The version 88 candidate passed separate five-minute owner-private HTTPS
race/results windows at 1280×800, DPR 1 on Linux with WebGPU explicitly enabled.
The normal card/menu/startup path was used; profiling was disabled. Before
deployment, the exact packaged root document was staged against authenticated
hosted assets; after deployment, the live document and all assets were verified.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002528 | 60.000051 |
| Maximum interval | 19.385 ms | 18.240 ms |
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
saving; its extra WebGPU shims were reverted.

An early-clipping/selective-record-initialization experiment was also rejected.
It avoided attribute construction for about 4,666 clipped triangles/frame and
passed 98,304 full-record reference comparisons, eleven renderer modes/browser
and 600 exact race images/browser. Six 90-second desktop windows passed their
frame/audio gates, but runtime-worker CPU/frame improved only 0.22% on average,
within control variation; the clean validation pair was slightly slower. One
candidate sample is explicitly flagged for concurrent compression analysis and
remains in the evidence. The original source and build were restored. These
passing windows do not resolve earlier intermittent presentation/audio failures.

A named diagnostic profile identifies vertex processing, batch emission, GIF
parsing, VIF/VU execution and queue submission as useful CPU targets. Large futex
samples are blocked wall time, not busy CPU. The test used an AMD RDNA 3 adapter
and a stable 1280×800 viewport; it does not describe iPhone performance.

The release reuses setup identity until state changes,
retaining the byte comparison after a rewrite. A temporary diagnostic counted
10,099,722 avoided comparisons out of 10,682,537 eligible draws across 601 frames
(94.54%, about 16,805 avoided 100-byte comparisons/frame). Production browser
builds also omit GS register counters and optional GS tracing; native and browser
developer builds retain those diagnostics. Wasm shrank 2,422 bytes raw / 722 bytes
gzip. Temporary measurement counters are absent from the release.

All 600 native race images matched the release. The actual setup-selection block
passed 200,004 reference comparisons under ASan/UBSan, including flushes, equal
rewrites, all setup words and identities above 32 bits. Both deliberately broken
identity variants failed. Eleven renderer modes passed in each desktop browser.

Four preplanned 90-second Chromium diagnostic windows used candidate/control/
control/candidate order. Mean CPU/frame fell 0.86%, within the control's 2.76%
sample spread, so no whole-browser CPU or FPS gain is claimed. One control window
had 832 missing stereo PCM frames. Maximum presentation gaps were 19.855, 26.690,
33.880 and 31.570 ms respectively; three windows failed the unchanged 25 ms gate.
These failures remain in the evidence. A subsequent phase-timing capture had no
visible long gaps. A longer control capture reproduced fifteen 26–29 ms gaps:
each display callback arrived late with three frames already queued, and its
GPU submission followed within 0.7 ms. Maximum callback work was 2.59 ms and
native read mapping stayed below 22.84 ms. This locates those gaps before the
presentation callback, without identifying why delivery was delayed. Both
browsers passed all 28 synthetic keyboard/controller checks on the candidate.
The setup change is included in version 88. Its later passing qualification does
not resolve or erase these earlier control/candidate failures.

The unchanged presenter, supplied with synthetic pixels and no game, Wasm,
audio or disc workload, reproduced seven long gaps over three minutes (maximum
27.055 ms). No callback found an empty queue; maximum callback work was 1.225 ms.
A separate 90-second bare main/worker animation-loop capture, with no GPU API
calls, stayed below 19.13 ms. These isolation tests narrow the investigation but
do not establish a browser/GPU root cause or explain the control audio underrun.

The release reads ELF segments directly into guest RAM after
validating the headers, file spans and RAM bounds. It removes the full-file
vector and its growth allocations. With the actual SSX 3 executable, an isolated
Wasm allocation audit counted peak temporary C++ allocations falling from
6,295,552 to 4,096 bytes: exactly 6 MiB removed and 24 allocations reduced to one.
The complete 32 MiB loaded RAM, entry and watch notifications match the original
loader. These counters exclude preloaded input, static guest RAM and underlying
malloc allocations; they do not measure process RSS or gameplay FPS. The extra
bounds/read code costs 1,065 compressed bytes across Wasm and JavaScript.

The linked native loader test and ASan/UBSan checks pass eight valid layouts,
28 malformed files and a missing file, including overlapping segments, BSS and
address aliases. The old loader and a deliberately broken BSS variant fail the
tests. Firefox normal-boot captures match all 600 images. Chrome's first control
differs on 17 early transitions; another unchanged control produces the same
variation and matches all 600 candidate images. All captures are retained.
Separate one-minute normal card/menu/race windows pass the existing frame/audio
gates in both browsers: Chrome's maximum gap is 21.815 ms, Firefox's 19.360 ms,
with zero missing PCM frames. Prior timing/audio failures remain unresolved;
these early one-minute windows were diagnostic. The version 88 qualification
above used the final build, including the queue fix.

The release fixes a missed-notification race in both queues. A notifier used
to clear a waiting flag, allowing an old notification to disarm a newer wait.
The next publication could then leave that waiter asleep despite available work
or space. Only the waiter now clears its flag; progress counters and predicate
rechecks remain. Controlled actual-code tests reproduce both consumer and
producer failures in the old implementation. Four early/late interleavings pass
in the fix; deliberately clearing flags or dropping counters fails the tests.
The native/sanitized two-ring pipeline passes 500,000 packets, actual Wasm wake
and event-loop tests pass, and the final build matches 600 race images and all
28 input checkpoints in each browser. Extra indexing/padding tuning was removed
after four CPU windows showed savings within control variation. No CPU/FPS
speedup is claimed for the retained correctness fix. The ring structure remains
320 bytes; optional index caches and extra cache-line padding were removed.

Two 32 MiB queue buffers remain allocated. In ordinary boot/menu/race diagnostics,
the render queue peaked at 7,813,472 bytes and VU at 3,805,008 bytes. These are
producer-side upper bounds from bounded captures, not whole-game capacity limits.
An unpublished candidate omits the initial clear of all 64 MiB. Two Chromium
baseline boots spent 24.159 and 24.510 ms in those allocations; a separate clean
candidate boot spent 0.015 ms. An earlier candidate startup briefly overlapped
another test build and is retained separately. These are allocation timings,
not an end-to-end load-time, process-RSS or gameplay-FPS improvement.

The actual queue passes 500,000 poisoned-storage pipeline packets under
ASan/UBSan, and the Wasm wake/event-loop tests pass. A separate QA-only game
build filled both buffers with nonzero poison; all 600 race images matched the
control in each desktop browser. A native probe inspected all 64 MiB and
confirmed that the old allocation overwrites poison with zero while the new
allocation preserves it. Both instrumented 90-second normal-menu/race captures
passed the existing timing/audio gates; the final production link and private
release qualification remain pending. Capacity and Wasm heap size are unchanged.

An unpublished change removes optional VIF/GIF diagnostic updates and reporting
from production Wasm. Native and developer builds retain them. One fixed race
capture counted about 33,974 EE-side VIF updates/frame, including 21,637 padding
NOPs, and 2,434 GIF tag updates/frame. The production VIF counter array is omitted
(2 KiB); the 128-byte GIF counter field remains in the save-state layout. Existing
runtime regressions pass with the actual VIF/GIF sources compiled in native,
production-guard and developer-guard modes, including padding CODE, interrupts,
unpacking, deferred PATH3, snapshots and reset. Diagnostics log only in native
and developer variants. Both browsers match 600 exact race images and pass all
28 keyboard/controller checkpoints on the final candidate.

Four planned 90-second Chromium windows used control/candidate/candidate/control
order, with tracing stopped before measurement. Game runtime plus two Wasm
pthread workers averaged 17.508 versus 17.280 CPU ms/emulated frame, a 1.30%
reduction; both candidate samples were below both controls. Control spread was
0.81%. Whole-browser mean CPU fell 0.87%, within its 1.07% control spread, so no
whole-browser CPU or FPS gain is claimed. All four unchanged timing/audio gates
passed (maximum intervals 20.055, 18.060, 19.360, 18.415 ms; zero missing PCM).
These bounded results describe one Linux AMD desktop, not mobile performance.

Shared runtime file caching also requires measurement and correctness checks:
currently, changing one file changes the release URL of unchanged files too.
ELF metadata stripping preserves loaded bytes and entry but saves only 2,495 gzip
bytes (66,156 raw); it remains unpublished. The audit goal stays open.
See [building](building.md) and [validation](validation.md) for local commands.
