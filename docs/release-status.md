# Release status

The current private deployment is version 74. The browser release uses WebGPU,
WebAssembly workers and a 64 ms audio reserve. Native apps and WebGL experiments
are parked on separate branches and are not browser-release requirements.

## Verified deployment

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

## Work in progress

The next private release removes the full-intro option and replaces the hosted
ISO with a compact asset pack. The pack builder removes dedicated padding,
opening logos and opening movies, while retaining gameplay assets and logical
data addresses. The local streaming path, Chrome/Firefox controller checks and
ordinary-menu Snow Jam startup pass. Private hosting integration and a new
performance qualification are still outstanding; the pack is not deployed.

Presentation, controller feedback and portrait/landscape transitions are also
being reviewed. Earlier release logs and rejected experiments remain in Git
history; they are not instructions for the current player.

See [building](building.md) and [validation](validation.md) for reproducible
commands. No GitHub CI is required or triggered by this workflow.
