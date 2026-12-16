# Source and attribution

[Home](README.md) · [Build guide](docs/building.md) · [License](LICENSE)

This project is an independent fan adaptation of Samir Nuri’s
[ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp). The starting point was a source
snapshot at
[commit 6526f48](https://github.com/snuri00/ps2-web-recomp/commit/6526f4803d98e10de50bea3af104a4d26e9df033).
The upstream Git history remains in that repository.

| Component                         | Origin                        | Terms                                         |
| --------------------------------- | ----------------------------- | --------------------------------------------- |
| Recompiler and runtime            | Samir Nuri, ps2-web-recomp    | [MIT license](LICENSE)                        |
| IPU variable-length coding tables | Jean-Philip Desjardins, Play! | [BSD 2-Clause notice](runtime/src/ipu/NOTICE) |

## Changes for SSX 3

- **Translation and runtime** support for the verified US executable, vector program discovery,
  startup skips and optional visual effects.
- **Browser playback** with WebGPU rendering, a separate presenter, stereo output, audio routing and
  reverb.
- **Player controls** for keyboards, gamepads and touch, with memory-card import, export and
  recovery.
- **Validation** for timing, shader output, audio continuity, input and storage.

## Distribution

This repository contains source and regression fixtures. Build game translations and assets locally
from your own disc. Game data, generated game code, memory cards and private hosting configuration
stay outside the repository.

The source license does not grant rights to SSX 3 or its assets. Electronic Arts and Sony have no
affiliation with this project and do not endorse it.
