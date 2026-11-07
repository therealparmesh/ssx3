# Release status

The owner-private site is version 80. It hosts a WebGPU/WebAssembly worker player
and compact game assets. Native applications and WebGL remain on parked branches.
No GitHub CI was run or triggered for these changes.

## Current release

- Runtime source: `85c104fe4fc06bd09344f6b0de580195f6c9926f`.
- Site source: `6893d13226d336b0f0e089e9abd7ba1cf8598a99`.
- Runtime release: `dbe294de3b7285f574e37338cb75d134ed17cde038c70e55349ded2c29256358`.
- Wasm SHA-256: `5c55f82db79b24c67d07f28a09f044d823be1fdb926a70db34deec7c01a74c47`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

The pack is 2,107,113,488 bytes, 29.89% smaller than the original image. Opening
movies and padding are removed; all 157 retained files matched their original
full-file checksums. The hosted ISO was deleted and `/disc.iso` returns 404.
All 20 current raw/compressed runtime files matched their published hashes;
private access, four user-agent variants and isolation headers passed checks.

Touch controls now place a smaller D-pad to the right of the joystick. Cached
controls and changed-state updates reduce touch-handler work. Three native-size
pixel slots reserve 3 MiB instead of 12 MiB; larger frames retain bounded growth.
Controller vibration allows one pending operation per controller and stops retrying
a failed actuator until reconnect, without interrupting button input.

## Functional checks

Chrome and Firefox each passed 28 native-worker controller checkpoints, including
keyboard/analog/D-pad independence, pressure, two controllers, reconnect, focus,
pause/resume and pending/rejected vibration. A headed Chromium touch run passed
12 responsive checks from 320×568 through 768×1024, including 80 real touch
presses, side-by-side movement controls, rotation and touch cancellation.

These use desktop browsers with synthetic standard-controller snapshots and
emulated touch viewports. They do not establish physical-controller or iOS results.
The shared preview cannot obtain a compatible GPU adapter; native GPU-enabled
browsers are used for gameplay checks.

## Performance and open issues

The November 6 desktop release passed separate five-minute Chrome/Firefox windows
at approximately 60 GPU submissions/s, maximum intervals 19.430/18.720 ms and zero
missing stereo PCM frames. The Wasm binary is unchanged, but that evidence does
not qualify subsequent complete hosted releases.

Version 78 failed its Chrome gate (59.9023 submissions/s, 66.565 ms maximum gap,
22,944 missing stereo PCM frames). Follow-up diagnostics excluded blocked native
disc reads in failing windows. A candidate that skipped unnecessary Chromium
readback polling passed five minutes at 60.0025 submissions/s, 23.900 ms maximum
gap and zero missing PCM. That policy is now deployed; Firefox/WebKit retain their
existing progress workaround.

Version 80 passed the actual hosted five-minute Chromium gate at 60.002411 GPU
submissions/s, a 21.390 ms maximum interval and zero missing/clipped stereo PCM
frames. Native disc waits were zero; Wasm heap and the three-image pool were
stable, with no ownership errors or replacement frames. Firefox passed its
separate five-minute window at 59.999955 submissions/s, 20.860 ms maximum interval,
zero missing/clipped PCM, zero native disc waits and stable heap/pool ownership.
Both used the actual private release without runtime overrides, at 1280×800,
DPR 1 on Linux with WebGPU explicitly enabled. Firefox recorded 12 Cloudflare
cookie-domain notifications separately from application errors.

The user reports iOS tab restarts during gameplay while pressing gamepad buttons.
The cause has not been reproduced or established. Reduced buffer reservations,
touch allocations and bounded haptics are robustness improvements, not proof that
the reported restart is fixed. iOS stability remains a release blocker; this
release is not certified bug-free or universally 60 fps.

See [building](building.md) and [validation](validation.md) for local commands.
