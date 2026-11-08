# Release status

The owner-private site is version 83. It hosts the WebGPU/WebAssembly worker
player and compact game assets. Native applications and WebGL remain parked.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `fc0876109db1028eb0e2fef7da09a78cbc252107`.
- Site source: `7ad9cfcb2314b526712af6a315d070c8568a605c`.
- Runtime release: `65a962e62b4ebe86973685460460a59aaad54c91e393858c0c09515a48d1e0a3`.
- Wasm SHA-256: `8cfd30e6e237416b07f61b60eda4dd7a50a0c4552a13badb1a4bbf7a94edb4ed`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

The pack is 2,107,113,488 bytes, 29.89% smaller than the original image. Opening
movies and padding are removed; all 157 retained files matched their original
full-file checksums. The hosted ISO was deleted; `/disc.iso` returns 404.
The player includes the non-affiliation notice and minimal touch controls with
the D-pad to the right of the joystick. Touch rotation/cancellation pauses safely.

## Touch layout and output cost

Version 83 replaces the portrait controller's expanding centered region with a
compact panel. Its movement and action rows share a height, keeping their centers
aligned. At the reported 390×658 browser viewport, controller padding is 8 CSS
pixels above and below and the game stage is 338 pixels tall instead of 197.
Touch output is limited to one device pixel per CSS pixel; at unchanged layout
this uses 75% fewer final-pass pixels than the previous 2× output. Game rendering
resolution and all 20 runtime files remain unchanged. This reduces presentation
cost; it does not establish a measured iPhone frame-rate improvement.

The old layout failed the new whitespace regression. The candidate passed 14
actual-game Chromium touch/layout checkpoints, including the iPhone 14 viewport
at DPR 3, scrolling, repeated presses, held-touch rotation and cancellation.
Canvas sizing passed 96 cases; input/resume and worker-client tests also passed.
These are desktop checks with emulated touch, not physical iOS qualification.

## Fetch hardening

A hosted test reported an HTTP 503 during a game-data read. Failed speculative
reads previously waited for demand before retrying. They now retry while retaining
their loading slot, sharing the native four-attempt budget. Retry-After is honored
for recoverable interactive waits; invalid/authentication responses fail without
reading their bodies. Streamed copies are bounded by the requested chunk, so an
oversized response cannot cause an unbounded arrayBuffer allocation. Retry and
terminal-failure counters remain available separately.

Chrome and Firefox each recovered one injected 503 and passed 28 native-worker
controller checkpoints with zero terminal read failures. Unit tests cover slot
ownership, retry bounds, timeouts, Retry-After, oversized/truncated bodies and
teardown. The existing 64 MiB cache and geometric heap-growth policy are retained;
32 MiB cache and smaller-growth candidates failed timing/audio checks and were
not published. Three native-size pixel slots still reserve 3 MiB rather than 12 MiB.

## Viewport changes

Version 82 writes only canvas dimensions that changed, including duplicate resize
messages and startup. It avoids resetting an unchanged dimension when resizing
the other. Canvas sizing tests cover 48 cases; Chrome and Firefox each passed
nine pixel checks, including duplicate and single-axis resizes. The actual-game
touch/rotation check passed 12 cases. The Wasm binary is unchanged.

A diagnostic on the live version 81 opened its native pause menu and selected
Return 12 times. Across 25 snapshots, the measured Wasm heap stayed at
322,174,976 bytes and pixel storage at 3,145,728 bytes, with no new VU modules or
application errors. This does not measure iOS process/GPU peak memory or establish
the tab-restart cause.

## Desktop qualification

Version 81’s candidate document/runtime passed separate five-minute private HTTPS
Snow Jam race/results checks at 1280×800, DPR 1 on Linux with WebGPU explicitly
enabled. After publication, all 20 raw/compressed files matched their hashes,
private-access checks passed, and the delivered document matched the tested
candidate byte-for-byte across four user-agent variants. Version 82 changed
resize handling; version 83 changes touch layout and output sizing. Their targeted
checks do not provide a new full timing qualification.

| Check | Chromium 156 | Firefox 159 |
| --- | --- | --- |
| GPU submissions/s | 60.002417 | 59.999999 |
| Maximum interval | 19.285 ms | 19.320 ms |
| Missing stereo PCM frames | 0 | 0 |
| Terminal fetch failures | 0 | 0 |

Heap size stayed at 322,174,976 bytes, with three presentation slots, no ownership
errors, no replacement frames and no blocked native disc reads. An earlier Chrome
window missed the timing gate at 27.675 ms, with zero missing PCM. A two-minute
profile did not reproduce it; an unchanged unprofiled confirmation passed. Late
intervals correlated with CPU pressure, without proving causality. The original
failure and rejected candidates remain recorded. Firefox's Cloudflare cookie-domain
notifications are recorded separately from application errors.

## Remaining limits

The user reports tab restarts and slow play with on-screen touch buttons in
Firefox on an iPhone 14; the iOS version is not yet known. This has not been
reproduced or confirmed fixed. Device access remains disabled. Input,
haptics and streaming robustness fixes do not establish the reported cause.
Desktop automation uses synthetic standard controllers and emulated touch; these
checks do not certify physical controllers, iOS stability, physical display
scanout or complete campaign coverage. The goal remains open.

See [building](building.md) and [validation](validation.md) for local commands.
