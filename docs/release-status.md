# Release status

Version 74 is deployed privately with the split renderer's audio reserve raised
from 40 to 64 ms to match buffered presentation. Candidate windows pass in both
browsers, and both pass all 27 keyboard/gamepad checkpoints. The deployed
runtime now passes the unchanged desktop release gate in both browsers.
Native work may proceed. These desktop checks do not certify physical phones,
controllers, display/audio output or complete campaign coverage. WebGL remains
abandoned.

## November 6 split-renderer audio reserve

The three-image split renderer now receives the same 3,072-frame (64 ms) audio
target as direct buffered presentation. Legacy copying retains 1,920 frames
(40 ms). Conversion and native field pacing share the selected target. This
adds 24 ms to the split path's target; ring capacity, video buffering, shaders,
controller mappings and readiness thresholds are unchanged. Native tests cover
all four path combinations, reserve boundaries, acknowledged pauses and the
post-resume budget. Negative controls reject a missing split-path reserve, an
80 ms pacing ceiling and both earlier pause/resume regressions. Refill checks
and 59 source-clock checks against four native PCM fixtures pass.

Runtime source is `9f7ac3441756a03ec0745648c9b1ad637cf9231e`. The Wasm SHA-256 is
`5c55f82db79b24c67d07f28a09f044d823be1fdb926a70db34deec7c01a74c47`.
The temporary test overlay exposed two delivery errors: worker response
isolation headers were missing, and page interception left nested CPU workers
on the previous JavaScript. Asset-free tests reproduce both problems. Supplying
identical runtime JavaScript to the parent and nested workers reaches normal
startup. An optional request-type diagnostic also required removal for
Firefox's automation protocol. Failed startup attempts are retained; none
started a gameplay measurement.

| Five-minute hosted-traffic candidate | Fresh submissions/s | Maximum interval | Missing PCM |
| --- | ---: | ---: | ---: |
| Chromium 156.0.8078.79 | 60.002528 | 20.715 ms | 0 |
| Firefox 159.0 | 60.000035 | 18.780 ms | 0 |

Both runs entered an actual Snow Jam race through menus and a QA card. The
published root and disc were used with only matching compiled JS/Wasm supplied
by the harness. Profiling was disabled. Both pass unchanged image ownership,
heap stability and source-clock gates, with no native disc waits during the
window and no application errors/warnings. All 27 keyboard/standard-gamepad
checks pass independently in each browser through actual native exports.
Physical controller/phone/display/audio timing and whole-game coverage are not
claimed by these desktop tests. Candidate results do not replace qualification
of the actual published artifact.

Private saved version 74 uses Site source
`e4f45b3eb649156c685bdd383999db3880b95314`, deployment
`appgdep_6aed8b2987a08191985c5f8a83a5e51c`, and immutable desktop release
`4a5abd266cedbffe24d57588b0edf3c55821452a6454151038acc5b13aefed05`.
All 20 raw/gzip object hashes, isolation headers, 33-object health readiness,
both desktop browser routes, disc ranges and anonymous denial (403) pass HTTP
checks. The served 54,010-byte HTML matches its prepared source exactly, SHA-256
`c3c1dd25dc89fde9a310ce61a8a45771462b35ab5499aae504b49bb863c6e96a`.
Owner-only access and `no-transform` delivery remain in place. The previous
release remains available as fallback. No GitHub CI was run or triggered;
Sites source was synchronized to its Cloudflare artifact repository.

Actual published-runtime checks also pass, without replacement JS/Wasm or
CPU-worker overrides:

| Published v74 five-minute race/results window | Fresh submissions/s | Maximum interval | Missing PCM |
| --- | ---: | ---: | ---: |
| Chromium 156.0.8078.79 | 60.002589 | 19.430 ms | 0 |
| Firefox 159.0 | 60.000071 | 18.720 ms | 0 |

An independent per-invariant audit checks the actual published release ID,
measurement duration, submission rate/gaps, ownership, PCM consumption, full
source-clock bounds, stable heap/pool/replacement counts, active audio target,
secure Gamepad API and page isolation. All pass. Both finish the race and keep
zero native disc waits during the measured window. Source-clock difference
bounds are −7.43..−1.90 ms in Chromium and +0.63..+6.04 ms in Firefox. The
322,174,976-byte Wasm heap and three-image pool remain stable. No failed v74 gameplay
window was replaced by a retry.

The desktop WebGPU gate is closed; the native app deliverable remains open.
Evidence and the per-invariant audit are retained in
`qa/webgpu-audio-reserve-2026-11-06/published-release-gate.json`, with race
windows under `qa/webgpu-stall-fix-2026-11-05`.

## November 6 unpublished timing diagnostics

Preparing Chromium uploads between refreshes, while retaining its aligned
buffer-copy path, passes real GPU pixel/lifecycle checks in both browsers
(six checks each). The expanded ownership test fails against the previous
Chromium scheduling and passes for the candidate. This does not qualify the
candidate: its local five-minute race records 59.932394 submissions/s, a
50.105 ms maximum gap and 17,120 missing PCM frames (356.7 ms). Nineteen long
presentation gaps cluster within approximately 1.1 seconds. The test controller
keeps its one-second heartbeat within 1,003 ms. The candidate was withdrawn
from runtime source and retained only as a private QA patch; it is not deployed.
This does not establish that upload preparation caused the interruption.

The host now exposes read-only `ps2web_disc_wait_stats(which)` diagnostics:
0 = native wait count, 1 = total blocked ms, 2 = maximum blocked ms,
3 = active waits, 4/5 = most recent wait start/end clock readings. Fields are
independent samples. Ready cache hits take no timestamps or counter updates;
background fetches alone do not count as blocked reads. Actual C++ cache tests
cover a cold read, a spurious futex wake, exact accumulated duration, active
wait visibility and cache-hit exclusion, alongside existing prefetch and retry
checks. A separate Wasm build compiles successfully. These diagnostics are
not deployed and change no disc readiness, fetch, retry or pacing policy.

A two-minute local timing diagnostic using the original presenter records
59.994529 submissions/s, a 33.850 ms maximum gap and zero missing PCM. Native
wait count and duration remain unchanged throughout that window (four startup
waits totaling 7.553 ms, longest 2.704 ms). Thus those measured frame gaps do
not require native disc blocking. A roughly 30 ms GPU readback completion and
late presenter callbacks were observed; this does not yet isolate the cause.
Profiling is enabled, so this run is diagnostic evidence, not qualification.
An authenticated hosted test with a temporary JS/Wasm telemetry overlay timed
out during startup before any race window. Its failure and screenshot are
retained separately; it neither qualifies the overlay nor establishes a new
failure of the unchanged published release. Verify worker asset delivery before
using that overlay again. The published runtime remains version 73.

Evidence is retained in `qa/webgpu-upload-preparation-2026-11-06`, with game
windows under `qa/webgpu-stall-fix-2026-11-05`. The published version, readiness
gates, WebGL abandonment and conditional native scope are unchanged. No
GitHub CI was run or triggered.

## November 6 hosted HTML integrity and remaining audio gaps

