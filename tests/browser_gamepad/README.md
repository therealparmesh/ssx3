# Controller verification

[Player controls](../../docs/playing.md#controls) ·
[Browser setup](../../docs/validation.md#browser-setup) ·
[Release status](../../docs/release-status.md)

The controller suite checks the two shared input records the game reads during play. It needs a
private game build. Run it separately from frame timing tests.

## Run both browsers

Start the [dedicated game worker](../../docs/building.md#dedicated-game-worker) with
`bash scripts/play_ssx3.sh`. In a second terminal, complete
[browser setup](../../docs/validation.md#browser-setup) and run these commands from the repository
root.

```sh
export SSX3_TEST_URL=http://127.0.0.1:8620/
SSX3_TEST_OUTPUT=build/pad-firefox node scripts/test_browser_gamepad.cjs firefox
SSX3_TEST_OUTPUT=build/pad-chrome node scripts/test_browser_gamepad.cjs chrome
```

Expect **31 checkpoints per browser** and a successful exit. Inspect `result.json` and `paused.png`
in the selected output directory. Without `SSX3_TEST_OUTPUT`, the driver creates a temporary
directory.

## What the suite verifies

| Area               | Expected behavior                                                                                            |
| ------------------ | ------------------------------------------------------------------------------------------------------------ |
| Browser access     | A secure context and a working native `navigator.getGamepads()` call before any simulated input              |
| Bindings           | Keyboard input, all 16 mapped buttons, independent sticks and trigger pressure reach the correct native port |
| Two players        | Disconnecting, reordering or reconnecting controllers preserves the other player’s input                     |
| DualSense and Xbox | Small center offsets stay neutral, duplicate Steam input is handled and a standalone virtual pad still works |
| Pause and resume   | Both ports clear after pause acknowledgement and held input returns before native play resumes               |
| Failure handling   | Button input continues after vibration errors, and application errors fail the test                          |

The driver supplies standard Gamepad API snapshots. A [test-only observer](worker_observer.js) reads
each port from shared memory and captures both ports immediately before resume. The native
[runtime regression test](../runtime.cpp) also polls the emulated controller during an unfinished
update and verifies that buttons, axes and pressure all come from the previous complete sample.
Physical pairing, wireless latency and device-specific mappings require a real controller.

## Failure checks

**Denied access.** This command should exit unsuccessfully with
`Native browser Gamepad API access failed`. A successful exit would mean the simulated input masked
the permission failure.

```sh
SSX3_TEST_DENY_GAMEPAD=1 node scripts/test_browser_gamepad.cjs firefox
```

**Transient asset failure.** This run should pass after the streaming reader retries one HTTP 503
response with a `Retry-After` header.

```sh
SSX3_TEST_TRANSIENT_FETCH=1 node scripts/test_browser_gamepad.cjs chrome
```

## Physical controller check

Pair a controller, click **Play SSX 3**, focus the game and press a face button. Verify steering,
grabs and menu navigation. Switch tabs while holding an input, return and click **Resume**. Repeat
with two controllers and disconnect one during play. Record the operating system, browser,
controller model and connection type with the result.
