# Release status

## Readiness and known failures

Production readiness remains unqualified. The two-core Linux race opening still
exhausts the Firefox audio buffer. Mac-specific qualification is out of scope.

The iPhone 14 Firefox report of slow play and tab restarts with touch controls is
unverified. Physical phone testing was waived. Keyboard and virtual-controller
checks do not qualify physical controllers, Bluetooth latency, hardware audio
or display delivery, phone stability, or a complete campaign.

## Deployment and local source

The last recorded owner-private deployment is version 97, using the WebGPU game
worker and separate presentation worker. Later local audit changes remain
unpublished. Native applications are parked; WebGL is abandoned and is not a
fallback. Brotli activation remains held after failed Chromium timing checks.
No GitHub CI was run or triggered during this audit.

Recorded version 97 identities:

- Runtime source: `7711e041bb1ee63c932492bcded49c14f51f90c0`.
- Site source: `bb2245bdb4cd6d8cf1b77c32b33130fd32a687ba`.
- Wasm SHA-256: `6c5fd9023164be27744912a2760ed75cd5db1e651bcb3478a78c00df14de396f`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

The compact pack is 2,107,113,488 bytes. Opening movies and padding were removed;
all 157 retained files matched their input checksums. Game data and generated
game binaries stay private. The site retains authentication and its
non-affiliation notice; that notice does not grant rights to game assets.

## Retained optimizations and constraints

- Upload caching uses 4 MiB each on CPU/GPU instead of 16 MiB each. Exact payload
  comparisons, initialized guard words, eviction rules and uncached fallback
  remain. Allocation reductions are not claims about process/GPU resident memory.
- Browser command rings start at 16 MiB each and can grow to their previous
  32 MiB maximum. Held pointers, wrap padding and wake publication must remain
  correct. Small race captures are not whole-game capacity limits.
- The disc cache remains 64 MiB. Bounded desktop runs hold a 256 MiB Wasm heap;
  that observation does not bound memory on every device or throughout the game.
- ELF segments load directly into guest RAM. Checked binary file I/O, released
  preload references, explicit GPU-buffer destruction and omitted production
  diagnostics remove temporary storage or code while retaining developer tools.
- Swizzle upload tables are built in one allocation with identical pixel-address
  words. This startup cleanup does not establish a sustained FPS gain.
- Production Web builds omit machine-snapshot loading/saving. Native and
  developer builds retain it; career memory-card saves remain. The verified cut
  is 316,275 raw Wasm bytes and 38,516 gzip bytes, without an established FPS gain.
- Production Web builds also omit the remaining PATH3, DMA-interrupt,
  memory-card and IPU trace switches. Native/developer object code is identical;
  the verified cut is 1,231 raw Wasm bytes and 272 gzip bytes. This is code cleanup,
  not an established playback or M1 improvement.
- Production Web builds omit IPU statistics counters and their printer; native
  and developer objects remain identical. This removes 2,159 raw Wasm bytes
  and 269 gzip bytes without an established playback improvement.
- Upper-instruction decode caches omit an unused lower-word key, freeing 16 KiB
  within the existing Wasm memory reservation. Lower words still execute afresh;
  full-code compiled-program validation remains. No FPS gain is established.
- Normalized SIMD VU arithmetic, guarded register-only VU0 compilation and
  synchronous Asyncify exemptions are retained. GPU submission/readback and
  renderer waits still suspend. Exempt preparation paths must reject attempted
  suspension before unwind, including through allocator/proxy callbacks.
- Preserve all 215 compiled VU1 registrations. The apparent direct-object-link
  size saving actually selected an empty weak registration table and lost them.
  Symbol names are valid only for their verified emitted Wasm bytes.
- Preserve PS2 floating-point, alias routing, VU code-cache invalidation, save
  layouts and cache-collision behavior. Smaller code alone cannot justify losing
  acceleration or changing these rules.

## Local WebGPU playback at f8b9b4f

The worker streams Wasm without a compiled-code cache URL on Chromium. The split
presenter targets 96 ms of audio, adding up to 32 ms of latency. Native resolution
on a 960 × 599 CSS canvas at DPR 2 now draws 960 × 599 instead of 1920 × 1198.
Explicit 2× and 3× resolution settings retain their output sizing. Firefox can
submit one prepared frame when a 60 Hz refresh arrives late. The next real
refresh must arrive before another timer can submit.

