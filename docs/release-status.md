# Release status

The current private deployment is version 77. The browser release uses WebGPU,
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

Site source: `b8ae424d9793e71dcbd0a5ca3575335a97948a73`.
Runtime release: `778f2e6b3f49999956e1e0c743bb13f30a3da07a3826ee424f24c796b580ace3`.
Asset pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

## Work in progress

One private Chrome cold start timed out after an HTTP 500. A subsequent
network-instrumented run passed all 27 controller checks without HTTP error
responses or application errors. The initial failure remains unexplained, so
startup reliability is still open.

Presentation, controller feedback and portrait/landscape transitions are also
being reviewed. Earlier release logs and rejected experiments remain in Git
history; they are not instructions for the current player.

See [building](building.md) and [validation](validation.md) for reproducible
commands. No GitHub CI is required or triggered by this workflow.
