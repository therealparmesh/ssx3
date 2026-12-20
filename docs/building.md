# Build and run locally

[Home](../README.md) · [Player guide](playing.md) · [Validation](validation.md) ·
[Release status](release-status.md)

The default build runs a dedicated game worker and a separate WebGPU presenter. Run the commands
below from the repository root on Linux.

## Prerequisites

| Component      | What you need                                                                                              |
| -------------- | ---------------------------------------------------------------------------------------------------------- |
| Game           | Your own US PlayStation 2 disc image, or a completed ZIP or 7z archive containing it                       |
| Build tools    | Bash, Git, CMake 3.20+, Ninja, Python 3, Node.js, curl and unzip                                           |
| C++            | Clang with a C++20 standard library that supplies `<format>`                                               |
| Optional tools | 7-Zip for a 7z archive, SDL2 development headers for a native window                                       |
| Browser        | Hardware WebGPU in workers, transferable OffscreenCanvas and shared memory in a cross-origin isolated page |

The wrapper checks the SHA-1 of the **boot executable**, `SLUS_207.72`. The supported value is
`77114dfd1205eaccf1ccc18c5f9650097fa78bd8`. Other revisions and regions are unsupported.

## First build

```sh
bash scripts/build_ssx3.sh "/absolute/path/to/SSX 3 (USA).iso"
bash scripts/play_ssx3.sh
```