Firefox now creates its two game threads after the runtime script import
returns. The rebuilt player reached Play in 0.77–1.10 s on 12/12 fresh local
Firefox launches. An earlier build timed out on two of ten launches. The
local server now reuses HTTP connections across asset ranges.

The presenter now reads shared Wasm vectors directly. At 512 × 448 this
removes a 917,504-byte copy per submission (55 MB/s at 60 Hz). In instrumented
two-core runs, mean time inside the handoff fell from 56 to 4 µs in Chromium
and 155 to 77 µs in Firefox. These measurements cover the handoff only.

The 90-second Snow Jam runs below include steering, jump and boost. The menu
script used one fewer confirm press than the earlier audit, exposing a busier
race opening. All runs used a Linux Radeon 780M with CPU affinity limits,
held a 256 MiB Wasm heap and reported no clipped PCM, replacements or read
failures. Wasm SHA-256 was `1f92a302f00d17d373748b5fffb9b7258b80bd65b0fe758860aaa702fce5fc9a`.

| Browser | Cores | Submissions/s | Max gap | Over 25 ms | Missing PCM frames | Sync passed |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Firefox 162 | 2 | 59.82 | 38.66 ms | 16 | 12,416 | 2/45 |
| Firefox 162 | 3 | 60.00 | 21.44 ms | 0 | 0 | 45/45 |
| Chromium 158 | 3 | 60.01 | 24.65 ms | 0 | 0 | 46/46 |

The three-core Firefox PipeWire capture matched all 4,319,744 stereo frames
from the worklet after aligning the stream offset. Two-core Firefox exhausted
its audio queue in the first three seconds. The two-core loopback offset also
shifted by 512 samples, so a fixed-offset audio comparison failed.
During that opening, the browser used nearly all available CPU time. Serializing VU execution and increasing
the GPU batch limit to 256 each failed to prevent audio shortages.

Two-core Chromium also missed the gap limit on the progressive-frame prototype
(56.30 ms, three images ready). Earlier scheduler traces recorded the presenter
waiting 30.1 ms for CPU during a 46.04 ms gap. A timer fallback still reached
46.63 ms and was discarded.

After these measurements, the worker was changed to neutralize both pads
after the guest stops and before announcing a pause. Two Chromium runs passed
all 14 touch and layout checks. Both browsers passed 28 controller checks
including immediate neutral input while hidden and held input on resume.

## Validation and interpretation

Use [building](building.md) and [validation](validation.md) for reproducible local
commands. Current native coverage has 32 checks. Recent renderer checks exercise
10 fixture modes and 600 exact native reference images per browser, including
negative shader/decode and failed-readback cases. Controller checks cover 28
keyboard/virtual-controller checkpoints per browser; they are separate from
physical-device qualification.

The tested Linux browsers explicitly enable WebGPU: Firefox 162 uses
`dom.webgpu.enabled=true`; Chromium 158 uses
`--enable-unsafe-webgpu --enable-features=Vulkan`. Those results do not establish
stock-browser compatibility on other platforms.

Release timing gates remain at least 59 successful GPU submissions/s, no interval
above 25 ms, zero counted missing/clipped PCM, source-clock agreement, stable heap,
correct slot ownership, and no application/disc failures. These counters do not
measure physical scanout or audible output. Keep profiling off and competing
build/compression/GPU jobs stopped during timing; retain failed windows and
predeclare comparisons instead of repeating unchanged candidates to seek a pass.

Private publication additionally requires authentication on every asset,
COOP/COEP, MIME/range checks, raw/compressed hashes and exact packaged HTML.
Inherited passing results do not qualify a changed renderer or game-data pack.

## Experiments not adopted

Bounds-first shader setup loading, extra format pipelines, direct presentation,
SIMD audio, VU history/writeback changes, ThinLTO, growable-buffer shims, smaller
disc caches and several early-presentation/wake changes did not establish a
sufficient benefit or failed qualification. Disabling upload caching increased
traffic. Recent rejected or held candidates also include typed primitive records, in-place
parameter construction and removal of the duplicate primitive-bounds buffer. Check their original evidence before retrying a design.

Earlier experiment narratives and deployment measurements remain in Git history;
private captures are retained outside the source checkout. They are historical
evidence, not a substitute for qualifying the exact current build. The performance
audit remains open.
