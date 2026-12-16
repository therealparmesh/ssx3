# Release status

[Home](../README.md) · [Build guide](building.md) · [Validation](validation.md) ·
[Full experiment log](https://github.com/therealparmesh/ssx3/blob/0cb7331922f05b3afcd6f11b777371028f56653d/docs/release-status.md)

**December 15, 2026 ·
[WebGPU candidate 0cb7331](https://github.com/therealparmesh/ssx3/commit/0cb7331922f05b3afcd6f11b777371028f56653d)
· Qualification open**

Firefox completed three 90-second runs at 60 submissions per second on two physical cores with four
hardware threads. Restricting the same machine to two hardware threads exposed late frames and a
short audio interruption. The stricter configuration remains a release blocker.

## Desktop results

The tests used Linux, a Radeon 780M, Firefox 162 and Chromium 158. The
[test browsers explicitly enabled WebGPU](validation.md#browser-setup). Fresh profiles without those
overrides failed to start the player on this host. Each run included loading and automated play.

### Two cores with four hardware threads

| Firefox course | Submissions/s | 99th percentile | Longest gap | Gaps over 25 ms | Missing stereo frames |
| -------------- | ------------: | --------------: | ----------: | --------------: | --------------------: |
| Snow Jam       |        60.000 |        17.68 ms |    20.58 ms |               0 |                     0 |
| Metro-City     |        60.000 |        17.66 ms |    20.56 ms |               0 |                     0 |
| Happiness      |        60.000 |        17.86 ms |    21.18 ms |               0 |                     0 |

With CPU affinity set to 0, 1, 8 and 9, the browser submitted **16,200 frames** across three runs.
The Firefox output captured through PipeWire matched all **12,960,768 stereo frames**.

### Two cores with two hardware threads

| Browser and course             | Submissions/s | 99th percentile | Longest gap | Gaps over 25 ms | Missing stereo frames |
| ------------------------------ | ------------: | --------------: | ----------: | --------------: | --------------------: |
| Firefox · Snow Jam · fresh     |        59.966 |        19.24 ms |    33.54 ms |               3 |                   256 |
| Firefox · Snow Jam · returning |        60.000 |        20.62 ms |    25.52 ms |               2 |                     0 |
| Firefox · Happiness · fresh    |        60.000 |        20.84 ms |    28.44 ms |               3 |                     0 |
| Chromium · Snow Jam · fresh    |        59.998 |        19.01 ms |    33.49 ms |               1 |                     0 |

With CPU affinity set to 0 and 1, the fresh Firefox Snow Jam run drained its queue between 60.00 and
60.17 seconds. The audio interruption lasted **5.33 ms**. In the returning profile and on Happiness,
the last refresh before each late submission had at least two images queued.

Moving the test driver to CPUs 4 and 5 left three Firefox gaps during loading. The longest was 31.66
ms. One included 11.22 ms inside GPU submission. All 4,320,256 captured stereo frames matched in
that run. Chromium audio measurements end at the worklet.

## What changed

- **Firefox workers.** The default player runs VU1 on the emulation thread. This removes a second
  packet stream, a 16 MiB queue and a 16 MiB worker stack. Sampled emulation CPU time fell from
  58.98 to 49.52 seconds across two comparable 90-second runs. This measurement excludes the
  renderer and browser.
- **Graphics.** The rasterizer reuses primitive bounds, rejects fully clipped triangles earlier and
  avoids division at the native tile stride.
- **Memory.** The starting Wasm heap remains 256 MiB. Longer runs and graphics recovery can grow it.
  Removing allocations inside that reservation does not imply an equivalent reduction in resident
  memory.

A fourth buffered image still left two late submissions with the queue full. Capping parallel reads,
batching Firefox wakeups and removing the secondary wake also missed deadlines. The
[experiment log](https://github.com/therealparmesh/ssx3/blob/0cb7331922f05b3afcd6f11b777371028f56653d/docs/release-status.md)
retains those trials and the older course matrix.

## Coverage and open issues

| Area     | Evidence                                                          | Remaining limit                                                                                  |
| -------- | ----------------------------------------------------------------- | ------------------------------------------------------------------------------------------------ |
| Runtime  | 34 native checks passed                                           | Generated code and game data require a separate build                                            |
| Graphics | 13 GPU modes per browser, including compute loss and failed reads | Video can freeze during device recovery. The spontaneous reset remains unexplained.              |
| Input    | 31 simulated controller checkpoints per browser                   | Bluetooth latency and physical controller compatibility remain unverified                        |
| Mobile   | Automated touch and rotation fixtures                             | The reported iPhone 14 tab restart during touch play remains unverified                          |
| Courses  | Three timed Firefox courses on this candidate                     | Earlier checks of 19 additional events covered partial runs. A complete career remains untested. |

## Release criteria

Apply these criteria to every [timed window](validation.md#performance). Retain failures even when a
subsequent run passes.

- At least 59 successful GPU submissions per second and no gap above 25 ms.
- No missing or clipped audio frames, with agreement between the audio source and playback clocks.
- Stable Wasm heap and correct frame ownership, with no replacements or application and disc errors.
- Verified save, resume, reconnect and recovery behavior on the candidate build.

GPU submissions measure delivery to the browser graphics queue. They cannot establish physical
screen timing, speaker output or performance on other devices.

## Private deployment baseline

Version 97 was the last recorded private deployment before this candidate. Its identifiers are
preserved for comparison. Verify every [hosted object](validation.md#private-host-checks) again
after an update.

| Artifact         | Identifier                                                         |
| ---------------- | ------------------------------------------------------------------ |
| Runtime revision | `7711e041bb1ee63c932492bcded49c14f51f90c0`                         |
| Site revision    | `bb2245bdb4cd6d8cf1b77c32b33130fd32a687ba`                         |
| Wasm SHA-256     | `6c5fd9023164be27744912a2760ed75cd5db1e651bcb3478a78c00df14de396f` |
| Pack SHA-256     | `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038` |

The compact pack contains 2,107,113,488 bytes. All 157 retained files matched the original
checksums. The pack, generated runtime and memory cards remain private.