Open [127.0.0.1:8620](http://127.0.0.1:8620/) and choose **Play SSX 3**. Stop the server with
Ctrl+C. To change the port, pass it as the first argument to `play_ssx3.sh`. A different port uses
different browser storage.

On first use, setup installs Emscripten 6.0.11 if absent and fetches wgpu-native v29.0.1.1. Set
`EMSDK` to reuse an existing SDK. The compiler probe tries `CXX`, the SDK compiler and installed
alternatives. Install a matching libc++ if the probe cannot find `<format>`.

The wrapper links a raw ISO or extracts an archive into `games/ssx3/disc.iso`. It reuses that path
on subsequent runs. Keep a linked ISO in place. The build extracts the executable, translates it to
C++, runs the native build to discover indirect entry points and vector programs, then compiles the
browser variant.

### Rebuild only what changed

| Change                                         | Command                                                        |
| ---------------------------------------------- | -------------------------------------------------------------- |
| Start an existing build                        | `bash scripts/play_ssx3.sh`                                    |
| Update the player or runtime after translation | `bash scripts/build_web.sh ssx3`                               |
| Regenerate using existing discoveries          | `bash scripts/build_ssx3.sh "/path/to/game.iso" --no-explore`  |
| Build the native runner only                   | `bash scripts/build_ssx3.sh "/path/to/game.iso" --native-only` |

### What exploration records

The default SSX 3 route uses a disposable memory card, enters Single Event and rides Snow Jam.
[The port script](../scripts/port.sh) allows up to eight runs of 3,600 frames each. Use `--frames`
or `--rounds` to change those limits. Supplying any `--press FRAME:BUTTON` arguments replaces the
default input sequence. Check `games/ssx3/shots` to confirm where the run ended.

The native explorer records vector programs and counts visits to blocks of translated CPU code.
After a full run, `games/ssx3/block-profile.txt` guides the browser build. It inlines memory
accesses in up to 1,500 frequently executed blocks. Both players run without counters.

With a profile, the vector compiler checks the executable for complete VIF uploads. It uses the
recorded VU1 entry points to identify which instructions the run exercised, then compiles additional
programs only when their instructions fit entirely inside the upload. This catches effects that
appear later in a race. The player still checks the code in vector memory at runtime. The browser
can compile new programs during play, and both players retain the interpreter.

`--no-explore` reuses recordings and the profile when present. Run exploration once after upgrading
an older checkout to capture gameplay. A build without a profile uses the standard memory helpers.
Keep the profile, recordings and generated code private.

The browser translation disables tail calls independently of the native translation. The browser
translator can move a 16 KiB boundary to a nearby function entry to keep a short loop in one
compiled function. It retains the original dispatch entries and limits each shift to 4 KiB.
Rebuilding only the runtime reuses the existing layout.

## Dedicated game worker

| Component           | Responsibility                                                                    |
| ------------------- | --------------------------------------------------------------------------------- |
| Browser window      | Gestures, input, audio and the player interface                                   |
| Game worker         | WebAssembly runtime, WebGPU rendering and the memory-card filesystem              |
| Emulation workers   | CPU and vector execution. The default split presenter runs VU1 on the CPU worker. |
| Presentation worker | Display timing and three shared pixel slots connected directly to the game worker |

The default output is `build/web-ssx3-asyncify-worker/ps2web.html`. Keep all seven helper scripts
listed in `ps2web-worker-assets.json` alongside the JavaScript, Wasm and data files. The build
validates the scripts and generates gzip copies. Helpers using relative `importScripts` paths must
stay together.

### Other variants

The build, play and host scripts use the [same configuration](../scripts/web_config.sh). Apply the
same environment variables when building and serving.

| Configuration        | Setting              | Output under `build/`       |
| -------------------- | -------------------- | --------------------------- |
| Dedicated worker     | Default for SSX 3    | `web-ssx3-asyncify-worker/` |
| Main-thread Asyncify | `PS2_WEB_WORKER=OFF` | `web-ssx3-asyncify/`        |
| Main-thread JSPI     | `PS2_WEB_ASYNC=jspi` | `web-ssx3/`                 |

JSPI requires browser support and cannot be combined with the dedicated worker. Use `?debug` for the
statistics overlay and supported GPU timestamps.

### Developer builds

Browser builds omit machine snapshots, watchpoints and file-based captures by default. Career cards
are independent of snapshots. To inspect the runtime with `PS2_WATCH`, `PS2_TIME`, `PS2_PEEK` or
`PS2_DUMP`, use a native build or configure a separate browser build with `PS2_DEVELOPER_TOOLS=ON`.
The browser wrapper explicitly switches developer tools off. Native builds collect GPU timings by
default. Set `PS2_GPU_TIMESTAMPS=0` to disable them. An explicit `PS2_GPU_PROFILE` can request them
again.

Optional 4 KiB VU0 recordings live in `games/<game>/vu0` and use
`<reachable-program-key>_<hex-entry>.bin`. Compile them with
`vurecomp <vu1-dir> <output-dir> --vu0-straightline <vu0-dir>`. The compiler accepts straight-line
code, comparisons with constant exits, a counted loop, and forward paths with a single division and
a shared exit. Local calls stay compiled when the compiler can prove all return targets and verify
that the link register survives each call. These loops share the interpreter’s instruction limit.
For a branch-free subroutine with an unsupported continuation, execution can resume in the
interpreter at a clean pipeline boundary. Quadword transfers wrap within VU0’s 4 KiB of data memory.
The first call at each entry checks the full image. Code writes and state restores invalidate all
cached matches and misses. Keep recordings and generated code private.

## Compact game assets

For a private host, replace the ISO with a pack and its logical block map. Stop any other server on
port 8620 before running this example.

```sh
python3 scripts/pack_game_assets.py games/ssx3/disc.iso build/assets/game-assets.pack
python3 scripts/serve.py build/web-ssx3-asyncify-worker build/assets/game-assets.pack 8620
```

Keep `game-assets.pack` and `game-assets.json` together. The packer removes opening movies, logos
and padding, and deduplicates equivalent blocks. The server resolves bounded requests at
`/game-data` through the map. Pack mode does not expose `/disc.iso`.

## Private hosting

For a persistent local server, `bash scripts/host_ssx3.sh` installs and starts the Linux user
service `ssx3-web.service` on loopback port 8621. This optional service uses the local disc image.

For an HTTPS deployment, authenticate the page, every runtime asset and every game-data request.
Serve only the release files. Leave the ISO, build tree, memory cards, credentials and test fixtures
off the host.

| Requirement        | Value or behavior                                             |
| ------------------ | ------------------------------------------------------------- |
| Opener isolation   | `Cross-Origin-Opener-Policy: same-origin`                     |
| Embedder isolation | `Cross-Origin-Embedder-Policy: require-corp`                  |
| WebAssembly        | `application/wasm`                                            |
| Worker scripts     | A JavaScript MIME type such as `text/javascript`              |
| Game data          | Bounded byte ranges, HTTP 206 and the correct `Content-Range` |
| Compressed assets  | Matching `Content-Encoding` and `Vary: Accept-Encoding`       |

A host may define `SSX3_ASSET_URLS` to map filenames to immutable URLs. Hash the final HTML and
every raw and encoded object. The [compression helper](../scripts/compress_web_assets.py) accepts
`--brotli` with Python’s `brotli` module. Enabling Brotli delivery requires separate qualification.
Finish the [private host checks](validation.md#private-host-checks) before sharing a link.
