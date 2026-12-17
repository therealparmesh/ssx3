![SSX 3 · Browser edition](docs/images/ridgeline.svg)

# SSX 3 for the web

Play the US PlayStation 2 release of SSX 3 in a browser with WebGPU graphics, stereo audio and local
memory cards. Build the player on Linux from your own disc image.

[Build guide](docs/building.md) · [Controls and saves](docs/playing.md) ·
[Performance](docs/release-status.md) · [Testing](docs/validation.md) · [Credits](UPSTREAM.md)

> **Unofficial fan project.** Independent of Electronic Arts and Sony. Neither company sponsors or
> endorses this project. This repository contains source and tests only. Keep your game files and
> generated builds private.

## First run

1. Install the [build prerequisites](docs/building.md#prerequisites) and locate your US disc image
   (`SLUS_207.72`).
2. From the repository root, build the player and start the local server.

   ```sh
   bash scripts/build_ssx3.sh "/absolute/path/to/SSX 3 (USA).iso"
   bash scripts/play_ssx3.sh
   ```

3. Open [the local player](http://127.0.0.1:8620/). Click **Play SSX 3** to enable audio, then press
   **Enter** at the title screen.

The first build translates the game and discovers code paths. For later sessions, run just
`bash scripts/play_ssx3.sh`. The player needs hardware WebGPU, worker support and cross-origin
isolation. [Troubleshoot startup](docs/playing.md#troubleshooting).

## On the mountain

| Action        | Keyboard                 | DualSense  | Xbox       |
| ------------- | ------------------------ | ---------- | ---------- |
| Steer         | W A S D                  | Left stick | Left stick |
| Charge a jump | Hold Space, then release | Cross      | A          |
| Boost         | J                        | Square     | X          |
| Start         | Enter                    | Options    | Menu       |

Pair a controller, focus the game and press a face button. The player supports two standard
gamepads. See the [full input map](docs/playing.md#controls) for grabs, spins, touch controls and
shortcuts.

**Taking your career to another device?** Save in the game, then choose **Options → Export card** in
the browser player. [How to restore a card](docs/playing.md#move-a-career).

## Release status

The latest five unrestricted Linux tests averaged 59.997–60.000 WebGPU submissions per second. The
longest gap was 19.46 ms. A separate two-CPU Firefox run peaked at 24.06 ms. These measurements
cover Firefox and Chromium on one desktop.
[See the measurements and remaining blockers](docs/release-status.md).

## How it works

The [recompiler](recomp/) translates the Emotion Engine executable to C++. Emscripten compiles it
and the [runtime](runtime/) to WebAssembly. The [browser player](web/) handles input and audio,
while separate workers run the game and present frames through WebGPU.

Derived from Samir Nuri’s [ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp). See the
[MIT license](LICENSE), [third-party notice](runtime/src/ipu/NOTICE) and
[source history](UPSTREAM.md). The license excludes game code and assets.
