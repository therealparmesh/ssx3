# Release status

[Home](../README.md) · [Build guide](building.md) · [Validation](validation.md) ·
[Earlier experiment log](https://github.com/therealparmesh/ssx3/blob/0cb7331922f05b3afcd6f11b777371028f56653d/docs/release-status.md)

## December 16, 2026 · Desktop WebGPU

**All six runs passed the 25 ms timing gate.** The same local player submitted 32,399 frames over
nine minutes. Each 90-second window included loading and automated play. Tests ran on Linux with a
Ryzen 7 8745HS and Radeon 780M, using Firefox 162.0 and Chromium 158.0.8127.107 with WebGPU enabled.

| Browser and course             | Logical CPUs | Submissions/s | 99th percentile | Longest gap |
| ------------------------------ | -----------: | ------------: | --------------: | ----------: |
| Firefox · Snow Jam · fresh     |           16 |        60.000 |        17.18 ms |    17.60 ms |
| Firefox · Snow Jam · returning |           16 |        60.000 |        17.18 ms |    19.16 ms |
| Firefox · Happiness · fresh    |           16 |        60.000 |        17.18 ms |    17.50 ms |
| Chromium · Snow Jam · fresh    |           16 |        59.997 |        17.46 ms |    19.46 ms |
| Firefox · Snow Jam · repeat    |           16 |        60.000 |        17.24 ms |    17.96 ms |
| Firefox · Snow Jam · stress    |            2 |        59.989 |        19.50 ms |    24.06 ms |

Firefox loopback matched all 21,601,280 stereo frames at a fixed offset per recording. Chromium
audio checks end at the worklet. Neither browser reported an underrun or image replacement.

The stress test alone pinned the browser and driver to logical CPUs 0 and 1, one thread on each of
two physical cores. The player imposes no CPU limit. The stress result leaves 0.94 ms of margin.
Broader hardware coverage remains open.

### Returning Firefox and the 31.90 ms gap

The earlier Snow Jam trace sampled an empty queue just before a late refresh during loading. A first
revision waited for the queue to empty before checking for a completed GPU readback. It passed
ordinary playback but an instrumented replay recorded a 31.18 ms gap at 2.93 seconds.

The renderer now checks while one or zero images remain. Between render batches it can hand off a
completed readback before the next game frame, without waiting on the GPU or advancing emulation.
The GPU fixture verifies order, field mode and single consumption. A separate instrumented two-CPU
trial recorded a 29.06 ms gap and 512 silent stereo frames in loopback despite no worklet shortage.
The final uninstrumented stress test passed. These observations cannot isolate a single cause for
every delay.

## Renderer changes

The renderer writes primitives directly into the submission arena. An intervening uncached texture
upload moves the unfinished batch into temporary storage to keep its records contiguous. A separate
45-second Firefox Snow Jam trace counted 49,983,378 direct records and 119,167 records in
interrupted batches. After accounting for 72,742 records copied out of the arena, this avoided
101.54 MiB/s of CPU copying. The figure excludes GPU transfers and does not establish a frame rate
improvement.

The address lookup table shrank from 208,896 entries to 204. All 835,584 instruction slots were
checked. Lower dispatch counts did not establish a throughput gain. The split player reserves 4,864
audio frames, including two extra 128-frame blocks to cover scheduling delays.

## Previous two-CPU results

Each count below records intervals above 25 ms in a 90-second run. The first three columns after the
build name are Firefox. Chromium used a fresh Snow Jam profile. The earlier unrestricted comparison
recorded one late interval in returning Firefox and zero in the other three runs.

| Build                           | Fresh Snow Jam | Returning Snow Jam | Happiness | Chromium | Longest gap |
| ------------------------------- | -------------: | -----------------: | --------: | -------: | ----------: |
| Geometry upload                 |              1 |                  2 |         1 |        0 |    27.00 ms |
| Presenter wake-up               |              2 |                  1 |         1 |        2 |    35.79 ms |
| Dispatch index                  |              0 |                  0 |         3 |        5 |    51.83 ms |
| CPU translation                 |              1 |                  1 |         0 |        2 |    32.36 ms |
| Frame throughput and delivery   |              5 |                  1 |         2 |        1 |     32.4 ms |
| WebGPU command encoding         |              1 |                  0 |         1 |        2 |    32.82 ms |
| Compact geometry                |              4 |                  2 |         3 |        3 |     43.9 ms |
| Vector interpreter              |              2 |                  0 |         1 |        0 |    31.74 ms |
| Packet scanner and presentation |              3 |                  0 |         1 |        0 |     34.8 ms |
| Cache and audio changes         |              1 |                  2 |         0 |        1 |    34.24 ms |
| Initial run                     |              1 |                  3 |         0 |        1 |    30.75 ms |

Earlier failures included a 512-frame playback offset change and a separate loss of 128 audio frames
with three image replacements. Expanding the frame pool, widening the late-frame window, changing
read concurrency and batching Firefox wake-ups all left missed deadlines or audio regressions. Keep
the original limits when comparing new builds.

## Coverage and open issues

- All 35 native checks and 27 JavaScript checks passed. Both browsers passed 15 presenter checks and
  all 13 WebGPU fixture cases, including read failure and device loss. Recovery can still interrupt
  video.
- Earlier tests covered simulated controllers, rotation and touch. Physical Bluetooth controllers
  and the reported iPhone 14 tab restart remain unverified.
- These timings cover two courses. A full career, other hardware and the hosted build require
  separate validation.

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
