# Release status

The owner-private site is version 81. It hosts the WebGPU/WebAssembly worker
player and compact game assets. Native applications and WebGL remain parked.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `22c91c9d374a980c6855f3622d4d00d7f6edaa95`.
- Site source: `e63699cc6f25a7a325ee244fba467c3f7e44db5a`.
- Runtime release: `552d1a637a03ad13144817b5845a812c058a7339298ceb3bd28e5e41b4e7ad46`.
- Wasm SHA-256: `8cfd30e6e237416b07f61b60eda4dd7a50a0c4552a13badb1a4bbf7a94edb4ed`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

The pack is 2,107,113,488 bytes, 29.89% smaller than the original image. Opening
movies and padding are removed; all 157 retained files matched their original
full-file checksums. The hosted ISO was deleted; `/disc.iso` returns 404.
The player includes the non-affiliation notice and minimal touch controls with
the D-pad to the right of the joystick. Touch rotation/cancellation pauses safely.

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

## Desktop qualification

The exact candidate document/runtime passed separate five-minute private HTTPS
Snow Jam race/results checks at 1280×800, DPR 1 on Linux with WebGPU explicitly
enabled. After publication, all 20 raw/compressed files matched their hashes,
private-access checks passed, and the delivered document matched the tested
candidate byte-for-byte across four user-agent variants.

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

The user reports iOS tab restarts while pressing gamepad buttons. This has not
been reproduced or confirmed fixed. Device access remains disabled. Input,
haptics and streaming robustness fixes do not establish the reported cause.
Desktop automation uses synthetic standard controllers and emulated touch; these
checks do not certify physical controllers, iOS stability, physical display
scanout or complete campaign coverage. The goal remains open.

See [building](building.md) and [validation](validation.md) for local commands.
