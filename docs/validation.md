# Validation

Run checks locally. The repository does not trigger GitHub Actions.

## Runtime and source fixtures

Use Clang, CMake, Ninja, Python 3 and Node:

```sh
python3 scripts/test_gpu_upload_cache.py --sanitize
cmake -S . -B build/checks -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DPS2_RUNTIME_TESTS=ON -DPS2_DEVELOPER_TOOLS=OFF
cmake --build build/checks --parallel 4
ctest --test-dir build/checks --output-on-failure
python3 tests/test_asset_pack.py
python3 tests/test_asset_pack_http.py
python3 scripts/test_web_workflow.py
```

The asset-pack fixtures check exact preserved bytes, duplicate blocks, zero
blocks, partial/cross-block removals, truncated input and invalid output paths.
Production packs additionally need hashes of every retained file checked against
the input, plus gameplay verification using the packed streaming path.

## Browser integration

Build and serve the worker player as described in [building](building.md).
Install `puppeteer-core` outside the source checkout and set `PUPPETEER_MODULE`
when it is not on Node's search path. Use an installed Chromium or Firefox with
WebGPU enabled and a compatible graphics adapter.

```sh
SSX3_TEST_URL=http://127.0.0.1:8620/ node scripts/test_browser_gamepad.cjs chrome
SSX3_TEST_URL=http://127.0.0.1:8620/ node scripts/test_browser_gamepad.cjs firefox
SSX3_TEST_URL=http://127.0.0.1:8620/ node scripts/test_browser_layout.cjs
node scripts/test_worker_readback_policy.cjs
node scripts/test_readback_progress.cjs
node scripts/test_canvas_size.cjs
node scripts/test_input_resume.cjs
python3 scripts/test_disc_cache.py
python3 scripts/test_disc_dispatch.py
node scripts/test_disc_fetch.cjs
node scripts/test_frame_status.cjs
node scripts/test_pixel_presenter_browser.cjs chrome
node scripts/test_pixel_presenter_browser.cjs firefox
```

`CHROMIUM_EXECUTABLE`, `FIREFOX_EXECUTABLE` and `SSX3_TEST_OUTPUT` select browser
paths and evidence output. The integration scripts explicitly enable Linux
WebGPU where needed; they do not prove stock-browser or physical-device support.
Standalone presenter tests need no game assets. The Chromium layout check uses
emulated touch viewports from 320×568 to 768×1024, actual touch scrolling and
native input observation across rotation/cancellation; it also checks keyboard
startup and unchanged controller labels during play. It checks that the D-pad
stays beside the joystick without overlapping the action buttons, and sends 80
real touch presses through the native worker. Portrait checks bound controller
padding and align movement/action rows; an iPhone 14-sized 390×658 viewport at
DPR 3 verifies that touch output stays at CSS-pixel resolution. Controller checks include bounded
pending vibration and continued button input after a haptics failure.
Set `SSX3_TEST_TRANSIENT_FETCH=1` on the controller check to inject one HTTP503
with Retry-After and verify recovery through the native streaming reader. Retry
counts are recorded separately from terminal failures.
Canvas tests reject redundant dimension assignments; browser pixel checks cover
duplicate, width-only and height-only resizes, including retained images.

For a release, exercise real gameplay, keyboard/controller reconnect, pause and
focus changes, audio interruption, memory-card persistence/import/export,
fullscreen and portrait/landscape transitions. Check actual canvas output and
console/network health, not just the toolbar's reported FPS. Keep diagnostics
off for timing qualification: profiling itself changes runtime cost.

The private hosted check must also verify authentication on every asset,
COOP/COEP, Wasm/JavaScript MIME types, exact asset hashes and range responses.
Any change to game data or rendering invalidates inherited gameplay assumptions;
retain failures and investigate them before publishing.

The private compact release verifies all 20 raw/compressed runtime objects by
SHA-256, pins its pack URL by payload SHA-256, rejects anonymous requests and
removes the hosted ISO. Release identity includes both compressed and raw bytes.
Hosted controller automation must record Cloudflare cookie-domain notifications
separately from application errors; retain every original failing check.

The upload-cache check compiles the actual renderer cache functions with poisoned
backing storage. It covers payload equality, hash collisions, zero guard bytes,
ring wrap and eviction of pinned entries; `--sanitize` enables ASan and UBSan.
Decoded-texture pixel checks exercise varying texture sizes, the 16 MiB capacity,
overflow fallback, and rejection of deliberately broken decode shaders or
undersized decode buffers.
