# Release status

The current private deployment is version 78. The browser release uses WebGPU,
WebAssembly workers and a 64 ms audio reserve. Native apps and WebGL experiments
are parked on separate branches and are not browser-release requirements.

## Prior performance qualification

The November 6 release passed separate five-minute Snow Jam race/results windows
at 1280×800, DPR 1 and 60 Hz on Linux desktop:

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions per second | 60.002589 | 60.000071 |
| Maximum submission interval | 19.430 ms | 18.720 ms |
| Missing stereo PCM frames | 0 | 0 |
| Keyboard/standard-gamepad checkpoints | 27 passed | 27 passed |

Both retained a stable Wasm heap and three-image presentation pool, with no
ownership errors. Gamepad automation uses simulated standard controller
snapshots through the native worker exports. These results do not establish
physical-controller compatibility, mobile-device performance, physical display
scanout timing or complete campaign coverage.

Runtime source: `9f7ac3441756a03ec0745648c9b1ad637cf9231e`.
Wasm SHA-256: `5c55f82db79b24c67d07f28a09f044d823be1fdb926a70db34deec7c01a74c47`.

## Compact private release

The November 7 release hosts the compiled runtime and a 2,107,113,488-byte
compact asset pack instead of the 3,005,415,424-byte ISO (29.89% smaller). The
original hosted ISO has been deleted; `/disc.iso` returns 404. Opening logos,
opening movies, padding and the full-intro option are removed. All 157 retained
files independently matched their original full-file checksums.

Private delivery checks passed for all 20 raw/compressed runtime objects, 71
sampled logical data ranges, isolation headers, anonymous-access rejection and
one player document across desktop/mobile user agents. Immutable release identity
now includes compressed bytes too, preventing gzip rebuilds from reusing a
mismatched manifest. Legacy host player variants and ISO upload tooling are gone.

Local Chrome/Firefox standard-gamepad checks passed. The private deployed player
also completed 27 controller checkpoints per browser. Firefox reported ten
Cloudflare cookie-domain notifications, recorded separately from application
errors; its original strict diagnostic failure is retained. An ordinary-menu local
Snow Jam smoke reached 95% without application errors. These are functional
checks, not a new frame-rate or audio-consumption qualification. The unchanged
Wasm checksum above retains its prior performance evidence; end-to-end timing
against compact hosted assets still needs qualification.

Site source: `22994eeda9b01759f345d58f7218d020bf5b3f1f`.
Runtime release: `e104c8f4a69da6b88f69745b0fbfc9a632f703ed587afbd04b3de1fce74767b7`.
Asset pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

## Player layout and startup

Version 78 adds a compact start/pause panel, keyboard-ready Play button,
controller connection feedback, safe-area toolbar padding and scrollable Options.
The Chromium touch check passes 11 cases from 320×568 through 768×1024, including
actual touch scrolling, rotation while Cross is held, touch cancellation and no
unchanged-controller DOM writes. Chrome and Firefox each pass 27 local controller
checks. These use emulated input on desktop, not physical devices.

Player HTML now loads directly from the deployment without the previous 21
object-store HEAD checks. `/health` separately checks all current objects;
storage exceptions return 503 with Retry-After. This removes a storage failure
path from page delivery. The original private Chrome startup HTTP 500 was not
captured with enough detail to establish its source and remains recorded.

## Work in progress

The version 78 five-minute hosted Chrome gate failed: 59.9023 GPU submissions/s,
66.565 ms maximum gap, 33 gaps above 25 ms and 22,944 missing stereo PCM frames
(0.478 seconds). Source-clock alignment, the 322,174,976-byte Wasm heap, three-image
pool and ownership checks remained valid. The failed run is retained. Most gaps
coincided with rising host CPU pressure; that is correlation, not a proven cause.
Producer/network/UI/scheduler profiling is the next step; thresholds are unchanged.
The new full-window Firefox qualification has not run yet. Earlier qualification
above applies to the same Wasm binary and does not replace this failed gate. The first local Firefox layout run failed while compressed
assets were being regenerated; the unchanged stable build passed the follow-up.
The original generic failure is retained, with improved harness diagnostics.

See [building](building.md) and [validation](validation.md) for reproducible
commands. No GitHub CI is required or triggered by this workflow.
