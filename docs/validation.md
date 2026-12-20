# Local validation

[Home](../README.md) · [Build guide](building.md) · [Gamepads](../tests/browser_gamepad/README.md) ·
[Release status](release-status.md)

Run from the repository root. Use a clean browser profile for integration tests. Keep generated
files, logs, cards and screenshots outside version control.

| Check                                         | Requires a game build | Requires a browser |
| --------------------------------------------- | --------------------- | ------------------ |
| [Runtime and source](#runtime-and-source)     | No                    | No                 |
| [Standalone presenter](#standalone-presenter) | No                    | Yes                |
| [GPU readback](#gpu-readback)                 | No                    | Yes                |
| [Player integration](#player-integration)     | Yes                   | Yes                |
| [Performance](#performance)                   | Yes                   | Yes                |

## Runtime and source

Configure a release build with the native tests enabled. If your compiler needs libc++, add
`-DCMAKE_CXX_FLAGS=-stdlib=libc++` when configuring.

```sh
cmake -S . -B build/checks -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DPS2_RUNTIME_TESTS=ON -DPS2_DEVELOPER_TOOLS=OFF
cmake --build build/checks --parallel 4
ctest --test-dir build/checks --output-on-failure
```

Exercise uploads, byte ranges, CLI wiring and the asset pack. The sanitizer check needs
AddressSanitizer and UndefinedBehaviorSanitizer.

```sh
python3 scripts/test_gpu_upload_cache.py --sanitize
python3 scripts/test_gpu_tile_headers.py --sanitize
python3 scripts/test_disc_cache.py
python3 scripts/test_disc_dispatch.py
python3 tests/test_asset_pack.py
python3 tests/test_asset_pack_http.py
python3 scripts/test_web_workflow.py
```

The tile test compares the CPU coverage check with a floating-point edge reference over 200,000
randomized trials. It also checks dispatch sizes around the WebGPU limit of 65,535 workgroups per
dimension. The upload test checks that palette changes invalidate indexed texture keys while
preserving direct-color keys. Run the browser fixtures below as well to exercise the compiled
shaders.

Run the player checks in Bash. The loop stops at the first failure.

```bash
for file in scripts/test_*.cjs; do
  case "$file" in
    scripts/test_browser*|scripts/test_pixel_presenter_browser.cjs|scripts/test_gpu_copy_readback.cjs) continue ;;
  esac
  node "$file" || break
done
```

With the pinned SDK installed, run `python3 scripts/test_vu_jit_web.py` to check the WebAssembly
vector compiler on the main thread and a worker. The fixture checks delayed flags across a branch
and compares division, square root and reciprocal square root with the recorded-program
implementation. Supply `--emxx /path/to/em++` for an external SDK.

## Browser setup

Install Puppeteer Core outside the checkout. Run the exports in each shell that launches a browser
test.

```sh
tools="${TMPDIR:-/tmp}/ssx3-browser-tools"
npm install --prefix "$tools" puppeteer-core@25.16.0
export PUPPETEER_MODULE="$tools/node_modules/puppeteer-core"
```

The Linux checks use installed Firefox and Chromium with WebGPU enabled. They require a compatible
adapter. The test drivers can opt into `dom.webgpu.enabled=true` on Firefox or
`--enable-unsafe-webgpu --enable-features=Vulkan` on Chromium. Record these overrides alongside the
browser version. A pass applies only to that configuration.

## Standalone presenter

This check serves its own isolated fixture. It compares real canvas pixels with a bilinear reference
and exercises resizing, growth of shared storage, pause, resume and device loss.

```sh
node scripts/test_pixel_presenter_browser.cjs firefox
node scripts/test_pixel_presenter_browser.cjs chrome
node scripts/test_pixel_presenter_browser.cjs chrome --prepare-texture
```

The third run exercises the mobile texture upload path on Chromium. It checks pixel accuracy and
device recovery. Testing frame timing on an iPhone still requires WebKit on the device.

Use `SSX3_BROWSER_EXECUTABLE` for a different browser path or `SSX3_TEST_PRESENTER` to test a
particular worker file. Use `SSX3_TEST_HEADLESS=1` for correctness checks only. The image comparison
allows two RGB levels of error and excludes a two-pixel margin at the viewport edge.

## GPU readback

Activate the SDK and build the renderer fixture in one terminal. The server accepts `/dev/null`
because the fixture reads no game data.

```sh
. "${EMSDK:-tools/emsdk}/emsdk_env.sh"
emcmake cmake -S . -B build/gpu-tests -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DPS2_WEB_ASYNC=asyncify -DPS2_GPU_TESTS=ON
cmake --build build/gpu-tests --target gpu_copy_readback --parallel 2
python3 scripts/serve.py build/gpu-tests /dev/null 8722
```

In the terminal with Puppeteer configured, run both browsers. This fixture has its own URL, separate
from the player.

```sh
for browser in firefox chrome; do
  SSX3_TEST_URL=http://127.0.0.1:8722/gpu_copy_readback.html \
  SSX3_TEST_BROWSER="$browser" SSX3_TEST_OUTPUT="build/readback-$browser" \
  node scripts/test_gpu_copy_readback.cjs || break
done
```

The 17 modes exercise ordered frames, staged uploads, scaling, device loss and read failures. The
dense geometry checks cover shared triangle edges and partial workgroups. The texture checks cover
both fully decoded batches and batches that still need direct reads. One case loses the device with
a decoded texture in a pending batch, then replaces the texture at the same address. It checks that
both versions still produce the expected pixels. Another case samples beyond the decoded region
between two draws that share a texture key. A negative control corrupts only the specialized raster
shader to verify that the test exercises it. The alpha fixture checks all eight comparisons against
values below, equal to and above the reference. For each of the four failure actions, later draws
probe depth and destination alpha alongside RGB. The normal run compares raster and transfer
addresses, shifts and masks across all 64 format codes and all 64 buffer widths. It reads the shader
from the checkout, so rebuild the fixture after edits. The ordering test also takes one completed
image between display requests, checks its field mode and rejects a second take. Negative controls
must detect incorrect shader behavior. Allocation counts describe API objects and cannot establish
resident GPU memory.

For the optional timestamp test, configure a separate fixture with `-DPS2_DEVELOPER_TOOLS=ON` and
serve that build. Set `SSX3_GPU_TEST_PROFILE=1` in the browser test environment. The test requires
an adapter with timestamp queries and checks the contents of a diagnostics file that production
builds omit.

Hardware device-loss coverage checks the draw and direct display before and after recovery, then
verifies that switching to compute exports the hardware targets to VRAM.

## Player integration

Start the [dedicated worker player](building.md#dedicated-game-worker) with
`bash scripts/play_ssx3.sh`. Run the following commands in another terminal. Use
`FIREFOX_EXECUTABLE` and `CHROMIUM_EXECUTABLE` to override browser paths.

```sh
export SSX3_TEST_URL=http://127.0.0.1:8620/
node scripts/test_browser_gpu_startup.cjs firefox
node scripts/test_browser_gpu_startup.cjs chrome
node scripts/test_browser_gamepad.cjs firefox
node scripts/test_browser_gamepad.cjs chrome
node scripts/test_browser_layout.cjs
```

The [controller suite](../tests/browser_gamepad/README.md) checks both ports, disconnection, haptics
failure and resume ordering. The Chromium layout test drives 80 touch presses, checks rotation and
cancellation, verifies that fingers starting on the canvas cannot press a controller button, and
checks control spacing from 320 × 568 to 768 × 1024. The 390 × 658 viewport checks CSS-pixel
rendering at a device pixel ratio of three. Physical phone stability remains unverified.

### Two-frame WebGPU presentation

The default worker runs vector instructions inline with two queued images. Chromium keeps the fields
on the GPU. Desktop Firefox uses a separate WebGPU worker with shared pixel slots so rendering
cannot block its refresh callback. Firefox on iOS follows the mobile WebKit path. All devices load
the same release. Use matching worker scripts and Wasm.

After startup, the GPU startup test destroys the active GPU device. It requires one replacement
device, 60 more frame submissions and no additional game worker starts. The separate rejection case
still checks that a failed startup preserves the memory card. Measure race pacing separately from
deliberate device loss.

### JSPI recovery

For the separate main-thread JSPI build, serve a compatible private runtime state from the player
directory and run this Chromium test against that server. The state filename is relative to the
served directory.

```sh
SSX3_TEST_URL=http://127.0.0.1:8620/ SSX3_TEST_STATE=test.state \
  node scripts/test_browser_copy_wait.cjs
```

The test disables the card and holds animation callbacks to check pause, backgrounding, runtime
failure and reload with a full copy queue. The default worker build omits machine snapshots.

## Performance

Use a visible tab, native resolution and Performance effects. Disable the debug overlay and
profiling. Stop competing builds and GPU jobs. Record the source revision, browser settings, GPU,
CPU affinity, profile state and course before each run.

1. Include loading, racing, steering, jumps and boost. Keep failed runs alongside successful ones.
2. Measure submission intervals and inspect the canvas. Record the rate, 99th percentile, longest
   interval and count above 25 ms.
3. Check audio source timing, worklet underruns, clipping, image replacements, heap growth and
   failed requests. Compare output with loopback where available.
4. Exercise focus loss, controller reconnect, fullscreen, rotation, save and reload, card transfers
   and audio interruption separately.

The [release criteria](release-status.md#release-criteria) apply to every measured window. A toolbar
average cannot reveal an isolated late frame.

### Course coverage

Record the highlighted event, the briefing and the rider on the course for each selection. A moving
frame counter can also mean the game is waiting at a card prompt. With the virtual card disabled,
choose **Yes** to continue without saving before pressing Start. Use a separate browser profile with
an unlocked career for later peaks.

| Peak | Race, including rivals                | Freestyle, including rivals                          |
| ---- | ------------------------------------- | ---------------------------------------------------- |
| 1    | Snow Jam, Metro-City, Happiness       | R&B, Crow’s Nest, The Junction, Happiness Jam        |
| 2    | Ruthless Ridge, Intimidator, Ruthless | Style Mile, Launch Time, Schizophrenia, Ruthless Jam |
| 3    | Gravitude, The Throne                 | Kick Doubt, Much-2-Much, Perpendiculous, Throne Jam  |

Track entry, completion and performance separately. Verify steering after the countdown, then finish
and check results before marking a course complete. Run timing checks with a single active player
instance. Concurrent instances compete for GPU time and audio processing.

In **Conquer the Mountain**, ride, pause and check Transport, Session, Messages, Audio and Options.
Save to a new slot in a disposable profile, overwrite it, return to the title, load that slot and
verify the rider and progress. For **Multi Play**, connect both controllers before opening the menu.
Select each rider with the corresponding controller and check steering in both halves of the split
screen.

### Finish line and results

Keep the same tab open for the entire sequence. A 90-second run can end before the first finish.

1. Choose **Single Event → Peak 1 → Race → Snow Jam**. Record the final approach, the crossing and
   at least 20 seconds of results. Release steering at the line so the results selection stays
   still. Mark the crossing and the first interactive frame separately.
2. Open **Replay**, change the camera, pause, resume and exit. Open **Records**, then return to
   results. Check that each selection responds once and the background keeps moving.
3. Choose **Next Event → Peak 1 → Freestyle → Crow’s Nest**. Finish, restart from results, open
   Audio and Options from the pause menu, resume, finish again and quit to the title.
4. Compare one-second intervals before and after each crossing with the same timing and audio
   limits. Include the transition itself. Keep captures outside timed windows unless recording
   externally. Report the browser, device and input method alongside the measurements.

For an iPhone report, repeat the sequence on the affected phone with touch controls. Selecting the
mobile scheduling path on a desktop exercises the policy only. It cannot validate WebKit, thermal
behavior or physical display timing.

## Private host checks

- Confirm that anonymous requests fail for the HTML, helpers, runtime objects, map and game-data
  endpoint. Check authenticated requests separately.
- Verify isolation headers, content types, negotiated encodings and range boundaries, including
  invalid ranges.
- Compare SHA-256 digests of the final HTML, raw and compressed objects, pack and map. Check
  retained files against the source disc before changing packs.
- Repeat startup, gameplay, controller and save checks against the hosted URL. Keep browser
  cookie-domain notices separate from application errors.