The hosting layer appended 1,114 bytes of Cloudflare JavaScript Detections code
to the prepared HTML. Player HTML responses now include
`Cache-Control: private, no-cache, no-transform`, using Cloudflare's documented
[origin opt-out](https://developers.cloudflare.com/cloudflare-challenges/challenge-types/javascript-detections/).
GET and HEAD checks cover all three HTML aliases. Authentication, audience,
isolation, disc ranges and game assets are unchanged.

Saved version 73 uses Site source `c8c880bbeffa0e97a9aed74540c703533ccce439` and
the same desktop game release recorded below. The served HTML now exactly
matches its prepared 54,010-byte source, SHA-256
`45408609ca022ba8a070e53fc412fb3332fc350f86a1d759e51a08a3bb6676bf`.
The injected loader is absent. Both desktop routes, all 20 raw/gzip objects,
33-object health readiness, isolation, disc ranges and anonymous denial (403)
pass fresh HTTP checks. Sharing remains owner-private.

Removing that workload does **not** resolve all runtime shortages:

| Hosted five-minute race/results window | Fresh submissions/s | Longest submission interval | Missing PCM | Result |
| --- | ---: | ---: | ---: | --- |
| Chrome 156.0.8078.79 | 59.945804 | 35.850 ms | 14,272 frames / 297.3 ms | Fail |
| Firefox 159.0 | 60.000060 | 20.020 ms | 192 frames / 4.0 ms | Fail |

Both keep valid image ownership, stable heaps and passing source clocks, with
no application errors or warnings. Firefox has zero long presentation gaps,
but its two underfilled audio quanta still fail the unchanged zero-shortage
gate. Its browser-recorded disc timings were read only after native measurement
ended: 107 requests overlap the window, including a 1.596-second request,
while presentation remains at 60 fps. Slow HTTP responses alone are therefore
not evidence of a blocking read or the cause of frame stalls. Chromium needs
its own timing correlation before assigning a cause.

The 40 ms copy-path audio reserve and Chromium's upload inside its presentation
callback remain investigation candidates, not proven causes. No gate was
relaxed, no failed gameplay window was replaced by a retry, and native work has
not started. Private evidence is retained under
`qa/webgpu-stall-fix-2026-11-05`. No GitHub CI was run or triggered.

## November 5 delayed-worker task recovery

The split renderer stopped registering a refresh callback for every native work
slice, but its recovery logic still required a refresh callback to win. A worker
task delayed past a refresh therefore could not activate bounded catch-up or
temporary timer recovery. The correction recognizes that delay directly and
races the recovery timer on both scheduler and message-channel paths. Normal
task delivery adds no timer. Recovery retains the existing eight-continuation /
three-millisecond bound, expires after 250 ms, and cannot extend itself through
timer wins. Existing FIFO and single-resume ownership are preserved.

A regression using the actual `EM_JS` body fails before the correction and
passes afterward for scheduler, missing API and synchronous-throw delivery.
It covers delayed delivery, count bounds, timer recovery, late rejection and
expiry. Queue wait, audio refill, pixel ownership, presentation, prefetch and
priming checks also pass locally. No GitHub CI was run or triggered.

The runtime source commit is `5ffe8e000d50962bfbc02e38d4f67a81e7ab8fac`.
The new Wasm SHA-256 is
`d14c07a1726444b0c160497d1d61386c765991647c572c3a1ec39ca1fc52803e`.
Only `ps2web.js` and `ps2web.wasm` differ from the previously qualified raw
release assets. The audio reserve, three-image pool, shaders and delivery gates
are unchanged. Each browser passed all eight actual GPU fixture modes,
including deliberate shader faults and two controlled readback failures, and
27 keyboard/standard-gamepad checkpoints through the real worker exports.

| Local five-minute race/results window | Fresh submissions/s | Longest submission interval | Missing PCM | Clock interval |
| --- | ---: | ---: | ---: | --- |
| Chrome 156.0.8078.79 | 60.002468 | 18.570 ms | 0 | −4.50 to +0.50 ms |
| Firefox 159.0 | 60.000007 | 18.960 ms | 0 | −3.14 to +1.80 ms |

Both reached race results, retained stable heaps and valid image ownership,
lost/replaced no images during measurement, and produced no application errors
or warnings. These were first qualification windows of the new runtime, with
ordinary card/menu startup and no profiling or concurrent builds/GPU tests.
The scope remains Linux desktop, 1280×800 DPR 1, 60 Hz and explicitly enabled
WebGPU; physical phone testing remains outside the requested scope.

The version 72 owner-private deployment used source commit
`792f107a851f43db46ca2b437654e4e28743b943`, desktop release
`c683778b4b76d0d799352f0d4fe57856a2d40cebe0bc01e03310a92a6924f0ab`.
All 20 uploaded raw/gzip objects match their hashes. Post-publication HTTP
checks confirm both desktop routes select the new release, all 33 required
objects are ready, isolation and disc ranges work, and anonymous access is
denied (403). Sharing remains owner-private.

The first eligible hosted Chromium five-minute race/results window failed:
59.855904 fresh submissions/s, 59.180 ms maximum interval and 35,200 missing
audio frames (733.3 ms total at 48 kHz). Image ownership, stable heap and source
clock checks passed, with no application errors or warnings. This is a real
failed hosted window and is retained; local passes do not override it. Hosted
Firefox verification was cancelled before measurement to evaluate the verified
hosting transformation difference; no completed Firefox gameplay result was
discarded. Version 73 results above supersede the pending hosting investigation.

A separate coalesced GPU-completion experiment passed Firefox but failed
Chromium's frame/audio gate and was withdrawn; it is absent from this release.
Profiling windows do not replace qualification. An initial hosted automation
window stopped at a menu and is explicitly excluded from gameplay evidence.
Private evidence and retained failures are under
`qa/webgpu-stall-fix-2026-11-05`; the preceding failures below remain unchanged.

## November 5 desktop requalification

The selected Wasm remains `92f54f9afd4cb2f4fb71b6ccadd0eda9f87f27f3794e5de6a2431d3778c02bb1`
from runtime commit `ec0a2ba`. All 11 local release assets and 20 published
raw/gzip desktop objects match the previously qualified bytes. The private
deployment still serves the expected release, isolation headers and disc byte
ranges, and rejects anonymous access.

Each fresh five-minute window entered Snow Jam through ordinary menus and the
QA card, at 1280×800 DPR 1 and 60 Hz, with WebGPU explicitly enabled. Profiling,
concurrent builds and GPU tests were excluded from these windows.

| Browser | Fresh submissions/s | Longest submission interval | Missing audio frames (48 kHz) | Gate |
| --- | ---: | ---: | ---: | --- |
| Chrome 156.0.8078.79 | 59.992422 | 32.310 ms | 512 | Fail |
| Firefox 159.0 | 59.890040 | 65.660 ms | 27,840 | Fail |

Both retained stable heaps, valid image ownership, zero image replacements
during measurement, passing source-clock checks and no application errors or
warnings. The unchanged gate requires no missing audio and a maximum successful
submission interval of 25 ms; the averages above do not override these failures.

Asset-free checks passed locally: 30 browser source commands, 20 native CTest
tests and 14 Wasm compile/execute commands. Actual GPU fixtures passed all eight
modes in each browser, including four deliberate shader faults and readback
failure recovery. No GitHub CI was run or triggered.

Both browsers also passed 27 keyboard and standard-gamepad checkpoints through
the production polling path and real native worker exports. These cover two
controllers, axes and trigger pressure, disconnect/reconnect, API denial and
recovery, hidden-tab pause, neutral input and resume ordering. The real browser
Gamepad API was checked before installing simulated controller snapshots;
physical controller hardware was not tested.

A separate 120-second Firefox timing diagnostic reproduced the shortage. Its
producer queue drained during a burst of delayed GPU mappings (read maps up to
34.38 ms), while presentation callbacks also arrived late. This narrows the
investigation; it does not establish a root cause or qualify a fix. Diagnostic
timings do not replace either failed five-minute baseline. Private evidence is
retained under `qa/webgpu-production-audit-2026-11-05`.

Saved version 71 remains on the owner-private site. No deployment or runtime
change was made during this audit. The November 2 successful results below
remain historical evidence for their exact browser versions and configurations.

## November 2 split-renderer scheduling correction

The owner-private deployment succeeded on November 2 at
<https://ssx3-browser-parmesh-2026.parmesh.chatgpt.site>.
Its Site source commit is `c09f34b0023a7254c4c0cac39bcad5cad1e3a4a8` and
immutable desktop release is
`b1200f73ad86d34ebc396d4e94a330d6f2b9f97d2b178691bf3c606ccdf353c9`.
All 20 raw/gzip objects were hash verified. Post-publication checks confirm the
selected desktop release, cross-origin isolation, disc byte ranges, readiness
of all 33 release/disc objects, and denied anonymous access (HTTP 403). Access
remains one owner and zero external visitors; the previous desktop build is
retained as the readiness fallback. The primary/compatibility builds are unchanged.

Separate five-minute checks of the actual published root also passed:

| Browser | Fresh submissions/s | Longest successful GPU submission interval | Missing PCM | Displayed images lost/replaced | Source-clock interval |
| --- | ---: | ---: | ---: | ---: | --- |
| Chrome 156 | 60.002422 | 20.960 ms | 0 | 0 | +5.55 to +10.45 ms |
| Firefox 158 | 60.000019 | 18.480 ms | 0 | 0 | −3.79 to +1.12 ms |

Both entered through ordinary menus and a QA card, continued through Snow Jam
race/results, retained stable heaps and valid slot ownership, and produced zero
application errors/warnings. The real browser Gamepad API was accessible on the
private HTTPS page in both browsers. These runs used origin-scoped private-auth
request interception and the same image/audio measurement observers, with no
native profiling or concurrent GPU tests/builds. Firefox produced 15 known
hosting-provider cookie-domain notices, retained separately from application
diagnostics. The 60 Hz / 1280×800 DPR 1 / explicitly enabled WebGPU desktop scope
below also applies here. Evidence is retained privately in
`qa/production-recovery-2026-11-01/live-source-task-yield-qualification.json`.

Staged private-HTTPS one-minute gameplay checks passed in both browsers:
Chrome 60.002764 fps / 18.500 ms maximum submission interval, Firefox 59.999593
fps / 18.140 ms. Both had zero missing PCM or displayed-image loss and passed
the unchanged source-clock and ownership checks. The first Chrome startup
window reached course loading/briefing over HTTPS and failed stable-heap
qualification while allocating the course. It is retained as a failed startup
window, and was not counted as gameplay. Subsequent runs visually confirm
race entry before measurement.

Native work slices previously registered and cancelled a redundant animation
callback even when the split renderer already had an independent presenter.
The split renderer now waits on its scheduled task without that extra refresh
callback. Standalone and buffered-surface scheduling retain their existing
refresh fallback, and rejected task requests retain message-channel recovery.
The native runtime, game translation, graphics rules, and frame/audio gates are
otherwise unchanged by this correction.

The source is `ec0a2ba02bf26909cbef71e010a56a0776e2338b`. Its fresh Wasm SHA-256 is
`92f54f9afd4cb2f4fb71b6ccadd0eda9f87f27f3794e5de6a2431d3778c02bb1`.
Native and Wasm CI passed. Each browser matched 600 successive prepared images
against the retained reference and passed 27 keyboard/standard-gamepad checks,
including multiple pads, disconnection, unavailable API recovery, focus changes,
and pause/resume. Controller snapshots were simulated through production polling
and native exports after checking the real browser Gamepad API.

Both five-minute performance runs used ordinary card/menu startup into Snow Jam
and continued through race/results, with no machine snapshot or profiling.

| Browser | Fresh submissions/s | Longest successful GPU submission interval | Missing PCM | Displayed images lost/replaced | Source-clock check |
| --- | ---: | ---: | ---: | ---: | --- |
| Chrome 156 | 60.002363 | 22.145 ms | 0 | 0 | Pass |
| Firefox 158 | 60.000063 | 18.300 ms | 0 | 0 | Pass |

Both retained a stable heap, valid image-slot ownership, and zero application
errors/warnings. The source audio/video clock interval remained entirely within
the existing 50 ms limit. Evidence is retained privately under
`qa/production-recovery-2026-11-01/source-worker-task-yield-qualification.json`.
These results apply to the recorded Linux desktop at 1280×800 CSS pixels, DPR 1,
with a 60 Hz display and WebGPU explicitly enabled. They do not certify physical
controllers, physical audio/display delivery, other hardware, or complete game
progression. Physical phone testing is outside the requested release scope.

The preceding `webgpu-v70` desktop checkpoint is described in
[its release notes](webgpu-v70.md). The version 71 correction above updates the
desktop WebGPU runtime. WebGL work was subsequently abandoned on November 5.

The release target is now the WebGPU player with keyboard and standard browser
gamepad support. The owner explicitly selected one graphics backend and removed
physical-phone testing from the release requirements. A hardware WebGPU adapter,
shared memory and cross-origin isolation are required. Firefox support depends
on WebGPU availability in that browser/platform configuration.

The near-60 results below belong to the WebGPU build. A separate experimental
WebGL renderer measured 19.55 fresh images/s during a short race-entry check;
it did not replace the hosted release. WebGL remains experimental in a separate branch and is not a
production fallback. Its rendering/performance failures are not regressions of
the WebGPU release.

The October 31 version 70 checkpoint used aligned audio pacing and full
three-image startup/resume priming on the owner-private hosted site. The
selected correction and its staged Firefox/Chromium qualification are recorded
below. Post-publication checks verify the selected live release, exact asset
bytes and isolation headers. New hosted five-minute Gravitude race/results
windows pass in both desktop browsers, as recorded below.
Live statistics remain opt-in through `?debug`. The preceding version 68 passed
staged and hosted five-minute two-player race/results windows; version 69 passed
staged five-minute later-peak windows. These results qualify their stated
configurations; complete game progression and physical audio/display delivery
remain unqualified.
The subsequent Much-2-Much exit-transition color observation is resolved below:
the captured pink matches the game's explicit final tint pass.

## Retained later-peak timing investigation

The initial comparisons in this section use the preceding native build. The
selected version69 runtime and its subsequent measurements are recorded below;
these earlier failures remain retained under their original checks.

A new five-minute Ruthless freeride comparison used the current source shell,
unchanged qualified native assets, and a separate sourced QA career card. Both
headed browsers ran at 1280×800 CSS pixels, DPR 1, with a calibrated 120 Hz
refresh rate and the documented Linux WebGPU settings. Ordinary controller
inputs included movement, wipeout recovery and reset. This checks later-peak
runtime behavior; it does not establish full-course completion or earned unlocks.

| Browser | Fresh submissions/s | Longest actual interval | Missing image/audio frames | Native/output-count difference | Original check |
| --- | ---: | ---: | ---: | ---: | --- |
| Chromium 156 | 60.002467 | 19.70 ms | 0 / 0 | +71.33 ms | Fails 50 ms clock tolerance |
| Firefox 158 | 60.000094 | 18.90 ms | 0 / 0 | +44.67 ms | Passes original check |

Both windows had no submission interval above 25 ms, producer replacements,
output clipping, or application errors/warnings. These clock results compare
native field duration with post-resampling output sample counts. They remain
recorded under the original check; source-audio clock qualification is still open. Boundary handoffs totaled only 3.47 ms, insufficient
to explain its 71.33 ms difference.
A separate 60-second Chromium diagnostic found matching native video/source-audio
elapsed time; converter output and queue changes accounted for that diagnostic's
28.67 ms difference. It does not supersede the failed five-minute window.
A private candidate aligned the emulation high-water threshold with the existing
40 ms copy-path rate-control target. It retained 60.002606 submissions/s, a
19.05 ms maximum actual interval and no image/audio loss, but its clock difference
was 96.00 ms. It was rejected. Boundary source-audio and native-video elapsed
time matched exactly; conversion removed 94.67 ms of output, with a further
-9.33 ms queue change in the independent ring-counter diagnostic. These are
software-clock measurements, not physical A/V synchronization measurements.
A subsequent private audio-consumption field clock kept source-video and audio
clock agreement within tolerance but did not pass delivery timing. With no extra
preparation allowance it measured -1.33 ms clock difference and two actual image
intervals of 25.33 / 25.57 ms. Allowing one field ahead measured +14.00 ms and one
26.08 ms interval. Both averaged approximately 60 fresh submissions/s with no
missing audio, image replacements or application errors/warnings. Both remain
unpublished; a clock pass alone is insufficient for release qualification.
Further two-field/copy-wait variants also failed delivery timing (25.20 / 26.01 ms
maxima) with no missing audio. They are not selected.

An independent asset-free regression now encodes a time code into the actual
PCM passed through the current converter and limiter. At ratio 0.9997, it checks
108,968 decoded sample positions over approximately five minutes of source audio.
The native field rate relative to output duration is 60.018067 fields/s. Raw
output counts differ from native duration by 90.00 ms, while decoded source-audio
time differs by only 0.3125 ms; the conservative source-clock interval is
[-1.160, +1.160] ms. A 100 ms video offset and an approximately 85 ms increase in
buffered source-audio delay both fail the unchanged 50 ms tolerance. This is a
counterexample to treating resampled output counts as the source clock, not a new
browser pass or a physical A/V measurement. See the regression in
[tests/audio_source_clock.cpp](../tests/audio_source_clock.cpp) and
[Libretro's explanation of dynamic rate control](https://docs.libretro.com/development/cores/dynamic-rate-control/).

The browser verifier now brackets source statistics and ring publication at one
read-counter instant. It includes converter/limiter delay, ratio limits and a
32-input-frame publication margin. The complete source-clock difference interval
must be inside (-50, +50) ms; overlap alone cannot pass. JavaScript checks use
actual PCM time-code fixtures and cover publication lag, unsigned rollover, PAL,
invalid observations, real buffered-delay rejection and inconclusive intervals.
The extracted native producer checks its publication boundary, including larger
input calls; a deliberate 64-input-packet mutant fails the 32-frame assertion.

New five-minute Ruthless windows used the unchanged player above, 1280×800/DPR 1,
and calibrated 120 Hz. No screenshots, builds or profiling ran inside them.

| Browser | Fresh submissions/s | Longest actual interval | Source-clock difference interval | Result |
| --- | ---: | ---: | ---: | --- |
| Chromium 156 | 60.002591 | 21.71 ms | [-36.01, -30.66] ms | Pass |
| Firefox 158 | 60.000090 | 18.74 ms | [-69.37, -63.96] ms | Fails 50 ms source-clock tolerance |

Both had zero lost/overwritten images, audio shortages, clipped/full-scale PCM,
producer replacements or application errors/warnings. Raw output-count differences
were +74.67 ms and +38.67 ms respectively; they are retained diagnostically.
The new source-clock check detects a Firefox failure that the old count comparison
would have missed. Its queue changed from 92.00 ms to 30.67 ms across the window.
Pause/resume buffering requires further work; later-peak A/V qualification remains
open. These windows include ordinary recovery/reset inputs, not course completion
or earned unlocks. No historical failed window is reclassified as a pass.
The unpublished native pacing candidates are not selected for release.
The hosted runtime has not changed as a result of these tests.

## Native pause acknowledgement during audio pacing

An asset-free threaded reproduction found that a pause arriving inside the
audio-backpressure loop could let pacing return without acknowledging pause.
The corrected loop acknowledges pause before continuing and rechecks the
unchanged 80 ms queue budget after resume. The regression also rejects the
original loop and a naive post-loop pause wait that skips the budget recheck.
All four native audio CTest checks, 32 input/pause scenarios and the 59-check
source-clock verifier pass. A local full native build with GCC 13 cannot compile
the existing Clang vector intrinsics; full source CI uses Clang separately.

The pinned SDK rebuilt the runtime and host from source. The final staged player
differs from the preceding qualified player only in `ps2web.wasm` and its gzip;
data, shell, JavaScript glue and worker helpers match exactly. Native SHA-256 is
`6327ae7e09c0feedd6652dfb764e2a222bbfb9e331ea204b761f13ff68ca20fe`.
Fresh visible browsers imported the separate sourced QA card through the UI,
reached Ruthless normally and ran independent five-minute gameplay windows.
Both used 1280×800, DPR 1 and calibrated 120 Hz with the documented Linux WebGPU
settings. No screenshot, build, profiling or native diagnostic request occurred
inside either measurement window.

| Browser | Duration | Fresh submissions/s | Longest actual interval | Source-clock difference interval | Result |
| --- | ---: | ---: | ---: | ---: | --- |
| Chromium 156 | 300.449 s | 60.002481 | 19.02 ms | [-46.70, -41.30] ms | Pass |
| Firefox 158 | 300.663 s | 59.999911 | 19.44 ms | [-37.33, -32.00] ms | Pass |

Both had zero actual submission intervals over 25 ms, lost/overwritten images,
producer replacements, pool underflows, missing audio, clipped/full-scale PCM
or application errors/warnings. The entire source-clock interval passes the
unchanged 50 ms tolerance. Raw post-resampling output-count differences were
+52.00 and +55.33 ms; these remain diagnostics rather than the source-clock gate.
Both browsers ended with acknowledged native pause and closed cleanly. These
new passes do not reclassify the earlier Firefox failure or establish its exact
cause. They qualify this staged binary and these desktop configurations, not
whole-game progression, every controller, physical A/V delivery or universal
60 fps.

The same staged binary subsequently passed all 27 native browser input
checkpoints in each browser: keyboard channels, all sixteen standard buttons,
both sticks/trigger pressure, two-player assignment, disconnect/reconnect,
API denial/recovery, focus loss, neutral acknowledged pause and held-input
restoration before resume. Both runs had no application errors/warnings and
closed cleanly. These instrumented input checks are separate from performance
measurement and do not certify every physical gamepad or Bluetooth connection.

Source commit `4188a2b` passed the native Clang and pinned-SDK Wasm CI jobs,
including all 18 CTest checks. The existing owner-private site was published as
version 69 from Sites source `dd6dd6c`. All immutable release objects were
uploaded and byte/gzip-verified before publication. Both desktop user-agent
routes return the exact packaged application document, allowing only the two
previously observed exact hosting-script templates. Health reports desktop
release `baf65c7f0a8ec629c06372a5f59fcc6426b486da5d0d5ec408624f0f47f0aad6`;
disc range requests pass and anonymous access is rejected with HTTP 401.
Fresh live Chromium and Firefox sessions then reached the rendered title screen,
called the real browser Gamepad API, and passed keyboard Escape pause, frozen
native fields and resume progress. Both closed paused without application
errors/warnings. Firefox reported 13 previously known Cloudflare cookie-domain
notifications separately. An initial smoke driver classified those page-error
notifications incorrectly; its failed result is retained, and the corrected
exact-message classification passed a fresh Firefox run. These are live
functional smoke checks, not additional five-minute timing windows.

## Version69 career race exit and save-and-quit

The unchanged version69 native binary passed a local, source-owned functional
career check using the actual earlier earned career export. A normal Snow Jam
qualifier finished sixth at 03:55; third place was 03:44. The results correctly
refused advancement. Restart completed its confirmation/loading/countdown flow.
The retry was voluntarily abandoned and correctly classified DNF. No new medal,
reward, semifinal advancement or later-peak unlock is claimed.

The first save-and-quit attempt selected an empty slot by mistake. The game
rejected the duplicate PLAYER1 name; canceling that save returned to the title.
That canceled attempt is retained and does not establish saved race progress.
After reloading the original career, the normal Mcomm Quit flow selected Save,
used the existing PLAYER1 slot and overwrite confirmation, displayed Save
complete, then returned to the title after Continue.

The actual Export card button downloaded 8,650,752 bytes at SHA-256
`d1214e7503c65d4d1cae9501d30adbd8c2b2f6c8d7ef74108253a4dceaba3230`.
The download matched the paused native card exactly. Browser-storage revisions
both reached 1, with no write or native card handoff pending. The original input
export remained unchanged.

Fresh headed Firefox imported that actual download through the UI. Native card
hashes before and after normal career loading matched the download exactly;
rendered mountain gameplay retained the $1,015 wallet and 1/5 collectible count.
The runs recorded 93 Chromium and 11 Firefox actions, zero application errors
or warnings, acknowledged final native pauses and clean browser closure. They
used 1280×800 and the documented Linux WebGPU settings, simulated standard-controller
snapshots through production polling, and no native state fixture, direct
guest-memory/card edit or altered game rule.
This adds finish/rejection, Restart, Give Up/DNF, canceled-save Quit and successful
save-and-quit/card-transfer coverage. It is not a new timing window or proof of
successful race/campaign advancement. Runtime and hosting assets are unchanged.

## Version69 Gravitude coverage and clock uncertainty

The same qualified native binary and all 23 production player files were used
for new local Gravitude career-qualifier checks. The separate sourced QA card
started with No medal and a 03:00 top time; its earning method remains unverified,
so it supplies access rather than evidence of earned unlocks. Moby completed
an ordinary Chromium run sixth at 04:12; third place was 04:01. Normal reset and
wipeout recovery were exercised. The original QA card and the native card bytes
remained unchanged. This functional run recorded 42 actions and no application
errors/warnings.

Fresh visible Firefox and Chromium profiles then ran separate five-minute
Gravitude windows at 1280×800, DPR 1 and calibrated 120 Hz, with the documented
Linux WebGPU settings. Normal crouch, periodic Square recovery/boost and one
Select reset were used. Racing and any finish/results tail are included; these
are not 300 seconds of uninterrupted racing. No captures, builds, profiling or
GPU-completion queries ran inside either window. The original image/loss gates
and full-interval 50 ms source-clock tolerance were unchanged.

| Browser | Duration | Fresh submissions/s | Longest actual interval | Source-clock difference interval | Full result |
| --- | ---: | ---: | ---: | ---: | --- |
| Firefox 158 | 300.650 s | 59.999915 | 19.640 ms | [-32.73, -27.27] ms | Pass |
| Chromium 156 | 300.506 s | 60.002458 | 19.745 ms | [-55.31, -33.36] ms | Not qualified: full clock interval exceeds tolerance |

Both had zero lost/overwritten images, producer replacements, pool underflows,
missing audio, clipped/full-scale PCM or application errors/warnings, and no
actual submission interval above 25 ms. Chromium's start observation crossed
native fields 8929→8930 while its source count stayed fixed. The resulting clock
interval is too wide to prove either a pass or drift beyond 50 ms; its entire
interval must pass, so this window remains unqualified. Raw output-count
comparisons were +49.33 ms for Firefox and +82.00 ms for Chromium, retained only as
diagnostics. No failure is reclassified and no tolerance is relaxed.

Post-window screens confirmed sixth-place finishes of 03:25 in Firefox and 03:51
in Chromium, without advancement. Firefox also displayed a top-five time entry;
Save Records was not selected, so record persistence is not claimed. Both
browsers paused and closed cleanly. Runtime and hosting assets remain unchanged.

Source inspection during the boundary investigation also found that the public
frame getter reads a plain `std::uint64_t` counter updated by the emulation thread while
the owner worker periodically reads it for status. Thread-safe publication and
state-restoration behavior need further verification; this is not established as
the cause of the clock interval. Local ThreadSanitizer probes could not start
because of an unexpected-memory-mapping runtime error; no sanitizer pass or
race diagnostic is claimed. This and the unresolved clock qualification remain
open before a broader production sign-off.

## Atomic frame-counter candidate

The native frame counter now uses atomic 64-bit storage for both public getters.
Saved-state serialization retains the existing eight-byte field through an
ordinary local value. All 19 native suites pass, including concurrent reads,
32-bit rollover and legacy state bytes; negative controls reject raw atomic
serialization and a narrowed field. The unchanged audio-clock verifier passes
59 checks across four decoded-PCM modes. Chromium and Firefox each pass all
27 native keyboard/controller checkpoints with no application errors/warnings.

The rebuilt candidate's native SHA-256 is
`bf65d6f0ddde903661ed3d0890f3bb1c07bd4433553cdb2f8149386938598785`;
all other production player bytes match version69. A fresh 300.486-second
Chromium Gravitude window delivered 60.002398 submissions/s, with a 22.550 ms
maximum interval and no image loss, producer replacements, pool underflows,
missing audio, clipped/full-scale PCM or application errors/warnings. Its full
source-clock interval, [-50.66, -45.34] ms, still crosses the 50 ms tolerance and
remains unqualified. Both frame observations were stable within a single field.
The queue changed from 83.33 to 30.67 ms while its configured target was 40 ms;
this motivates investigating the separate 80 ms producer high-water limit.
The atomic fix does not clear the clock qualification. No tolerance was relaxed
and the candidate has not been deployed; private version69 remains unchanged.

## Target-aligned audio pacing candidate

The next candidate paces the producer against its configured reserve: 40 ms for
copy presentation and 64 ms for the direct surface. Previously its independent
80 ms ceiling allowed the queue to start far above the converter's target and
drain during play. Pause acknowledgement and the post-resume budget recheck
remain in the pacing loop. Converter, limiter, renderer and source-clock verifier
are unchanged. This is a new candidate including the later pause/counter fixes;
the earlier target-aligned experiment rejected by the raw output-count metric
is not reclassified.

All 19 native checks pass. The pacing regression now tests both reserve
boundaries and pause/resume behavior for both paths. Negative controls reject
the fixed 80 ms ceiling, unacknowledged pause escape and a skipped resume budget.
Only native Wasm and its compressed copy changed from the counter candidate;
its native SHA-256 is
`39ecdb8495c63ecfb27d087bb1632f11707fc596a7ffdc258c8e82ea60d5aeb0`.

A fresh visible Chromium profile ran the same 300-second Gravitude procedure
at 1280×800, DPR 1 and calibrated 120 Hz with the documented Linux WebGPU flags.
The 300.458-second window passed all existing gates: 60.002594 fresh submissions/s,
a 20.065 ms maximum actual interval, no image loss/replacements or pool underflow,
no missing audio, clipped/full-scale PCM or application errors/warnings. The
entire source-clock interval is [+6.22, +11.11] ms. Queue snapshots were 31.33
and 39.33 ms; the raw output-count difference was +91.33 ms and remains diagnostic
only. No limits were changed and no capture/build/profile ran inside the window.

The post-window screen showed a new top-five time of 03:27 for Moby. Continue and
Save Records were not selected; qualifier ranking, advancement and record
persistence are not claimed. The measurement includes racing and the record
screen tail.

The completed fresh Firefox window lasted 300.653 seconds at 59.996680 fresh
submissions/s. Its source-clock interval, [-6.46, -1.54] ms, passes. It had no
missing audio, clipped/full-scale PCM, image overwrites, producer replacements,
pool underflow or application errors/warnings. One actual image interval reached
33.30 ms, with a 33.32 ms fresh-RAF gap, at approximately 105.6 seconds into the
window. This fails the unchanged 25 ms gate, so the candidate remains held.
The corresponding upload took 0.72 ms, canvas acquisition 0.02 ms and submission
0.02 ms; these observations do not establish the delay's cause. The old private
RAF context log had filled on normal alternate 120 Hz refreshes in the first
3.3 seconds, leaving no contemporaneous queue/clock history for that event.
The post-window qualifier screen confirmed Moby sixth at 04:18, without
advancement. Both browsers subsequently passed 27 native keyboard/controller
checkpoints each, with no application errors/warnings.

An earlier Firefox attempt aborted after the local HTTP test server exited with
SIGTERM (143), exhausting disc-read retries. It supplies no completed timing
result and remains separately retained. A fresh profile ran the completed window
above with a retained-terminal server whose liveness was checked throughout.
A subsequent diagnostic with bounded clock/queue/upload/message history had a
24.62 ms maximum actual submission interval but retained a 25.26 ms fresh-RAF
interval, so it also failed the unchanged image gate. Its source-clock interval
[+14.75, +19.92] ms passes. There were no image overwrites/replacements, audio
shortages, clipping or application errors/warnings. Its 108,239 history records
wrapped in fixed storage; the wall-time history trigger did not capture the
RAF-only near-limit event. The diagnostic does not clear the preceding failure. The next private observer
keeps the worst 16 contexts for actual and RAF gaps above a diagnostic-only
20 ms trigger; the release gates remain 25 ms and are byte-for-byte unchanged.
Controls cover the observed actual 24.62/RAF 25.26 ms split and a later 33.30 ms
event after more than the history capacity of normal entries.
The candidate has not been deployed or given full release qualification.

## Build workflow alignment and fresh translation

The SSX 3 shell scripts now share browser variant selection. The wrapper builds
its native translation, then a separate Asyncify translation without tail calls,
applying startup/effects gates and recorded vector programs to both. The default
build, play and optional local-host commands select
`build/web-ssx3-asyncify-worker`. Generic games retain their JSPI default;
explicit overrides select diagnostic variants consistently. Local hosting checks
all worker helpers before service changes and removes stale compressed files
that would otherwise shadow fresh bytes.

`scripts/test_web_workflow.py` exercises the actual scripts with stand-in heavy
tools, no disc or SDK download, and no real service changes. It covers both
translations and patch/vector destinations, build flags, play-directory
selection, helper/gzip publication, stale-gzip removal, a missing-helper guard,
explicit overrides, native-only mode and a project path containing spaces.
This workflow check is included in source CI; it is not a gameplay test.

A real fresh translation with the current native generators reproduced all 221
existing generated files byte-for-byte. A full pinned-SDK build compiled the
game archive, runtime and host from those files without archive reuse. Its game
archive SHA-256 matches the previous `1f22aff7…` archive, and all 23 player files,
including compressed assets, match the held audio-pacing candidate whose native
SHA-256 is `39ecdb84…`. This verifies fresh generation/build reproducibility for
that candidate; it does not clear its retained Firefox timing failure or qualify
all variants.

The private dual-trigger diagnostic then completed 300.647 seconds at 60.000154
fresh submissions/s, with a 19.30 ms maximum actual interval and 17.42 ms maximum
fresh-RAF interval. Source-clock bounds [-6.52, -1.48] ms pass. It had no image
loss/replacements, audio shortages, clipping or application errors/warnings.
The fixed history wrapped 108,235 records with no event above its 20 ms diagnostic
trigger. It did not reproduce the preceding 33.30 ms delay and remains
explicitly diagnostic-only; no earlier failure is reclassified. The post-window
screen showed Moby's top-five time 03:15; Continue/Save Records were not selected.
Hosting remains unchanged.

## Captured image availability deficit and rejected headroom experiment

A local Firefox diagnostic with native sampling recorded a 25.20 ms actual image
interval. Its private presenter history showed 8–9 ms callback intervals and
uploads below 1 ms, but a 32.38 ms gap between frame arrivals. The ready-image
queue was empty when the clock requested presentation. This identifies image
availability as the limiting condition in that profiled event; it does not
establish the upstream cause or attribute the earlier 33.30 ms failure. Earlier
native samples and delay markers were evicted before collection, preventing a
CPU/GC attribution. The profile remains diagnostic-only.

An experiment added 800 source samples (one 60 Hz field, approximately 16.7 ms)
to the aligned copy reserve, taking it from 40 ms to 56.67 ms while retaining 64 ms
for direct surfaces. It passed all 19 native suites and rebuilt successfully
(native SHA-256 `3c38c333f4ed38901b2193a0ea40587196163bb3315e0700afa1ea1fba7073f6`).
A fresh unprofiled Firefox Gravitude window lasted 300.709 seconds at 59.998478
fresh submissions/s, but one actual interval reached 25.26 ms at approximately
11.3 seconds. Its full source-clock interval [+18.61, +24.06] ms passed, with no
missing audio, image overwrites/replacements, pool underflow, clipping or
application errors/warnings. It fails the unchanged 25 ms image gate, so the
extra-field source change was reverted and the experiment was not selected or
deployed. Its code patch, binary and failed result remain retained privately.

The next profiler collector stops automatically after the first gap above 25 ms,
using a reserved private shared-counter cell from presenter to page. It also
copies schema metadata per snapshot so the private serializer cannot omit
repeated field labels. Controls verify that near-limit 24.62 ms events do not
signal, while 25.26 ms events do, without changing the release gate. A real
browser synthetic-control run verified renderer-to-page notification, automatic
close, retained native timing markers and 0.24 ms native/private marker alignment.
That abbreviated synthetic run supplies no gameplay, clock or release
qualification. No original failure is reclassified and hosting is unchanged.

The first ordinary gameplay run with that collector reached its 300.652-second
time limit without a late-frame signal. At a calibrated 120.014 Hz, local headed
Firefox produced 60.000047 actual submissions/s, a 20.18 ms maximum actual
interval and a 17.50 ms maximum fresh-RAF interval. The full source-clock bound
[-1.18, +3.85] ms passed; there were no missing audio samples, image
overwrites/replacements, pool underflows, clipping or application errors/warnings.
The bounded history wrapped 108,235 records and retained one 20.18 ms event at
approximately 90.2 seconds. Its native marker and samples were evicted by the
time-limit shutdown, so this capture provides no causal native attribution.
Firefox closed automatically and the 60 Hz desktop mode was restored. This is
an instrumented diagnostic, not a release qualification: the earlier 33.30 ms
and 25.20 ms failures remain unresolved, the extra-field experiment remains
rejected, and the aligned 40 ms candidate remains held without deployment.

A subsequent private collector adds a generation-checked shared producer history
to distinguish readback, pixel publication and message delivery. Its concurrency
control performed 200,000 writes and rejected in-progress/overwritten rows;
delegation checks cover successful, rejected and synchronously thrown readbacks.
A delayed synthetic event in real Firefox captured 329 producer records with
no skipped rows or application errors/warnings, and native/private markers
aligned within 0.48 ms. This validates capture wiring, not gameplay timing.

The ordinary Gravitude run then reproduced a real failure at approximately
3.67 seconds: a 25.20 ms actual interval and a 25.26 ms fresh-RAF interval.
Automatic shutdown retained both native markers, aligned within 0.78 ms, plus
the producer and presenter contexts. Pixels were published 34.60 ms apart and
arrived 34.54 ms apart. Matching slot IDs and generations bound the later
message's delivery to 0.06–0.32 ms; presenter callbacks stayed within 9.06 ms
and uploads within 0.86 ms in the captured context.

The runtime-owner worker's native profile records 5.97 ms of shrinking major GC,
7.81 ms of cycle collection, another 1.09 ms major GC and 0.08 ms cycle collection
during that publication gap, totaling 14.96 ms. Native samples independently
include Major GC and CC stacks in the same worker while the presenter mostly
waits for events. This identifies a producer-side GC/CC interruption contributing
to this captured image deficit; it neither explains every millisecond of the
gap nor attributes the earlier unprofiled 33.30 ms failure. The native marker
parser now distinguishes instant markers' zero absent endpoint from split
interval starts/ends, pairs retained split endpoints and excludes unmatched
endpoints. A focused fixture verifies these cases before attribution.

The diagnostic ended after 4.018 seconds, with no missing audio, image loss or
application errors/warnings; source-clock bounds [+4.17, +9.16] ms passed. It
fails the unchanged image gate. READ-promise instrumentation adds a microtask,
so the profile remains diagnostic-only. No browser preferences disabling GC,
release-limit changes, runtime selection or deployment followed this capture.

## Held full-depth priming experiment

Replaying the retained arrivals and refresh callbacks through the production
frame clock reproduces the missed due tick (25.22 ms between callback times).
Adding one initially ready image to that trace removes the missed tick, keeps
the maximum below 17.21 ms, and never exceeds the existing three-slot capacity.
This models hypothetical producer lead; it does not establish that a real
priming change sustains that lead or fixes the GC event.

A held JavaScript candidate requests three images before startup and resume,
including any pinned prepared upload. The generic producer default remains two;
native code, the 40 ms copy reserve and frame clock are unchanged. Targeted
checks pass startup/resume depth, prepared-image order/ownership, invalid-depth
rejection and slot recovery. Existing producer, presenter, Firefox preparation,
worker-client, shutdown and readback-progress checks also pass.

The staged candidate passed an unprofiled 300.679-second Firefox Gravitude
window at 60.000004 submissions/s, with a 20.68 ms maximum actual interval,
17.50 ms maximum fresh-RAF interval, source-clock bounds [-0.52, +4.52] ms, and
no image loss, missing audio, clipping or application errors/warnings. This
window alone cannot establish a fix: the preceding baseline also has clean
five-minute diagnostic windows. Chromium qualification remains outstanding.

A private static handler then blocked only the runtime owner for 15 ms about
every four seconds. Both configurations passed fifteen pauses with no image or
audio loss and no application errors/warnings. The candidate's 60.432-second
window peaked at 18.26 ms and had two/three producer-tracked images before all
fifteen pauses. The baseline's 60.444-second window peaked at 20.66 ms and had
one image before twelve pauses, two before three. Actual injected durations
were 15.00–15.10 ms (candidate) and 15.00–15.08 ms (baseline); both source-clock
intervals passed. These sampled queue counts establish additional tracked lead
at the injected instants, not a coherent consumer queue snapshot or causal
resolution of the earlier GC failure. Both passing means this fixture does not
discriminate that failure. At that checkpoint the source changes remained held
and undeployed; a producer-gap-triggered native capture was still needed to inspect a natural
publication interruption even when the presenter remains smooth.

## Selected pacing and priming correction

A new private collector saves producer context immediately on a publication gap
above 30 ms and stops native profiling even if presentation stays smooth. Its
real Firefox synthetic control retained 330 producer records and a native marker
within 1.56 ms; inactive/reset and exact-30-ms boundary checks pass. The control
is excluded from gameplay/performance qualification.

With the three-image candidate, ordinary Gravitude gameplay then produced a
33.98 ms publication gap. Its native marker aligned within 0.82 ms, with no
skipped history rows. The same runtime owner recorded 13.71 ms of GC/CC inside
that gap (5.93 ms shrinking major GC, 6.67 ms CC, 1.02 ms major GC, 0.09 ms CC).
Producer-tracked depth was three at the surrounding publications. Across the
4.015-second diagnostic window, actual image intervals stayed within 17.64 ms
and fresh-RAF intervals within 17.30 ms, with no image/audio loss or application
errors/warnings. This supports queue protection against the captured producer
interruption; it does not promise protection against arbitrary stalls or prove
the cause of every earlier failure. The profile is diagnostic-only.

The selected source pairs full three-image startup/resume priming with the
previously held producer pacing correction. The pacing ceiling now matches the
converter's existing reserve (40 ms copy, 64 ms direct surface), retaining native
pause acknowledgement and the post-resume budget recheck. Fixed-80-ms, escaped-
pause and skipped-budget negative controls are rejected. Generic pixel-producer
clients retain the two-image default; the game runtime requests three and counts
a prepared upload toward that depth. No GC preferences or release gates changed.

Both unprofiled five-minute Gravitude windows for this exact staged candidate
pass, at 1280×800 CSS pixels/DPR1 and calibrated 120 Hz:

| Browser | Submissions/s | Maximum actual interval | Maximum fresh-RAF interval | Source-clock bounds |
| --- | ---: | ---: | ---: | --- |
| Firefox | 60.000004 | 20.68 ms | 17.50 ms | [-0.52, +4.52] ms |
| Chromium | 60.002447 | 20.62 ms | 16.67 ms | [-7.10, -2.23] ms |

Both have no image overwrites/replacements, pool underflow, missing audio,
clipping or application errors/warnings. The native Wasm is SHA-256
`39ecdb8495c63ecfb27d087bb1632f11707fc596a7ffdc258c8e82ea60d5aeb0`.
The preceding native build-reproduction evidence applies; the additional changes
are the three worker JavaScript helpers and their tests.

Both browsers also pass all 27 native-worker keyboard/gamepad checkpoints,
including reconnects, temporary API denial, real focus/visibility loss, neutral
paused input and held-input restoration before unpause. Separate loaded-career
media checks measure approximately ten seconds of actual stereo PCM without
shortages/full-scale samples, prove that pause freezes both simulation and the
audio clock, and recover through explicit resume and simulated audio suspension.
Both finish acknowledged-paused with no application errors/warnings.

Media-probe setup failures are retained separately: an unguarded observer met an
unavailable AudioWorkletNode context; a no-card startup produced valid silence;
and an unhandled import confirmation prevented reload. The corrected probe uses
the established API guard, accepts its isolated QA import confirmation and
navigates the actual imported career before requiring audible stereo samples.
These excluded attempts are not reclassified as player defects or passing audio
qualification. No guest state or audio/scoring rules were edited.

All 19 native suites, the 28 browser-JavaScript workflow commands, and build/play
workflow checks pass locally. The local source-clock test used its supported
explicit native-fixture path; an excluded runner attempt requested an unbuilt
artifact belonging to a separate Wasm CI job. [Complete GitHub CI](https://github.com/therealparmesh/ssx3/actions/runs/41208542362)
passed for runtime commit `4aa0b55289ed60facd76ff08dc9b5d8c204e3b7c`.

Version70 was published privately from Site source commit
`c925c6e79fd8bf81aaca92117705a8ac94ede3d3`, using desktop release
`891ffd5a693e41d8903ce130291cb42d69ee4ee7ebca16bd5fc7c4e1b36381a3`.
All 20 raw/gzip assets were uploaded and verified before publication. The
packaged Worker artifact passed ESM validation and the existing routing,
isolation, range, upload, fallback and immutable-asset checks. Post-publication
HTTP checks verify that both desktop user agents select this release, its ten
raw assets match the tested bytes, and the isolation headers remain present.
An unauthenticated game-page request returned403. The Site retains its sole
owner allowlist with no external visitors/groups. The subsequent hosted
qualification is recorded below; the five-minute windows above are staged.
Full game progression, every physical controller/output and universal zero-drop
behavior remain unqualified.

## Version70 hosted timing, input and media verification

Fresh headed Firefox and Chromium profiles loaded the actual owner-private
version70 documents and immutable assets over HTTPS. Authentication headers were
restricted to the exact Site origin; no application response was replaced.
Ordinary menu/controller inputs loaded the separate QA career and entered
Gravitude. Actual qualifier rules and the countdown were visually verified
before measurement. Each window used 1280×800 CSS pixels, DPR1 and calibrated
120 Hz, with the documented Linux WebGPU settings. No screenshots, builds or
profiling ran inside either window.

| Browser | Duration | Submissions/s | Maximum actual interval | Maximum fresh-RAF interval | Source-clock bounds |
| --- | ---: | ---: | ---: | ---: | --- |
| Firefox | 300.647 s | 60.000035 | 19.20 ms | 17.38 ms | [-10.46, -5.54] ms |
| Chromium | 300.458 s | 60.002494 | 21.47 ms | 16.67 ms | [-4.46, +0.46] ms |

Both pass the unchanged submission-rate, 25 ms interval, zero-loss and 50 ms
source-clock gates, with no overwritten/replaced images, pool underflow, missing
audio, full-scale/clipped PCM or application errors/warnings. Chromium's raw
post-resampling output-count difference was +74.67 ms; its independently bounded
source clock passes. The windows include racing and the results tail, not five
minutes of uninterrupted active racing. Chromium's rendered qualifier result
shows Moby sixth at 04:03 with advancement refused. Firefox's end screen shows
Moby's 03:29 entry in Top 5 Record Times; no subsequent qualification, saved
record, reward or earned unlock is claimed. Both ended acknowledged-paused and
their test browsers closed with exit0.

The known Firefox hosting diagnostic, exactly `Cookie “__cf_bm” has been rejected
for invalid domain.`, occurred fifteen times via pageerror and was retained
separately. Two startup-only harness probes ended before measurement while this
event path was identified. Classification tests cover both console/pageerror
paths and retain every other error/warning in the original gate. No measured
failure was reclassified. Earlier fixed-delay setup screenshots showed movies
or loading rather than gameplay; adaptive ordinary navigation and the verified
countdown provide the gameplay evidence instead.

Both hosted browsers also passed all 27 native-worker input checkpoints. These
check actual keyboard events, all sixteen standard controller buttons, two
controller slots, sticks, analogue trigger pressure, reconnect/reordering,
temporary API denial/recovery, real tab visibility loss, stopped guest frames,
neutral paused input and held-input restoration before native unpause. Native
Gamepad API access was checked before installing synthetic controller snapshots.
There were no application errors/warnings. Firefox retained thirteen identical
hosting-cookie diagnostics separately. These instrumented checks establish the
browser/native input path, not physical controller mappings or latency.

Separate hosted media runs imported the QA card through the normal UI and
measured ten seconds of actual AudioWorklet PCM across the loading-to-freeride
transition. Firefox delivered 482,304 frames (195,628 with unequal stereo
channels, peak0.670); Chromium delivered 480,256 (158,711 stereo, peak0.624).
Neither lost samples or emitted full-scale PCM. The start images still show
loading; the end images show actual freeride, so these are not ten seconds of
continuous audible gameplay. The five-minute race windows above independently
check sustained stereo output.

Both media runs then verified that explicit pause freezes native frames and the
audio clock, Resume restores both, a simulated AudioContext suspension pauses
the native game, and a fresh gesture resumes it. Both ended acknowledged-paused
and closed with exit0, with no application errors/warnings. Firefox retained
fifteen identical hosting-cookie diagnostics separately. These checks use
software sample counters and lifecycle observations; physical output fidelity,
speaker/headphone routing and end-to-end A/V synchronization are not measured.
No application or hosted asset changed during this verification.

## Version70 Much-2-Much functional coverage

The actual owner-private version70 Chromium player loaded the separately sourced
QA career and entered Peak3 Much-2-Much Big Air through ordinary Transport menus.
The baseline event information showed No medal and an existing 185,000 record.
This card is used for course access only; its original unlock/earnings provenance
is unverified and supplies no earned-unlock evidence.

The first Heat1 finished and posted 1,280 points. Heat2 landed an 8,200-point
double-front-flip/900 grab combo, but the rider subsequently spent too long in
the pipe and the timer expired. The standings posted zero for that heat and
correctly refused advancement, sixth with 1,280 combined. Restart confirmation
returned to Heat1. That retry finished and posted 8,180 points. Its second heat
also landed an 8,180-point combo but timed out, posting zero; the final standings
again refused advancement, sixth with 8,180 combined. HUD totals during Heat2
include Heat1 and are not independent heat scores. No medal, reward, new record
or successful advancement was earned. The timeouts and wipeouts remain retained
as gameplay outcomes; they do not establish an application defect.

Normal Transport returned to Select Peak. Final acknowledged-paused card reads
still matched the imported 8,650,752-byte card at SHA-256
`33379fb6211a9a774675df3c260cab87df95494d61457382fb837a2de2ce1237`,
with all write revisions zero and no pending write. No in-game save was made.
The test browser closed with exit0 and no application errors/warnings. Inputs
used normal simulated standard-controller polling, without a native observer,
guest-memory/card edits, native save-state fixtures or altered rules. This adds a new
course's scored finish, timeout, restart, standings and return coverage; it is
not a new performance window, Firefox course check or complete progression.

An intermediate screenshot
after selecting Transport shows a nearly uniform pink image with a faint skip
prompt (98.18% of the game-image crop has RGB241/163/253). A later image, after
600 additional native frames, shows the correct Select Peak menu. This single
frame does not establish its duration, cause or parity with the original game;
the exit animation was not visually qualified at that checkpoint. The subsequent
source/pixel investigation is recorded below. Earlier screenshots prematurely
named transport/world/finish/standings are excluded from those claims when they
actually show a menu, loading, movie or active play. Select press/hold requests
also do not supply conclusive repositioning evidence in this run.

## Much-2-Much exit tint resolved

Unpaused screenshot sequences reproduce the exit image as part of a gradual
fade from Moby using his Mcomm into Select Peak. The same color appears with
Original visual effects enabled, so skipping the decorative functions is not
required for the observation. Captures and GPU observers are diagnostics only;
they supply no new performance qualification.

A read-only observer of the actual GS draw uploads records white untextured
fade triangles with rising alpha, followed by a final textured MODULATE pass.
That later pass reads and writes framebuffer0 as PSMCT32, disables alpha
blending and uses vertex RGBA(121,82,127,128). For a white texel, its fixed-point
modulation yields RGB(241,163,253), exactly matching the earlier uniform frame.
The final pass, rather than the preceding white fade alone, explains the pink.
No runtime color correction is warranted for this observation. This resolves
the specific captured exit color, not all cinematics or whole-game rendering.

The observer forwards uploads unchanged. Its parser fixtures check raw
HEAPU8 offsets, arena guard words, source colors and bounds, textured records,
invalid/small-record rejection and inactive behavior; an actual live control
also produces valid draw records. Earlier empty probes used an overly narrow
geometry filter or omitted the arena guard word and remain excluded. An initial
paused control observed no uploads and is not evidence of missing rendering.
The final Original capture used held viewport control at1280×800/DPR1 after a
secondary debugging connection cleared its own viewport override. Earlier
cropped Original setup images are excluded from viewport comparison. No guest
memory, card, rules or application assets were edited.

The asset-free GS GPU fixture now checks four fixed modulation colors, three
white-fade alpha levels and a complete white fade followed by that same tint.
It renders through the actual C++ renderer and WGSL shaders, checks every output
pixel, and exercises same-frame framebuffer texture feedback. Chromium and
Firefox each pass normal uploads, mapped staging and 2× rendering with no page,
GPU validation or fixture errors. The previous64-frame ordering/resize/readback
checks remain intact. The new cases use fixed expected pixels, including the
observed RGB241/163/253, without importing a game asset or copying shader helpers.

Both the menu return and byte-identical final QA card were verified before the
diagnostic browser and helpers closed cleanly. Read-only paused GPU storage
copies used additional diagnostic queue commands and are excluded from timing.
The selected runtime, immutable assets, private hosting and acceptance gates
remain unchanged.

## Current browser gamepad verification

The current source shell was rebuilt using the pinned SDK with the qualified
WebGPU worker assets (native SHA-256
`b8cf5dfe41f9cab9fbd5ca85907515737224f8659e99300887a65d880d2935f4`).
Both headed Chromium and Firefox pass 27 native-worker input checkpoints each,
with no application errors or warnings. The checks cover every standard gamepad
button, both sticks, analog pressure, two players, stable reconnect assignments,
temporary API denial, real tab hiding, neutral input after acknowledged pause and return to focus
and held-input restoration before native resume. Keyboard stick/D-pad channels
are checked independently. No player implementation change was needed.

The driver now checks secure-context and native Gamepad API access before
installing simulated controller snapshots. Both browsers pass this check and
all 27 input checkpoints. A controlled native API denial fails before Play,
with zero simulated-input checkpoints reached. This prevents the test fixture
from masking a browser permission failure.

Separate checks against the actual version 68 HTTPS document used ordinary
headed Chromium and Firefox without GPU overrides. Both had a secure,
cross-origin-isolated document and a callable, unmodified native Gamepad API.
No guest was started. These checks qualify controller API access; Firefox still
did not expose WebGPU in that configuration, so they are not new gameplay or
default-browser graphics qualifications. Site access and hosting were unchanged.

The diagnostic forwards calls to the actual native exports before recording
them; it supplies browser Gamepad API snapshots and does not substitute a guest
or modify game memory. It uses the documented Linux WebGPU enablement settings,
so it does not qualify default browser settings or physical-controller latency.
It is separate from timing qualification. The driver and reproduction contract
are in [browser gamepad checks](../tests/browser_gamepad/README.md).

The current shell is from source `f85e4af96277d92b39f272412f5d633024ac6792`, with hosting source `43e95691bdd160427bd4c195b0b24479e308c075`. Native assets are unchanged: desktop runtime source `43fb1f0b293353a4880d26c0302deaec1ebaf69e`, immutable release `289893fc3b9a64e8759a0a6bd222b1e9680ab048a95e555ed582098248f0a275`, native SHA-256 `b8cf5dfe41f9cab9fbd5ca85907515737224f8659e99300887a65d880d2935f4`. Version 67 is retained for rollback. Primary/compatibility players receive the same shell change while retaining their assets and earlier desktop qualification; there is no new standalone performance window. Game assets and private access credentials are excluded from this repository.

## Current worker career purchases and transfer

The current source shell and unchanged qualified WebGPU worker passed another
ordinary career save/transfer check. A legitimately earned career card started
with $3,515, Spin 1.0 and Tricks 1.0. The normal lodge shop purchased Spin 2.0
and Tricks 2.0 for $2,500, leaving $1,015. The game overwrote PLAYER1 and
reported Save complete. The actual player Export card button downloaded the
8,650,752-byte updated card; the original imported card remained unchanged.

A fresh headed Firefox profile imported that download through the player UI,
loaded PLAYER1 through the game, entered playable mountain gameplay and returned
to the lodge. The shop displayed Spin 2.0, Tricks 2.0 and $1,015. Acceleration
and Speed remained 1.2; Edging, Stability and Toughness remained 1.0. Existing
collectible progress also remained 1/5. Both browser sessions paused cleanly
and closed with no application errors or warnings.

This functional check used headed Chromium and Firefox on Linux at 1280×800,
the documented WebGPU enablement settings and simulated standard-controller
input. There were no guest-memory/card edits, altered game rules or native
observer wrappers. It adds purchase and subsequent save-transfer coverage;
it is not a new timing qualification or proof of later-peak progression.

## Later-peak loading and interaction checks

The unchanged WebGPU worker entered Peak 3's The Throne and Peak 2's Ruthless
backcountry in headed Chromium 156 and Firefox 158.0.1 on Linux at 1280×800,
using the documented WebGPU enablement settings. The checks exercised transport,
loading, cinematic skipping, controller movement and acknowledged host pause.
Ordinary terrain collisions and wipeouts were retained; Firefox also recovered
from a Ruthless wipeout through normal Square-button presses and resumed riding.
Both browsers closed with no application errors or warnings.

These checks used a separate QA card made from the public
[Apollo SSX 3 save](https://bucanero.github.io/apollo-saves/PS2/SLUS20772/).
The source archive is pinned to Apollo commit
`6715bd86c736a7808e9101eb4199aa79e59fbe57`. Standard mymc++ 3.2.0 PSV import
preserved all three save-file payloads byte-for-byte in a new card, which the
player imported and the game loaded through their ordinary UIs. The source
save's original earnings method is unverified. This is later-course access
coverage, not evidence of earning its unlocks. No save or game assets were
added to this repository, and the separately earned Zoe career was unchanged.

After entering The Throne, Chromium advanced another 900 native fields and
Firefox another 300; after entering Ruthless, both advanced another 600 before
inspection. These are short functional checks, including falls and slow movement,
not full-course completions or new timing qualifications. Normal later-peak
unlocks and complete progression remain unverified.

## Opt-in live statistics and current worker qualification

The version 67 split-screen Firefox failure remains recorded below. A new passive DOM/native profile captured seven in-window snapshot waits, each starting 1.30–2.20 ms after an FPS-label mutation. No other DOM changes, JavaScript canvas readbacks or overlapping GC/CC pause were recorded. The delayed 25.10 ms submission interval included an 11.84 ms snapshot wait. A private paint-containment prototype still produced a 25.38 ms interval and a 13.31 ms snapshot wait, so it was rejected.

A controlled detached-HUD diagnostic retained all frame calculations and recorded fourteen genuine FPS text changes, but produced no snapshot wait during its 60.02-second gameplay window. Its maximum actual interval was 19.66 ms with no image/audio loss or clipping. The only snapshot was in the subsequent pause/stop tail. This diagnostic is separate from normal performance qualification.

The source now keeps live FPS, detailed counters and GPU timings behind the existing debug opt-in. Normal frame callbacks retain startup and pending-save feedback without polling or repainting diagnostic metrics. Debug mode still reports real frame-rate changes and counter deltas. Sixteen direct/worker cases cover this behavior; the preceding shell fails the new regression. All 23 JavaScript suites and 50 CI suites pass. Chromium also verified the actual debug HUD, native frame progress and GPU/heap/audio/FPS fields, then acknowledged pause without errors.

The pinned SDK reproduced all preceding shells exactly before generating the changes. All compiled native/JavaScript/data/helper assets and gzip pairs are byte-identical. All three actual served application documents matched their packaged shells, allowing only the two reviewed hosting-script templates. No frame clock, queue capacity, audio target or game rule was changed. No native fixture or direct guest-memory/card edits were used.

| Window | Seconds | Fresh submissions/s | Worst actual interval, ms |
| --- | ---: | ---: | ---: |
| staged-split-firefox | 300.680 | 60.000109 | 19.160 |
| staged-split-chrome | 300.516 | 60.002326 | 19.785 |
| live-split-firefox | 300.734 | 60.000005 | 19.180 |
| live-split-chrome | 300.517 | 60.002325 | 20.080 |

These sequential headed Linux desktop windows used 120 Hz, 1280×800 and DPR 1, ordinary cold menu navigation, UI card import, keyboard Player 1 and a simulated standard controller for Player 2. Both riders' Snow Jam finishes were verified visually in each run. Racing and results tails are included; these are not 300 seconds of uninterrupted racing. No profile, capture, per-frame completion diagnostic or worker QA RPC ran during measurement. Intentional 120 Hz holds between the game's 60 fps images remain in the raw counts. The original 25 ms submission/fresh-image and 50 ms audio/emulation-clock limits remain unchanged.

All four windows had zero late intervals, image replacements/overwrites, pool underflows, missing audio, clipped/full-scale PCM frames or application errors/warnings. Known Firefox hosting-cookie warnings are separate. Each native pause was acknowledged, frame count froze, the browser closed and the display returned to 60 Hz. These bounded results qualify the current desktop split-screen fix; they do not guarantee every frame on every device or establish physical scanout, phone/controller/audio hardware or complete-game coverage.


## Default browser settings and renderer compatibility

The preceding timing qualifications use explicit Linux GPU enablement: Firefox `dom.webgpu.enabled=true`, and Chromium `--enable-unsafe-webgpu --enable-features=Vulkan`. A separate capability audit used fresh headed automation profiles with no explicit GPU flags/preferences. Other Puppeteer automation defaults still apply; these are not tests of every retail browser configuration or other operating system.

The actual version 68 HTTPS application document matched its packaged shell in all five probes. Secure context, cross-origin isolation and shared memory were available. Firefox 158.0.1 exposed no `navigator.gpu` and displayed the unsupported-browser message. Chromium 156.0.8078.47 exposed the API but returned no adapter, and the player stopped with the graphics-adapter help text. A separate Chromium compatibility-mode request also returned no adapter. Both browsers provided WebGL 2 with AMD renderer information. No Play click or gameplay qualification was claimed for these capability probes; their browsers closed cleanly. Firefox's known hosting-cookie warnings were separate from application failures.

Chrome documents a WebGPU compatibility mode targeting older graphics APIs, starting with Android. This is distinct from this project's Asyncify compatibility build, which still requires WebGPU. The local compatibility request above did not supply an adapter and is not an adopted workaround. See [Chrome's compatibility-mode announcement](https://developer.chrome.com/blog/new-in-webgpu-146).

A private feasibility test selected the existing CPU GS rasterizer in the runtime-worker environment while retaining the established hardware GPU presenter and test flags. The actual SSX 3 title rendered, but its 30.578-second window averaged only 18.546471 fresh submissions/s, with an 83.150 ms maximum interval, 563 intervals over 25 ms and 1,006,688 missing stereo frames. There were no application errors/warnings. Native pause and a frozen frame count were verified; the browser closed and the display returned to 60 Hz. This is a rejected CPU-headroom test, not a default-browser fallback or gameplay qualification. An initial helper-generation error stopped before browser launch and is retained separately.

The GS renderer and separate presenter require WebGPU. Supporting WebGL-only
configurations would require another renderer and presenter; that experiment
has been stopped in favor of the selected WebGPU release target. The capability
audit above is retained as evidence of the tested platform limits, rather than
as a promise to implement another backend. Version 68 and its native/hosting
assets were unchanged by that audit.


## Version67 FPS status update and 120 Hz qualification

Normal play previously wrote the complete debug string into the status element once per second, immediately replaced it with the short FPS label, and repeated both writes even when the label stayed unchanged. Normal play now calculates only the visible label and updates the DOM when that text changes. Debug mode retains its detailed metrics and counter baselines; genuine FPS changes and pending-save feedback remain visible. Twelve new direct/worker cases reproduce the preceding behavior and verify the correction. All 23 JavaScript suites pass locally; GitHub CI for the implementation passed all 50 suites (16 native, 23 JavaScript, 11 Wasm).

Earlier version 66 Firefox 120 Hz measurements remain failures: the normal five-minute window reached 27.20 ms, and a bounded scheduling diagnostic reached 28.18 ms. A separate timer probe found overdue timers alongside delayed RAF callbacks while three images were queued, so a same-worker timer fallback was not adopted. Two native Firefox profiles captured approximately 15.60 and 16.23 ms canvas snapshot waits overlapping 29.18 and 29.40 ms submission intervals. No GC/CC pause marker overlapped those captured intervals. The latter control removed external per-second polling and recorded no JavaScript canvas readback calls; the native waits persisted. These are findings for captured events, not a universal explanation for previous outliers.

After the status fix, a separate short profile recorded three snapshot intervals in 30.56 seconds, compared with sixteen in 14.98 seconds in the preceding no-external-poll control. That diagnostic is separate from performance qualification. The ordinary staged races used exact source-owned candidate HTML at the private HTTPS origin, with the original immutable native assets and disc fetched unchanged. Both were headed Linux desktop runs at 120 Hz, 1280×800 and DPR 1, with cold startup, UI card import, keyboard menu navigation and simulated standard-controller race input. No profile, screenshot capture, per-frame completion diagnostic or worker QA RPC ran in either measurement window.

| Staged browser | Seconds | Fresh submissions/s | Worst submission interval, ms |
| --- | ---: | ---: | ---: |
| Chromium 156 | 300.634 | 60.002543 | 19.680 |
| Firefox 158.0.1 | 300.907 | 59.999855 | 23.980 |

Both passed the unchanged 25 ms actual-submission/fresh-image and 50 ms audio/emulation-clock limits, with zero overwritten images, producer replacements, pool underflows, missing audio, clipped/full-scale PCM frames or application errors/warnings. Raw empty 120 Hz refreshes include intentional holds between the game's 60 fps images and are retained separately. Both browsers reached rendered Snow Jam results and closed cleanly; the original 60 Hz display mode was restored after each run. These windows establish measured desktop behavior, not a guaranteed minimum frame rate or physical scanout proof.

Version 67 deployed successfully with the same owner-only audience. All three actual served application documents matched the packaged desktop/primary/compatibility shells exactly, allowing only the two reviewed hosting script templates. All compiled native/JavaScript/helper assets remain byte-identical. The independent hosted Firefox race passed 300.904 seconds at 59.999983 fresh submissions/s, maximum interval 23.380 ms, with zero replacements, overwritten images, queue underflows, missing audio, clipping or application errors/warnings. Its audio/emulation-clock difference was 10 ms. The actual results screen showed Zoe fifth at 03:45. The hosted Chromium race also passed 300.645 seconds at 60.002550 submissions/s, maximum interval 21.860 ms, with zero image/audio loss, replacements, pool underflows, clipping or application errors/warnings. Its audio/emulation-clock difference was 16.000 ms; the rendered results showed Zoe sixth at 03:53. Firefox recorded 15 known hosting-cookie warnings separately; Chromium recorded 0. Both hosted checks used the actual served application document without replacement, reached normal rendered race results, acknowledged native pause, closed cleanly and restored the original display mode. These are bounded desktop qualifications; the remaining physical-device and complete-game sign-offs stay open.


## Historical version67 worker two-player racing

The actual version 67 desktop worker was cold-started in separate headed Chromium and Firefox sessions on Linux at 120 Hz, 1280×800 and DPR 1. The served application document matched the qualified shell exactly; immutable assets and disc were unchanged. Normal Multi Play menus used the keyboard to select Zoe as Player 1 and a second simulated standard gamepad to select Moby as Player 2. All Bragging Rights options remained Off/No. Separate views of both riders were verified before each accepted measurement. No native fixture, guest/card edit, unlock code or altered game rule was used.

| Browser | Seconds | Fresh submissions/s | Worst actual interval, ms | Intervals over 25 ms | Timing gate |
| --- | ---: | ---: | ---: | ---: | --- |
| Chromium 156 | 300.485 | 60.002450 | 19.790 | 0 | Pass |
| Firefox 158.0.1 | 300.691 | 59.995123 | 26.600 | 3 | Fail |

Both normal windows recorded zero image replacements, overwrites, pool underflows, missing audio, clipped/full-scale PCM frames or application errors/warnings. Firefox's known hosting-cookie warnings were recorded separately. The Wasm heap was 307.25 MiB. Audio/emulation-clock differences were 9.333 ms in Chromium and -26.667 ms in Firefox. Actual native pause acknowledgement and a frozen frame count were checked before each browser closed; the display was restored to 60 Hz. Measurement windows contained racing plus their results tail, with no screenshots, profiling or worker QA RPC during measurement.

Chromium's actual Multi Play Results screen showed Player 2 fourth at 03:42 and Player 1 fifth at 03:44. Inputs were released after 180 seconds, before either finish, so the standings remained visible. Firefox's earlier held controls advanced the results before capture; its subsequent top-five record screen showed Zoe at 03:29, but the second rider's finish is not qualified. A later Save Records screen was canceled; no completed record save or new persistence result is claimed. An initial Chromium attempt remained on the briefing screen throughout its timing window and is excluded from gameplay qualification. The corrected attempt used an isolated Continue press, followed by visual confirmation of both riders racing before measurement. Both attempts are retained.

A separate bounded Firefox diagnostic captured a 26.98 ms submission interval after 20.277 seconds of split-screen play. An overlapping native `PCanvasManager::Msg_GetSnapshot` wait lasted 14.745 ms; three images were queued before the missed/late callback, the clock remained near 8.33 ms and the upload took 0.98 ms. No overlapping GC/CC pause marker or JavaScript canvas readback was recorded. Six snapshot waits occupied 56.10 ms in the 20.595-second profile, with a 15.31 ms maximum. This narrows the captured delay to a native snapshot wait; it does not establish the caller, a fix, or the cause of every unprofiled delay. Profiling changes scheduling and is separate from normal qualification. The diagnostic paused and closed cleanly, restored the display, and exited with the expected timing-gate failure.

These version67 checks verified split-screen controls and Chromium timing within this environment; Firefox's 25 ms submission/fresh-image gate remained a production issue at that checkpoint. The earlier single-player qualifications did not cover that failure. The version68 opt-in statistics fix and subsequent five-minute two-player qualifications above supersede this status. No runtime or hosting change was made during the version67 checks themselves.

## Current worker first-use career

The unchanged version 65 worker also passed a fresh-profile first-use check without an imported card or pre-existing browser storage. Normal keyboard controls selected Zoe, entered playable mountain gameplay and opened Save game. The game identified the card as unformatted; accepting the default PLAYER1 name and the normal format confirmation produced Save complete. All three browser-storage revisions committed with no pending runtime write.

The actual Export card download matched the worker's 8,650,752 bytes at SHA-256 `17006d525563b12fa6536ce0d54ba304f6101c33a53efcbeb0a5851c31db2da4`. A full Chromium reload restored those exact bytes before Play. The game listed PLAYER1 and displayed Load complete. Firefox imported that actual download through the UI, retained the same hash, listed and loaded PLAYER1, restored Zoe's starting attributes and $0 wallet, and entered playable mountain gameplay. An ordinary wipeout and Square-button recovery are retained. Both browsers finished paused and closed with no application errors/warnings; Firefox's 15 known hosting-cookie warnings were separate. This verifies current-worker first formatting, initial save and cross-browser restoration, without a native observer, guest/card edits, altered rules or a new performance claim.

## Terminal failure input ordering

The source fix in `f15c9ec74ffa9fc64f9f6feacb363dbcd0a0897e` requests native pause before retiring input on terminal player failure. Previously that path sent neutral input to both controller ports before requesting pause. Releasing Cross can trigger a jump while the guest is running; the reproduced defect is the ordering exposure, not an observed gameplay jump or an explanation for earlier stalls. Failure now marks the player stopped before clearing local keyboard/touch state, so it sends no new guest input while waiting for native pause.

The preceding shell fails the new held-Cross regression with `pad, pad, pause`; the corrected shell passes all 32 input/pause scenarios and all 22 JavaScript suites. The pinned SDK reproduced each preceding desktop/primary/compatibility HTML file exactly before generating the three corrected shells. All compiled native/JavaScript/helper assets remain byte-identical. Staged Chromium and Firefox each passed three actual-native checkpoints with the current worker: held Cross, terminal pause without a neutral input dispatch, and a frozen frame count. The check withheld client knowledge of pause completion, not the native pause itself. Both showed the recovery UI, retained the actual previously game-created card exactly and restored it after Reload player at frame 0. Browsers closed cleanly with no application errors/warnings; Firefox's known hosting-cookie warnings were separate. An initial Chromium test assertion compared an unset failure flag with literal false; that driver-only attempt is retained separately from the passing retry. This is failure/recovery coverage, not a new performance window or physical-device qualification.

Version 66 deployed privately from hosting source `f853f7f1a77e3ddbbb72356c0546f2403f62e661`. All three actual served application documents matched their packaged desktop/primary/compatibility shells exactly, allowing only the reviewed hosting script templates. The unchanged native worker then passed the same three terminal/recovery checkpoints in each actual hosted Chromium and Firefox run: 12 native checkpoints across staged and live checks in total. Both live browsers retained and restored the exact card, closed cleanly, and logged no application errors or warnings. Version 65 remains the rollback; compiled assets and normal-play timing code are unchanged.

## Version65 current hosted desktop performance

The exact deployed version 65 application document and its original immutable native assets passed two new normal five-minute race/results windows, run sequentially on headed Chromium 156 and Firefox 158.0.1 on Linux at 60 Hz, 1280×800 and DPR 1. Each run used a cold start, UI memory-card import, keyboard navigation and simulated standard-controller race input. Actual hosted HTML matched the current packaged document exactly, allowing only the two previously reviewed Cloudflare JSD templates. No document/asset response replacement, capture, profiling, per-frame completion diagnostic or worker QA RPC ran inside either measurement window.

| Hosted browser | Seconds | Fresh submissions/s | Worst submission interval, ms | Missing images | Missing stereo frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium | 300.626 | 60.002516 | 21.215 | 0 | 0 |
| Firefox | 300.926 | 59.999908 | 20.280 | 0 | 0 |

Both passed the unchanged 25 ms submission-interval and 50 ms audio/emulation-clock limits, with clock differences 20.667 ms and 5.333 ms respectively. Both recorded zero overwritten images, producer replacements, presentation-pool underflows, actual clipped frames, full-scale PCM frames or application errors/warnings. Firefox's 15 known hosting-cookie warnings were recorded separately. Rendered Snow Jam results confirmed ordinary finishes: Zoe fifth at 03:43 in Chromium and sixth at 03:51 in Firefox. Both native pauses were acknowledged and both browsers closed with exit 0. These windows qualify the current desktop candidate within this environment; physical phones/controllers/audio/display delivery and complete progression remain unqualified.

## Version64 default desktop worker audio

The current native host and runtime were rebuilt for the dedicated desktop worker, retaining only the existing generated game archive. The seven worker helpers remain byte-identical to the preceding qualified desktop release. This brings the band-limited rate converter, shared-stereo peak control and pause-aware producer backpressure into the default desktop route. The native audio reserve target is 40 ms; this is an internal queue target, not a measurement of physical output latency. The standalone players and the prior desktop fallback are preserved.

The exact candidate passed 14 native control/pause checkpoints in each browser locally and another 14 on actual hosted Chromium: 42 checks total, with no application errors or warnings. Normal runs used keyboard menu navigation, UI memory-card import and simulated standard-controller race input, with no guest edits, save-state shortcut or altered rules. Headed Chromium 156 and Firefox 158.0.1 ran separately on Linux at 60 Hz, 1280×800 and DPR 1. No capture, profiling, per-frame completion diagnostics or worker QA RPC ran inside the timed windows.

| Window | Seconds | Fresh submissions/s | Worst submission interval, ms | Missing images | Missing stereo frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium local | 300.645 | 60.002490 | 18.990 | 0 | 0 |
| Firefox local | 300.921 | 59.999833 | 19.080 | 0 | 0 |
| Chromium live | 300.637 | 60.002431 | 21.010 | 0 | 0 |
| Firefox live | 300.843 | 59.999947 | 18.800 | 0 | 0 |

All four windows passed the unchanged 25 ms submission-interval and 50 ms audio/emulation-clock limits. They recorded zero overwritten images, producer replacements, presentation-pool underflows, actual clipped frames, full-scale PCM frames or application errors/warnings. Rendered results screens confirmed ordinary Snow Jam completion; these runs did not establish a medal or progression unlock. Hosted Firefox's 15 known Cloudflare cookie-domain warnings were recorded separately.

All 20 new raw/gzip release assets were uploaded and hash-verified. The actual hosted application documents matched the qualified candidate exactly, allowing only either of two precisely reviewed Cloudflare JSD templates. The first live verification rejected a changed JSD template; the application bytes were identical. Review isolated origin-safe script-URL construction and a matching per-request ray query. Four altered-script controls remain rejected. That initial fixture failure is retained, and no application change or timing-gate relaxation was needed. Hosting isolation/range/cache/upload checks and release-preservation tests passed. Physical devices, physical controllers/audio, broader modes and complete progression remain unqualified.

## Pause acknowledgement and focus recovery

Version62 fixes a reproduced native ordering exposure in version61: an ordinary widget pause sent both neutral controller states while the emulation worker was still running, before its native pause call. No delay was injected. This proves the ordering defect, not a particular guest jump/crash or the cause of earlier timing outliers. A normal Crow's Nest heat was reached during the investigation, but no medal or unlock was earned.

The player now requests pause before clearing local keyboard/touch state and sends neutral native input only after actual pause acknowledgement. The existing UI polling path retires that release; rapid Resume waits for acknowledgement, restores current input, then wakes the guest. Window focus loss also pauses first, because Firefox's active-tab-switch check exposed an earlier blur-driven release in the rejected widget-only candidate. Focus return requires a fresh Resume action. Hidden tabs can defer neutral delivery until visible while the guest remains stopped; stale resume work cannot clear later active input.

Thirty source pause/resume scenarios and all22 JavaScript suites passed. Four negative controls rejected the preceding shell, a reorder-only change, missing acknowledgement gating and the widget-only focus fix. Each staged browser passed14 actual-native checkpoints, including ordinary pause, temporarily withheld client acknowledgement, rapid Resume, real active-to-hidden switching, cancellation, held-input restoration and controlled terminal failure. Withholding the page readiness getter delays client knowledge, not the underlying native pause; native calls/readiness were observed independently on the real worker. The rebuilt native binary, linked JavaScript and seven worker helpers stayed byte-identical. The normal staged and actual-live checks below also passed with these diagnostic hooks removed.

## Earlier desktop release97 checks

Each window followed cold startup, memory-card import through the player UI and ordinary Single Event menus/default rules into a Snow Jam race and results. Headed Chromium 156 and Firefox 158.0.1 ran separately on the same Linux desktop at 60 Hz, 1280×800 CSS pixels and DPR 1. Linux WebGPU enablement was explicit. Simulated standard gamepad input drove the race; keyboard input navigated menus. This does not qualify physical controllers. GPU timestamps, per-frame completion requests, screen capture and profiling were disabled during these normal timed windows.

| Window | Seconds | Fresh submissions/s | Worst submission interval, ms | Missing images | Missing stereo frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium staged | 300.632 | 60.002445 | 21.925 | 0 | 0 |
| Firefox staged | 300.806 | 60.000039 | 19.800 | 0 | 0 |
| Chromium live | 300.628 | 60.002371 | 22.985 | 0 | 0 |
| Firefox live | 300.831 | 60.000081 | 19.680 | 0 | 0 |

All four also had zero overwritten images, presentation-pool underflows, producer replacements or application errors. Native/audio clock differences stayed within the existing 50-ms bound. Both actual live application documents matched the staged candidate exactly, allowing only the previously verified hosting-script template. The live checks used actual server documents and immutable assets, with no response substitution. Every existing acceptance gate, including the 25-ms submission-interval gate, remained unchanged.

An earlier qualification found a historical test browser actively emulating another game instance and closed it. Its influence on previous timing outliers is unknown. The earlier failed runs remain recorded; these passes do not establish their cause or guarantee universal absence of stalls. Future performance checks must verify that other historical game-test instances are stopped, close their own browser in cleanup, and keep builds/profiling/capture outside measurement.

## Live controller transport and tab recovery

The preceding version61 also passed eleven native-worker input checkpoints in each of Chromium and Firefox. Actual keyboard events and simulated standard controller snapshots traversed the production page/worker bridge into the real native input exports. The observer forwarded each native call successfully before recording it. Both browsers verified analogue trigger pressure, stable player-two ownership when player one disconnects, player-one keyboard fallback, reconnecting at a different browser index/reordered snapshot, temporary controller-access denial/recovery, and both controllers disconnected. A real tab switch released native input and paused the runtime; returning required a fresh Resume action, with held buttons, sticks and pressure restored before native unpause. Guest frames advanced afterward, and final pause was acknowledged. There were no application errors.

The first Firefox driver attempt rejected the keyboard API name `Space` before testing that input. Using its supported literal-space spelling corrected the driver; the clean complete run is the recorded result. This was not a player failure. The probes changed no application assets or game state and made no performance claim. Synthetic controllers do not qualify physical devices, vibration, USB/Bluetooth mappings or latency.

## Ordinary career save and cross-browser restoration

The preceding live version61 Chromium player loaded a previously game-created `PLAYER1` career through the normal menus. An in-game acceleration purchase changed 1.0 to 1.2 and cash from $508 to $258. Before Save Game, the worker's card still matched the imported original. The game then showed Save complete, both browser-storage revisions completed, and the actual Export card download matched the worker's 8,650,752 bytes. A full page reload restored those exact bytes; loading the career again visibly restored acceleration 1.2 and cash $258. Ordinary free ride then advanced and earned additional trick cash.

Firefox imported that actual Chromium export through the UI, loaded the career and showed acceleration 1.2/cash $258. A normal speed purchase changed 1.0 to 1.2, leaving $8. Save complete, the browser-storage commit, a matching real card export and byte-exact restoration after a full reload all passed. Loading the career again showed acceleration 1.2, speed 1.2 and cash $8. The byte checks were derived from the actual downloads, asynchronous worker card reads and reloaded cards; rendered screenshots supplied the separate visual value checks.

Both players finished paused and their test browsers closed, with no application errors or application warnings. Firefox also emitted the known hosting `__cf_bm` cookie-domain warning, recorded separately. No application assets, native save-state fixtures, game memory or card bytes were edited by the driver; purchases and saves used ordinary in-game controls. These functional checks add career persistence and cross-browser evidence, not a new performance window, event medals/unlocks, complete progression or physical-device qualification. A final Firefox image named free-ride actually showed a lodge Save progress prompt and is excluded from free-ride evidence.

## Concurrent card ownership and handoff

Live version62 passed nine same-profile ownership checkpoints in each desktop browser. A real career card was imported through the UI. A second tab was refused before creating a game runtime; Reload player still refused it while the owner remained open. Closing the owner allowed that same action to load the exact stored card. The new owner also survived its own reload. A third tab was refused, then acquired the card after the second owner closed. Both final players reached the actual Press START title, acknowledged pause and retained the imported 8,650,752 bytes exactly. All test browsers closed.

There were no application errors or unexpected warnings. Three intentional ownership refusals per browser logged the expected warning; Firefox also reported the known hosting-cookie warning. Earlier Firefox report attempts retained all functional checkpoints but failed to classify BiDi's opaque console Error handles. The final Firefox probe recorded each ownership Error.message synchronously in the document while forwarding original console logging; all three matched the displayed refusal. No native/input observer, game-state edit or application change was used. This adds real browser-lock and stored-card handoff coverage, with no new in-game save, earned progression, performance or physical-device qualification.

## Current career qualifier and return flow

On live version62, Chromium imported the actual Firefox-exported career card through the player UI and loaded `PLAYER1` using the normal game menus. Free ride showed the saved $8 balance. Transport entered Peak1's Crow's Nest Big Air event. Both qualifiers completed: Zoe scored 3,100 and 2,000, and the final standings correctly carried a combined 5,100 into sixth place. The game rejected advancement because the top three qualify. Transport then returned to Select Peak, where Peaks2/3 remained locked, and the Peak1 Freeride destinations opened normally.

The run used ordinary keyboard events and simulated standard gamepad snapshots through production input polling, with player pauses between observations. It used no native save-state fixture, game-memory edits, altered rules or fabricated scores. There were no application errors or warnings. No in-game save was performed, and the final worker card still matched the imported 8,650,752-byte card exactly. The browser finished with native pause acknowledged and was closed. This checks the unsuccessful qualification/results/return path; it does not verify a medal, unlock, newly earned progress persistence, Firefox event progression or a new performance window.

## Separate GPU diagnostic

An opt-in Chromium diagnostic on preceding source `25d915e` completed 180.435 seconds at 60.002658 submissions/s, with no image/audio loss or application errors. All 10,826 GPU completion requests completed; none were rejected/skipped, no RAF stamps were unknown and no clock errors occurred. At most two requests were outstanding. Maximum completion-notification lag was 16.965 ms after submit and 18.560 ms after RAF; maximum CPU submission interval was 19.470 ms. No natural late event reproduced.

Runtime frame/time/pool counters were frozen before awaiting presenter completion. Presenter audio/visual counters were frozen before GPU settlement. A controlled five-second delayed settlement verified that neither counter snapshot included that wait. Actual settlement took 0.055 ms. Completion requests can alter GPU progress, and notification lag includes scheduling delay: it is neither GPU execution time nor physical presentation time. This diagnostic is excluded from the normal checks above.

## Standalone fallback audit

The retained standalone assets were compared with current source and rebuilt on 2026-10-29. Both builds compiled all runtime and host translation units, retaining the generated game archives used by the corresponding browser mode. The compatibility Wasm matched the verified desktop Wasm byte for byte. The rebuilt standalone primary and compatibility players passed all 42 actual-native pause, resume, held-controller and real focus-switch checkpoints across primary Chromium, compatibility Chromium and compatibility Firefox. These are functional checks, not physical-controller qualification.

The rebuilt primary completed a normal 300.759-second Snow Jam race/results window at 60.002343 submissions/s with a 22.880 ms maximum actual submission interval. There were no missing or overwritten images, pool underflows, producer replacements or application errors. Actual audio consumption missed 64 samples across two quanta (1.333 ms total), so it failed the unchanged zero-underrun gate. Stereo PCM was nonzero with no full-scale samples. A separate 120.398-second startup-only 48 ms audio-reserve diagnostic also missed 32 actual samples; it was rejected rather than treated as a fix. Neither candidate was deployed. These results do not establish that the retained and rebuilt binaries differ in audible reliability; no matched causal comparison has established that.

An earlier HTML-only fallback candidate passed normal 300-second primary and compatibility Chromium windows but retained one 26.980 ms Firefox submission interval and one producer replacement in a separate short primary PCM check. The later rebuild is a different candidate, and its passing frame results do not erase those failures. The known-context guard in the QA observer prevents a WebGPU-less startup context from throwing; it changes neither per-frame measurement nor acceptance thresholds.

All these candidate checks staged the exact document and native assets through browser request interception while reading the real private HTTPS disc and importing a card through the player UI. The staging response was corrected to include the hosting isolation headers after an initial blocked-script startup attempt. The live version 62 desktop assets, hosting source, access audience and rollback remain unchanged. Whole-course fallback qualification in Firefox and compatibility Chromium has not been completed for the rebuilt assets. Production sign-off remains open.

The subsequent four-slot copy-pool experiment also failed: a 300.769-second primary race ran at 60.002573 submissions/s with a 23.470 ms maximum interval and no image loss or replacement, but missed 448 actual audio samples (9.333 ms). Its source changes were restored. Native diagnostics then captured shortages outside host pacing, native GS/VU fences, render/VU queue capacity waits and disc-slot waits. The most recent preceding fence was the GS presentation backlog, but the snapshots do not establish that this prior wait caused the later shortage. Saturated timestamps from the first diagnostic were excluded; a finer diagnostic corrected that clock conversion. Its completed readout retained the overall stage histogram, but omitted the separate low-reserve histogram, so no low-reserve stage-distribution claim is made.

A private producer-side dynamic-rate proof followed the approach described by [Libretro's dynamic rate control documentation](https://docs.libretro.com/development/cores/dynamic-rate-control/). The worklet consumer, actual sample-loss detection and three-slot image pool stayed unchanged; the producer counted ring overflow explicitly. A 120.399-second primary Snow Jam diagnostic ran at 60.002875 submissions/s, maximum interval 21.865 ms, with zero missing audio samples, image losses, producer replacements, ring overflows or application errors. Observed reserve rose from about 7 ms to about 40 ms. Peak conversion ratio was 1.0041963, within the 0.5% bound. This was a partial-course diagnostic, not a normal full-course qualification. Its linear interpolation is not selected for production: an independent half-sample sine-response check found approximately 3.01 dB attenuation at 12 kHz and 11.74 dB at 20 kHz. A band-limited streaming resampler and independent fidelity verification are required before adopting this path. The live release remains unchanged.

## Band-limited audio development checks

The source candidate now uses a fixed-memory, 96-tap windowed-sinc stereo converter with bounded rate correction around a 40 ms output reserve. The existing worklet, 16-bit ring format and image pool are unchanged. Output capacity is reserved before consuming input; a full ring applies backpressure and can acknowledge pause while blocked. Independent native and Wasm tests include final 16-bit quantization: sampled passband error is 0.001254 dB through 20 kHz, minimum fitted-tone SNR is 83.19 dB, and measured alias rejection is 73.57 dB. Streaming partitions, rate changes, invalid input, constant signals and fixed output bounds pass. Address/undefined-behavior sanitizers pass. Release builds keep test assertions enabled.

The first in-game sinc screen lost no samples or images but introduced 351 quantization-clipped frames, so it was rejected for deployment. The updated candidate adds fixed-memory, shared-stereo lookahead peak control with smooth gain ramps and an approximately 10 ms release. A 32-frame output block supplies lookahead; combined with the sinc's 48-frame lookahead, publication adds roughly 2–3 ms before the existing output reserve. Tests verify the peak ceiling, stereo preservation, smooth gain changes, complete tail delivery, invalid-value rejection and no processing allocations. Compiled linear-interpolation and per-channel hard-clipping controls fail the independent fidelity/stereo tests. A fixture using the actual producer functions also verifies full/63/64-slot admission, pause acknowledgement under backpressure, source admission, stereo data and counter rollover.

The peak-controlled primary passed all 14 native interaction checkpoints and a 60.278-second Chromium game screen at 60.002869 submissions/s, maximum interval 17.765 ms. There were zero missing samples, image losses, producer replacements, actual clipped frames, full-scale PCM samples or producer capacity waits. Maximum pre-limit peak was 1.0201445 and minimum gain was 0.9801935; peak correction prevented saturation instead of clamping those transients. This is a short partial-course screen, not a full race or Firefox qualification. CI now runs native producer/converter tests and the converter's Wasm fidelity tests. At that development checkpoint, full normal race qualification and deployment were still pending. The version63 and version64 results recorded in this document supersede that status.

## Remaining sign-off

Physical-phone testing is outside the current release scope at the owner's
request. Phone compatibility, sustained performance, memory pressure, thermal
behavior and touch play are unqualified; they are not a pending release gate.

- Physical USB/Bluetooth controller mappings, disconnect/reconnect behavior and latency, plus physical speaker/headphone/Bluetooth audio and A/V synchronization.
- Full normal progression, unlocks, medals and broader courses/modes. The recorded race windows and earlier save/recovery checks do not establish complete game coverage.
- Physical display delivery and historical rare timing events. CPU submissions, completion notifications and screenshots alone do not prove physical scanout timing.

See [validation scope](validation.md) for the individual fixes, controlled fault tests, earlier rejected candidates and measurement limitations. These results are bounded desktop evidence, not a bug-free or universal 60-fps guarantee.

## Version63 standalone audio and GPU pacing

The band-limited primary completed a normal 300.771-second Chromium Snow Jam run at 60.002505 submissions/s, maximum interval 21.425 ms. No image loss, producer replacement, audio underrun, actual clipped frame, full-scale PCM sample or application error was recorded. Audio/emulation clock difference was 4.667 ms. The rendered result was Zoe in sixth at 03:54; this verifies race completion, not a win or progression unlock.

The first compatibility run with the same 40 ms audio target was rejected: Firefox recorded 21 producer image replacements, 330 ms clock difference and two submission intervals of 26.00/25.52 ms. Actual audio remained continuous and unclipped. The original failure is retained; neither the 25 ms interval gate nor zero-loss checks were relaxed.

The follow-up host selects a 64 ms audio target for GPU presentation, which waits before GS acknowledgment, while retaining 40 ms for the copy presenter, which acknowledges first. Rate-controlled GPU presentation now waits for an actual free slot at supported display cadences of at least 60 Hz even when audio reserve is low. Legacy hosts keep their prior predictive audio gate. Extracted production-code tests cover 60/90/120/144/240 Hz, both yield settings, low reserve, free-slot admission and pause/failure/reload cancellation. All 22 JavaScript regression suites and the native producer/disc fixtures pass.

This compatibility candidate passed all 14 native interaction checkpoints and a normal 301.062-second Firefox run at 59.999940 submissions/s, maximum interval 24.540 ms. All 18,063 presentation intervals had an image, with zero producer replacements, overwritten images, long intervals or audio underruns. There were zero actual clipped or full-scale PCM samples and no application errors/warnings. Audio/emulation clock difference was -16.667 ms. The actual results screen showed Zoe sixth at 03:59. This is desktop evidence; physical phone and physical-controller qualification remain outstanding. Chromium compatibility and the rebuilt primary subsequently passed their own normal runs. All three final hosts passed 14 native input/pause checkpoints each. The exact qualified HTML/assets were deployed privately as version63; the default desktop worker release remains byte-identical. GitHub source CI passed all49 suites (16 native, 22 JavaScript, 11 Wasm).


| Version63 standalone window | Seconds | Submissions/s | Worst interval, ms | Lost/replaced images | Missing/clipped PCM frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Firefox compatibility | 301.062 | 59.999940 | 24.540 | 0 | 0 |
| Chromium compatibility | 300.775 | 60.002420 | 21.365 | 0 | 0 |
| Chromium primary | 300.754 | 60.002418 | 21.265 | 0 | 0 |

The rebuilt primary's actual result was Zoe sixth at 03:47. CPU submission timestamps and instrumented worklet sample counters establish these results; physical display scanout and audible quality on real phones are separate, unqualified measurements. Live documents for explicit primary/compatibility and both default desktop browser routes match the packaged application exactly, allowing only two exact observed Cloudflare challenge templates with matching ray parameters. The initial live verification rejected a new hosting template before gameplay; that attempt and verifier negative controls are retained. The hosting-only script change did not change the application document.


## Live replay persistence and cross-browser playback

Version63's unchanged default desktop worker passed a new replay-save flow. Chromium loaded the existing career, completed Crow's Nest qualifiers at 15,581 and 10,760 points, and correctly finished fourth at a combined 26,341, below the 38,380 advancement threshold. No medal, unlock or successful advancement was earned. The heat2 HUD showed the combined score; individual scores were verified separately in the final standings.

The game saved the resulting replay and displayed Save complete. Both browser-storage revisions finished with no pending native write. A full page reload restored the exact 8,650,752-byte card; the actual Export card download matched it at SHA-256 `b378070441b9ab67629d8934feddca1541e29e580cf60767b1da4cb6e73341f1`. The game listed `Replay0`, loaded it and rendered playback. Camera changes, forward seek and playback progression were visually verified. An initial export probe clicked beneath the paused overlay and produced no download; the passing export used the visible overlay Options control and checked the actual downloaded bytes.

Firefox imported that actual Chromium download through the UI. It retained the same card hash, listed and loaded `Replay0`, rendered playback, changed camera mode and sought forward. Explicit Exit replay returned to the title screen; subsequently loading the original `PLAYER1` career also displayed Load complete. The loaded-replay menu omits Save replay, so an earlier attempt that selected Continue is excluded from exit evidence. At that checkpoint, backward-seek attempts were not visually conclusive; subsequent focused checks are recorded below.

The functional runs recorded 221 Chromium and 52 Firefox actions, zero application errors/warnings, and final acknowledged native pauses before both browsers closed. Firefox's 15 known hosting-cookie warnings were classified separately. Actual server documents and immutable assets were used with origin-scoped authentication interception only. No native state fixture, game-memory edit, altered score/rule, application change or new deployment was used. This adds replay persistence/playback and existing-career coexistence coverage, not new performance, earned career progression, physical-device/controller or physical A/V qualification.


## Live replay checkpoint controls

A focused version63 diagnostic resolved the backward-skip uncertainty without changing the player. For the saved `Replay0`, read-only inspection identified replay checkpoints at frames 0, 960, 1,440 and 2,909. In Chromium, a fresh simulated L1 press moved the replay from frame 1,987 to 1,440, and keyboard Q then moved 1,440 to 960. The rendered timeline independently moved left from x648.5 to x565 for the keyboard skip. These are checkpoint skips, not evidence of continuous reverse playback.

Both Chromium and Firefox then passed three keyboard and three simulated-gamepad forward/backward cycles each. Every forward press reached replay frame960; every backward press returned to frame0. Firefox screenshots independently showed the timeline pointer at x565 before the skip and x401 afterward. The test observer called each original native input export successfully before recording it; read-only guest-state snapshots and separate rendered screenshots supplied the game-level evidence. Multi-field shared-memory snapshots are diagnostic, not coherent atomic snapshots.

A controlled held-input check retained guest L1 through a native widget pause/resume. The already-held control generated no new skip at frame960; an active release followed by a fresh press moved it to frame0. Earlier held-only observations remain retained and are not used as proof of a defect or assigned a cause retroactively. An attempted R1 press while L1 remained held did not advance and is excluded from the passing forward-control claims; the repeated passing cycles used separate fresh presses with neutral input between them.

Both browsers ended paused and closed with no application errors/warnings, and the replay card retained SHA-256 `b378070441b9ab67629d8934feddca1541e29e580cf60767b1da4cb6e73341f1`. Firefox recorded its known hosting-cookie warnings separately. Initial diagnostic card reads while the guest was active were correctly refused; final hashes were obtained after acknowledged pause. One Firefox signature-inspection probe rejected a SharedArrayBuffer-backed TextDecoder argument and was corrected in the test helper. These excluded probe attempts changed no application code or guest data. The original executable was inspected privately; no game code/assets, fixture or direct guest-memory writes were introduced into the repository. This is functional coverage, not a new performance, physical-controller, phone, medal or unlock qualification.

## Earning and restoring career cash

Version 63's unchanged default desktop player now has an ordinary earned-reward persistence check. Chromium loaded an actual earlier career export. Buy Attributes showed cash $258, acceleration 1.2 and speed 1.0. After leaving the lodge, a normally controlled BS 360 Method landed and increased cash to $260. Before saving, the worker card still matched the imported card exactly. Transport returned to Green Station, and the normal Save Game flow displayed Save complete with both browser-storage revisions at 1 and no pending write.

The actual 8,650,752-byte Export card download matched the saved worker card at SHA-256 `ede3c7e80e66702b078c6bf1ceb5450db81716929a39a4081fea0ee69b49a9fc`. A full page reload restored those exact bytes. Normal career loading preserved the attributes, and rendered gameplay showed cash $260. Firefox then imported that actual Chromium download through the UI, loaded the career and also visibly restored $260 with the same card hash.

The runs recorded 105 Chromium and 18 Firefox actions, with no application errors/warnings or driver errors. Firefox's 15 known hosting-cookie warnings were recorded separately. Both browsers ended with native pause acknowledged and closed. Inputs used actual keyboard events and simulated standard controller snapshots through production polling, with no native observer, state fixture, guest-memory/card edit, altered rule or application change. This verifies earned freeride cash and its restoration across reload and browsers; it does not establish medals, unlocks, complete progression, physical-device/controller/audio qualification or a new performance window.

## Version64 collectible persistence

The unchanged default desktop worker passed an ordinary collectible save/restore check. Chromium imported the actual earlier career card and collected two R&B snowflakes, each visibly awarding $500. The course information screen showed Collectibles 2/30 and Big Challenges 0/8 after leaving the tournament. The first heat timed out: its displayed 14,257 points became a posted score of zero, sixth place. The second heat was voluntarily abandoned to return to freeride, recording DNF. No medal or advancement was earned. Navigation also entered a nearby Big Air gate unintentionally; that event was abandoned normally and is not counted as progression coverage.

The normal Mcomm Options → Save game flow displayed Save complete, with browser-storage revisions both at 1 and no pending write. The actual 8,650,752-byte Export card download matched the native saved card at SHA-256 `d242abc11e2a6784ac152cbb94ddebb3b72c5219a5b38873a2b9c1292009f33d`. A full Chromium page reload restored those exact bytes before startup. Normal career loading then visibly restored R&B Collectibles 2/30, the $1,015 wallet and the existing acceleration/speed 1.2 upgrades.

Firefox imported that actual Chromium download through the UI and independently restored the same card hash, R&B Collectibles 2/30, wallet and upgrades. Both browsers ended paused with the card unchanged and closed cleanly. The runs recorded 258 Chromium and 28 Firefox actions, with zero application errors/warnings or driver exceptions; Firefox's 15 known hosting-cookie warnings were separate. Initial harness setup and navigation mistakes are retained in the private evidence. A read-only Chromium heap scan and host-controller byte check confirmed pressure mode and delivered stick values; no guest scoring state was interpreted or edited. Post-reload Chromium and Firefox used no native diagnostic. Inputs followed normal keyboard and simulated standard-controller polling, with no card edits, native state fixture, cheat unlock or altered rule.

This verifies collectible progress, normal in-game saving, reload restoration and actual-card interchange across browsers. It does not establish tournament advancement, complete progression, a new performance window or physical-device/controller/audio qualification. Runtime and hosting assets stayed unchanged; the README now makes the required in-game save step explicit before exporting a card.

## Independent keyboard stick and D-pad input

The keyboard now keeps WASD on the left analogue stick and arrow keys on the D-pad. Previously, arrows also drove the stick: holding A with Right Arrow cancelled left-stick left, preventing a combination available on a controller. Arrows still provide the game's D-pad steering; they no longer move the analogue stick. The on-screen help and README identify the separate channels. Physical controller mappings are unchanged.

A regression against the preceding source reproduced the cancellation before the fix. The corrected input/pause suite passes 31 scenarios. Source-owned candidate HTML then passed 11 native worker input checkpoints in each of Chromium and Firefox: opposite stick/D-pad directions, two sticks plus D-pad, opposing stick keys, release, pause, simulated standard controllers, stable player-two assignment after player-one disconnect, and keyboard input with a restricted controller API. These functional checks use actual browser keyboard events and production input polling, with a diagnostic observer of native input exports; no guest memory, scoring rules or card contents were edited. Both browsers finished paused and closed with zero application errors/warnings; Firefox's known hosting-cookie warnings were recorded separately.

The pinned SDK reproduced the preceding HTML byte for byte before generating the changed shells for desktop, primary and compatibility players. All compiled game/runtime, audio, renderer and worker helper assets remain byte-identical to their qualified releases. This is an input correction with functional browser evidence, not a new performance window, successful tournament progression or physical-device qualification.

## Ordinary career medal and reward

The unchanged version 65 desktop player completed an ordinary Crow's Nest Big Air tournament from the actual previously exported career card. The in-game Controller Settings screen confirmed Default for both players; settings and rules were left unchanged. Zoe's two qualifiers posted 23,565 and 22,749, totaling 46,314 for third place above the 39,960 cutoff. The normal standings explicitly advanced the career to the final round.

The solo final posted 23,169, above Allegra's 22,920. The podium, Final Results screen and bronze icon confirmed third place and a Bronze medal; the reward screen awarded $2,500. The Peak1 information screen then showed Freestyle 1/5 while Peaks2/3 remained locked. A late rail wipeout and normal Square-button recovery are retained in the evidence. Some prematurely named screenshots show pre-finish play or text-free menu transitions and are excluded as standings or advancement proof.

The normal Mcomm Options → Save game flow displayed Save complete, with both browser-storage revisions at 2 and no pending write. The actual 8,650,752-byte Export card download matched the native saved card at SHA-256 `994844dc4432282df803acecda771854ae7ab4e8aaf437a984f51aba934521a7`. A full Chromium reload restored those exact bytes before startup. Normal career loading visibly restored Crow's Nest Medal: Bronze, Peak1 Freestyle 1/5, the $3,515 wallet and the existing acceleration/speed 1.2 upgrades.

Firefox imported that actual Chromium download through the UI and independently restored the same medal, goal count, wallet, upgrades and card hash. Both browsers ended paused with the card unchanged and closed cleanly. The runs recorded 242 Chromium and 27 Firefox actions, with zero application errors/warnings or driver exceptions; Firefox's 15 known hosting-cookie warnings were separate. The course's existing 72,000 top score was unchanged and is not claimed as a new record.

Inputs used ordinary browser keyboard events and simulated standard-controller snapshots through production polling. No native input/scoring observer, guest-memory/card edit, save-state fixture, cheat unlock or altered game rule was used. Public player frame/card APIs supplied lifecycle and file-integrity checks, not score fabrication. This establishes successful ordinary qualifier advancement, final completion and an earned medal/reward on Chromium; it does not qualify all events, later-peak unlocks, physical devices/controllers/audio or a new performance window.


## Screen wake protection

The player requests the optional Screen Wake Lock API during play and releases it on pause, backgrounding, failure, page exit and reload teardown. Late grants after cancellation are released; unavailable or denied requests never block playback. Platform revocation is respected without a retry loop. This protects controller-only sessions from screen idle where supported; it does not establish the cause of prior timing interruptions or guarantee system sleep prevention.

Native headed Chrome 156 and Firefox 158 each passed eight lifecycle checkpoints using real browser wake-lock sentinels: ready, play, pause, resume, background, foreground remaining paused, resume and shutdown. The unit suite also covers stale/reordered grants, denial, missing APIs and revocation, with startup/resume/teardown integration checks. These checks do not qualify sustained frame or audio pacing. The latest five-minute WebGPU qualification still fails: Firefox averaged 59.917 fps with a 69.82 ms maximum presentation gap and 20,704 missing PCM frames; Chrome included an unattributed 387-second clock interruption and also failed. No new native runtime has been released on this evidence.


## Direct browser readback

The browser renderer now uses Emdawn's `wgpuBufferReadMappedRange` to copy mapped GPU output directly into its existing frame buffer. The pointer-returning API allocated a temporary Wasm buffer and copied the complete image into it before our second copy. The native renderer retains its existing pointer-based path. Synchronous display now reports a failed readback instead of returning success with stale pixels.

The actual GPU fixture passes Chrome and Firefox in normal, staged-upload and scale-2 modes, with both color-interpolation negative controls and injected synchronous/asynchronous mapped-read failures. Both failure paths recover on the following read. Six hundred successive real-game images per browser exactly match the corrected control using the same private race snapshot. No game archive, guest instructions, rendering rules or audio timing changes are involved.

A balanced native 512×448 readback benchmark confirms zero temporary cleanup callbacks with the direct API, versus one per frame with the old API. Chrome's warm median complete readback was 2.440 ms/frame for the control and 2.416 ms/frame for direct reads; this is a small local saving, not evidence that frame stalls are fixed. Firefox's bare fixture has no production readback-progress helper and is dominated by its coarse device poll, so its total latency is not a production frame-time measurement.

Eight balanced one-minute old-versus-corrected runtime runs with identical HTML and a fixed race snapshot recorded both passes and failures on both runtimes. The corrected control had one passing run in each browser and one failing run in each; the old runtime also stalled. These observations do not isolate a repeatable color-fix regression or qualify a new release. Submission batching and sustained frame/audio pacing remain under investigation. The hosted runtime is unchanged.


## Drawing setup cache coverage and rejected bounds ordering

An independent GPU fixture now draws overlapping triangles in one tile while changing framebuffer channel masks. It checks that a pixel uses the correct setup after an intervening triangle misses its bounds, and that uncovered pixels remain unchanged. Both browsers pass at native and scale-2 resolution; a valid shader mutation that suppresses the green-mask setup update fails the pixel oracle. Existing color and readback-failure checks remain intact.

A proposed shader change moved bounding-box rejection before setup loading. It preserved all 600 successive game-image hashes in each browser but increased raster GPU time: two repeated candidate captures measured 17.927 and 17.688 ms per native frame label, versus 14.130 ms in the paired control and 14.068 ms in the earlier control. Other kernels stayed close. The change was rejected and the original shader ordering restored. These are per-command timestamp diagnostics, with extra pass boundaries, not production frame-time measurements. The final planned control capture was interrupted before producing data and is excluded. No hosted assets changed.


## Complete coverage checks and additional rejected trials

The independent GPU fixture now checks every pixel of an integer-coordinate triangle at native and scale-2 resolution: included left/top edges, excluded diagonal, constant fill and untouched background. It also checks three line-color samples away from integer rounding boundaries. The same-tile setup test fits within both 8×8 and16×16 tiles. Chrome and Firefox pass all eight modes, including deliberate coverage/setup/color shader faults and mapped-read failures.

The line test initially used a boundary sample whose ideal rational red value is32; both the unchanged renderer and the color-mask prototype returned31. This is recorded as an unresolved precision question, not corrected by changing its expected value. The [GS manual](https://github.com/ninjadynamics/PS2Docs/blob/main/GS_Users_Manual.pdf) describes gradient-based DDA but does not establish the precise rounding of that sample. The non-boundary samples isolate constant-channel preservation without asserting unverified hardware precision.

Three further runtime changes were rejected: CPU-computed constant-color flags showed no convincing repeated GPU gain; 8×8 raster tiles preserved600 images in each browser but failed both Chrome timing comparisons while the16×16 controls passed; and a private40/64ms audio-reserve comparison did not establish a release-safe improvement. Both64ms Chrome windows passed, but Firefox included a53.084fps window with a124.52ms gap and158,208 missing PCM frames. The test override was removed. Native GPU ordering,16×16 tiles and the existing reserve policy remain unchanged; hosted assets are unchanged.


## Presentation load and rejected early waits

An event-triggered diagnostic on the unchanged direct-readback runtime captured
a 26.45 ms actual presentation-submission gap with three images already queued.
The last upload took 0.435 ms. The page and presenter CPU samples were mostly
idle during that interval. This event is evidence that an empty image queue is
not sufficient to explain every late presentation; it does not identify the
browser, driver or system cause of all longer stalls.

Two private host experiments waited after publishing an image, before preparing
more GS work. The first reused the existing wait function, which can also wait
with two images queued. It passed all 600 successive reference image hashes in
both browsers, but both 30-second Chrome candidate windows failed: one averaged
58.802 submissions/s with a 49.29 ms maximum interval and 27,360 missing PCM frames;
the other averaged 60.002 with a 26.00 ms maximum and no missing PCM. Both Firefox
candidate windows passed. The balanced controls also varied, so no repeatable
cross-browser improvement was established.

The second experiment entered that early wait only when the existing safe
capacity predicate confirmed a full three-image copy queue. It again matched
all 600 successive images per browser. Both Chrome candidate windows failed:
59.364/59.834 submissions/s, maximum intervals 50.11/33.67 ms, and 15,520/4,640
missing PCM frames. One Firefox candidate window passed. Its repeat failed at
startup with disc-read errors. The private server had exited with status 143
and its port refused connections when inspected; there was no measured window,
and the final control was not run. The failure and incomplete comparison are
retained rather than classified as rendering or performance results.

Neither experiment is selected. Their private startup overrides were removed,
and the host source was restored exactly. Existing capacity-selection,
reserve, FIFO, refresh-rate, priming and pause/recovery unit checks pass. The
submission-limit 8 trial also showed no reliable improvement over 32; the
existing submission limit and audio reserve remain unchanged. No hosted assets
changed as a result of these experiments.


A separate Chrome-only trial disabled the readback-progress helper without
changing native bytes. An independent 600-image check matched the reference,
and both 30-second candidate windows passed image/audio delivery. One control
passed; the other averaged 59.801 submissions/s, with a 53.52 ms maximum gap and
5,632 missing PCM frames. This single comparison does not isolate a cause amid the variable
controls above. The current polling behavior remains selected, and Firefox's
readback-progress workaround was not changed or disabled.


## Further scheduling diagnostics and Firefox pixel-fixture repair

A reverse-order, one-minute-per-case Chrome polling comparison did not confirm
an improvement from disabling readback progress. Both enabled controls passed;
one disabled window passed and the other recorded a 32.46 ms gap and 1,312 missing
PCM frames. A read-only asset verification overlapped the latter window, so it
is retained diagnostically rather than treated as isolated qualification.
The existing polling behavior remains selected.

A separate event-triggered compositor/API trace captured 33.155/36.360 ms image
submission gaps and two refresh callbacks with an empty image queue. The
producer had a 47.16 ms gap followed by slower delivery. Actual refresh-callback
spacing stayed below 25 ms in that trace. This differs from the earlier event
with three ready images and a late callback: producer starvation and late
presentation scheduling both occur. Tracing can perturb scheduling; these
observations do not establish one cause for all failures or physical scanout.

An exact SIMD texture-upload equality prototype passed 2,156,802 checks in each
browser, including every single-byte difference through 257 bytes, unaligned
ranges, tails and linear-memory boundaries. A compiled tail-skipping control
failed. All 600 game images per browser matched. Despite faster isolated buffer
comparisons, both quiet Chrome candidates exceeded 25 ms while both controls
passed; Firefox candidates also failed delivery/audio. The prototype and its
source tests were removed from main after preservation outside the source
checkout. An earlier incomplete comparison encountered substantial host memory
pressure and a control automation timeout; its failures remain retained.

Disabling Firefox upload staging also failed all four 30-second candidate/control
windows. Preparing Chrome uploads between callbacks passed actual GPU pixels,
resource/pause/device-loss checks and two short timing windows, but both timing
controls passed too. Neither setting is selected; native assets and hosting
remain unchanged.

The asset-free browser pixel fixture previously required both buffer and texture
writes in Firefox, although that browser intentionally uses texture uploads.
Its six independent pixel comparisons had already passed before that assertion
failed. The fixture now requires all six Firefox texture writes and zero buffer
writes, while retaining Chrome's checks for both upload methods and the existing
copy-count and device-loss checks. The corrected selected Firefox run passes all
six rendered-image checks, pause/resume, resize and deliberate device loss.
