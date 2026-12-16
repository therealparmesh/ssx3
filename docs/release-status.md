# Release status

## Readiness and known failures

Publication remains on hold. On two hardware threads Firefox missed
the 25 ms deadline on Snow Jam and Happiness. One Firefox Snow Jam run
also lost 5.33 ms of audio. Chromium missed one deadline on Snow Jam.
Both browsers recovered from combined compute and display device loss.
Three forced Chromium GPU process crashes preserved audio after the queue
changes below. Video still freezes during recovery. The cause of the
spontaneous reset remains unknown.
Mac-specific qualification is out of scope.

The iPhone 14 Firefox report of slow play and tab restarts with touch controls is
unverified. Physical phone testing was waived. Keyboard and virtual-controller
checks do not qualify physical controllers, Bluetooth latency, hardware audio
or display delivery, phone stability, or a complete campaign.

## Deployment and local source

The last recorded owner-private deployment is version 97, using the WebGPU game
worker and separate presentation worker. Later local audit changes remain
unpublished. Native applications are parked; WebGL is abandoned and is not a
fallback. Brotli activation remains held after failed Chromium timing checks.
No GitHub CI was run or triggered during this audit.

Recorded version 97 identities:

- Runtime source: `7711e041bb1ee63c932492bcded49c14f51f90c0`.
- Site source: `bb2245bdb4cd6d8cf1b77c32b33130fd32a687ba`.
- Wasm SHA-256: `6c5fd9023164be27744912a2760ed75cd5db1e651bcb3478a78c00df14de396f`.
- Asset-pack SHA-256: `a112508523d071a5bf34d96f90a09c7020379c138706a31d96371bb51a344038`.

The compact pack is 2,107,113,488 bytes. Opening movies and padding were removed;
all 157 retained files matched their input checksums. Game data and generated
game binaries stay private. The site retains authentication and its
non-affiliation notice; that notice does not grant rights to game assets.

## Firefox worker and raster cost on December 15

The default Firefox player now executes VU1 on the emulation thread.
It avoids copying and decoding a second stream of vector packets, a
16 MiB queue and a 16 MiB worker stack. The starting Wasm heap remains
256 MiB. Chromium and direct presentation keep their worker layout.
The rasterizer uses the bounds already stored in each primitive, rejects
fully clipped triangles earlier and avoids division for 128 tiles per row.

In two instrumented 90-second Snow Jam runs with the same rasterizer,
Linux scheduled the two emulation workers for a combined 58.98 CPU
seconds and the single worker for 49.52 seconds. These are sampled
worker totals. They exclude renderer and browser CPU time. The first
single-worker trials still recorded two late frames with a fresh profile
and one with a returning profile, all during loading.

| Rebuilt player, CPUs 0,1, 90 seconds | Submissions/s | p99 gap | Max gap | Over 25 ms | Missing stereo frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Firefox Snow Jam, fresh | 59.966 | 19.24 ms | 33.54 ms | 3 | 256 |
| Firefox Snow Jam, returning | 60.000 | 20.62 ms | 25.52 ms | 2 | 0 |
| Firefox Happiness, fresh | 60.000 | 20.84 ms | 28.44 ms | 3 | 0 |
| Chromium Snow Jam, fresh | 59.998 | 19.01 ms | 33.49 ms | 1 | 0 |

All three fresh-profile Snow Jam misses in Firefox came between 60.00
and 60.17 seconds. The sampled queue drained and the worklet missed
5.33 ms of audio. Both returning-profile misses and all three Happiness
misses had at least two images queued at the most recent refresh.
The returning and Happiness loopbacks each matched 4,320,256 stereo
frames. Chromium audio checks end at the worklet.

With Firefox still limited to CPUs 0,1 and the test driver moved to
CPUs 4,5, Snow Jam averaged 59.976 submissions/s with three gaps over
25 ms. All three occurred during loading at 2.08, 3.07 and 3.41 seconds.
The first gap included 11.22 ms inside GPU submission. The longest was
31.66 ms. Loopback matched all 4,320,256 stereo frames.

The same two cores with both hardware threads enabled (CPUs 0,1,8,9)
met the gate on Snow Jam, Metro-City and Happiness. Each 90-second run
recorded 5,400 submissions and exactly matched 4,320,256 captured
stereo frames. Firefox maximum gaps were 20.58, 20.56 and 21.18 ms
respectively.
These results do not qualify the two-thread configuration.

All 34 native tests passed. Firefox and Chromium each passed 13 GPU
checks including compute device loss, the positive and rejected device
startup cases, and 31 simulated controller checks.

The following changes were discarded after separate two-thread Firefox
Snow Jam trials. A three-request limit recorded four late frames. Batching
renderer wakes recorded five and lost 800 audio frames. Removing the
secondary wake recorded fourteen and lost 9,344 audio frames. A fourth
buffered image and an extra refresh of audio still left two misses with
the queue full. It would have added a refresh of input latency.

## Vector interpreter and Snow Jam on December 15

The fast interpreter now saves the sixteen integer registers only when
the next instruction could read delayed branch operands. It uses the
actual next program counter, including wrapped addresses and jump targets.
The scalar interpreter is unchanged. New tests cover delayed writes,
flag reads and consecutive branches on both vector units. The three Wasm
variants each passed 106,496 arithmetic checks. All 34 native tests passed.
Chromium and Firefox each passed 31 simulated controller checks.

In an isolated Wasm benchmark with four integer loops and five paired
runs, the median across the 20 timings fell from 28.47 to 23.71 ms.
That speedup applies to the loops. Frame timing still varies between runs.

| Snow Jam, CPUs 0,1, 90 seconds | Submissions/s | p99 gap | Max gap | Over 25 ms | Minimum audio reserve |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium fresh profile | 59.987 | 19.10 ms | 24.42 ms | 0 | 72.67 ms |
| Chromium returning profile | 59.998 | 19.36 ms | 22.36 ms | 0 | 69.33 ms |
| Firefox fresh profile | 59.999 | 20.08 ms | 26.40 ms | 6 | 55.33 ms |
| Firefox with OS scheduling measurements | 59.977 | 20.00 ms | 35.20 ms | 4 | 53.33 ms |

All four runs passed the audio clock checks with no underruns, clipping,
frame replacements, failed reads or Wasm heap growth. Firefox loopback
matched 8,640,512 stereo frames exactly. Chromium measurement ended at the
worklet. The first three runs correspond to the three profiles in the
previous comparison. Both Chromium runs passed while Firefox recorded six
late submissions, up from three. The two-thread requirement remains unmet.

In the Firefox repeat, three late submissions occurred between 2.0 and
3.1 seconds as assets loaded. During the longest gap a browser worker
accumulated 22.2 ms of runnable wait in the scheduling sample window.
The fourth gap overlapped CPU work in the Node test driver. These timings
show contention and cannot establish a single cause. Moving only the
test driver off CPUs 0 and 1 left two Firefox gaps up to 28.94 ms.
A separate run on CPUs 0,1,8,9 recorded one 29.20 ms gap at 2.93 seconds
during loading. Both controls matched 4,320,256 stereo frames each.

Experimental changes were discarded. Batching VIF packets coincided with
6,240 missing stereo frames. A smaller batch missed five deadlines in a
30-second trial. Submitting early with a full image queue missed seven
deadlines. Delaying the first GPU progress check to 4 ms left 10 ms of
audio in reserve. Slower prefetch growth reduced requests but the Firefox
capture shifted by 512 stereo frames. An extended recovery window after
empty refreshes passed a timing replay but recorded nine late Firefox
frames and a 5,120-frame audio shortage near 55 seconds. Chromium missed
three deadlines. Neither trace showed a submission in the added window.
The burst therefore remains a risk even with the original presenter.

## Late callbacks and asset requests on December 15

A Firefox display callback for an already submitted image arrived 14.24 ms
late. The next image was ready, but the timer ran 25.40 ms after the last
submission. A regression test replays this sequence. The presenter can now
use that callback for the next nominal tick when a spare remains and the
deadline is within 4 ms. The following callback cannot repeat the draw.
A separate mapped upload experiment still exceeded 25 ms three times and
was discarded.

The cache now adds one speculative 256 KiB chunk per consecutive read,
up to the same 16-chunk cap. The previous policy added two. The following
tests kept the same two CPU threads, 90-second Snow Jam route and 25 ms
limit. Request counts include startup and are totals through the end of
the measurement window. The previous runs are in the next section.

| Browser | Submissions/s | p99 gap | Max gap | Over 25 ms | Requests before / after |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium fresh profile | 59.957 | 19.70 ms | 36.75 ms | 4 | 353 / 294 |
| Chromium returning profile | 59.997 | 19.89 ms | 25.61 ms | 1 | 353 / 300 |
| Firefox fresh profile | 59.978 | 20.32 ms | 34.54 ms | 3 | 339 / 297 |

All three runs had zero worklet underruns, frame replacements and read
failures. Firefox loopback matched 4,320,256 stereo frames. Chromium audio
was checked at the worklet. Three of the fresh Chromium gaps occurred
between 24.87 and 24.95 seconds with at most one image queued at the last
observed refresh. The returning Chromium gap included 3.27 ms inside GPU
submission after the callback arrived at 22.30 ms. These runs show lower
transfer volume and no consistent improvement in worst-case presentation.

In separate 40-second Firefox runs with 40 ms added to each new asset
request from race launch, the previous build fetched 327 chunks and had
four gaps over 25 ms. The current build fetched 269 chunks and had three
such gaps, reaching 32.68 ms. Both had zero worklet underruns. The earlier
loopback offset shifted by 512 samples. The current capture matched all
1,920,000 stereo frames. Both runs reached Snow Jam. Trials that applied
the delay during menu navigation missed the race and were excluded.

Each browser passed 15 pixel checks and 31 simulated controller checks.
The two-thread timing requirement remains unmet.

## Graphics wakeups and late refreshes on December 15

Chromium split presentation now wakes a sleeping renderer on each 256 KiB
boundary of GIF traffic. Active consumers see each packet immediately.
Display, download and other control packets still signal immediately, as
do growth and space waits. In a 40-second Chromium baseline the renderer
entered 11,303 asynchronous waits (283/s). The new 90-second runs recorded
3,573 (40/s) and 13,466 (150/s). These samples differ in duration and browser
state. Firefox rarely waited for individual packets in the baseline, so it
keeps the existing wake policy.

After a timer draw, a shifted display callback can move the next deadline
too far out. A Firefox trace showed a callback stamped 7.32 ms after the
draw and a timer targeting 23.17 ms that ran at 27.12 ms. The presenter
keeps the existing deadline if resynchronizing would put the next refresh
beyond 23 ms. The new regression test fails on the previous presenter.
It also checks that a covered callback cannot submit twice.

| Snow Jam, CPUs 0,1, 90 seconds | Submissions/s | p99 gap | Max gap | Over 25 ms | Audio underruns |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium fresh profile | 59.979 | 19.64 ms | 27.09 ms | 1 | 0 |
| Chromium returning profile | 59.988 | 20.40 ms | 22.93 ms | 0 | 0 |
| Firefox fresh profile | 59.977 | 19.56 ms | 29.32 ms | 4 | 0 |

Firefox loopback matched 4,320,256 stereo frames. The Chromium race tests
measured audio at the worklet. A separate Firefox buffered upload experiment
had five late submissions and a 35.92 ms maximum. It was discarded.

A forced Chromium GPU process crash on Happiness interrupted video for
690.30 ms. The race resumed, the minimum audio reserve was 80 ms, and all
1,295,872 captured stereo frames matched the worklet output.

An earlier diagnostic Chromium run with DevTools task tracing had 61 late
submissions and 58,848 missing stereo frames. All late submissions clustered
between 28.75 and 36.15 seconds, just after trace collection stopped.
The browser also spent 55.69 ms unpacking an update during that run and
51.15 ms doing the same work in a blank tab. The update did not coincide
with a late frame in the traced race. The ordinary runs above kept updates
enabled and omitted DevTools task tracing. The two-thread limit remains open.

## Playback status on December 15

The split renderer now publishes status on frame releases in all browsers.
Chromium previously polled every 16 ms. The fallback checks every 50 ms and
skips duplicate samples while frames are arriving. Pause requests publish
immediately and the fallback continues checking acknowledgements. The direct
renderer retains the 16 ms interval.

| Snow Jam, CPUs 0,1, 90 seconds | Submissions/s | p99 gap | Max gap | Over 25 ms | Audio underruns |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium | 59.964 | 19.25 ms | 36.29 ms | 3 | 0 |
| Firefox | 59.989 | 20.12 ms | 28.10 ms | 3 | 0 |

The lower timer frequency did not eliminate stalls. In all six cases the
previous refresh observed three slots occupied. Each late submission took
under 0.1 ms once inside the GPU queue call. The traces do not distinguish
worker scheduling delays from earlier steps in the drawing task. Firefox
loopback matched 4,320,256 stereo frames. Chromium audio was measured at
the worklet.

## Audio continuity during graphics recovery on December 15

The split player used to block emulation after two queued images. A GPU
process restart could exhaust the 96 ms audio reserve before rendering
resumed. With active audio the producer now waits up to 32 ms at the third
image, then continues at audio speed within a 120-image limit. The renderer
processes all GS packets and skips obsolete image copies while more than
three are outstanding. It continues to service device recovery.

The queue starts at 16 MiB. On exhaustion it can add segments while the
backlog is below 112 MiB. This threshold is not a cap on total allocation.
On one forced restart the Wasm heap grew from 256 to about 369 MiB. Draining
the queue releases segments for reuse inside Wasm. The heap stays enlarged.
Two of the six ordinary races below also grew from 256 to about 307 MiB
around 50 seconds into play. The last late submissions in those two races
occurred at 44.26 seconds in the Chromium repeat and 2.55 seconds in the
first Firefox run. The samples do not identify what allocated this memory.
A longer outage or a full queue can still block audio production.

| Chromium Happiness on CPUs 0,1 | Longest video gap | Minimum audio reserve | Missing stereo frames |
| --- | ---: | ---: | ---: |
| GPU crash 1 | 704.91 ms | 58.67 ms | 0 |
| GPU crash 2 | 896.47 ms | 70.00 ms | 0 |
| GPU crash 3 with presenter changes | 683.54 ms | 82.00 ms | 0 |

Each run used a fresh session and one injected crash. In the third run
1,296,384 stereo frames captured from the browser audio stream matched
the worklet output. This checks software delivery up to the sound server.
The earlier 41,984-frame interruption below predates these changes.

The presenter now checks overdue deadlines as soon as texture preparation
completes. A freshly published frame can cover a missed deadline after the
queue drains. The regression test checks that a late callback cannot submit
the same frame twice.

| Snow Jam, 90 seconds | CPUs | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: |
| Chromium | 0,1 | 59.984 | 19.43 ms | 32.57 ms | 1 |
| Firefox | 0,1 | 59.966 | 18.68 ms | 34.74 ms | 5 |
| Chromium repeat | 0,1 | 59.970 | 18.80 ms | 46.75 ms | 1 |
| Firefox repeat | 0,1 | 59.997 | 20.12 ms | 25.48 ms | 1 |
| Chromium | 0,1,8,9 | 59.997 | 18.56 ms | 21.02 ms | 0 |
| Firefox | 0,1,8,9 | 60.000 | 19.08 ms | 21.00 ms | 0 |

All six runs had zero worklet underruns. All three Firefox loopbacks
matched exactly. The two-thread repeat in Chromium had three frames
queued when the display callback arrived 46.64 ms after the previous
submission. In Firefox the overdue draw began after 16.30 ms and spent
9.18 ms in submission. Advancing the second backup deadline left three
gaps in each browser and was discarded. The four-thread results do not
establish a reliable improvement under two-thread contention.

## Compute recovery and stalled presentation on December 15

The split player keeps a 24 MiB command and upload history in Wasm memory.
After 12 MiB it copies VRAM and the active palette at a display boundary.
The copy maps asynchronously. The previous history stays available until
the CPU copy succeeds. At normal scale each checkpoint transfers just over
4 MiB, which adds memory bandwidth and storage costs. On loss the renderer
recreates the device and pipelines, restores the checkpoint, rewinds cache
overwrites and replays subsequent submissions. A failed map can precede the
loss notification. The renderer waits up to 250 ms for it on that error path.

One replacement is allowed per session. An incomplete history after overflow,
a second loss, an unavailable replacement or a timestamp profiling session
uses the card export and reload path. Direct surface rendering does not
participate. The browser fixture compared all VRAM words and the active
palette after immediate and delayed notifications in both browsers. All
13 GPU cases passed in each.

During the first Chromium Snow Jam run, the display device was replaced but
the worker stopped receiving animation callbacks. Three slots remained
occupied until a diagnostic submission restarted delivery. After replacement
the presenter now covers missing refreshes with a timer until real callbacks
resume. The browser regression test suppresses worker refreshes after loss
and checks six more releases and the final pixels.

| Injected failure on Happiness, CPUs 0,1 | Longest gap | Missing stereo frames |
| --- | ---: | ---: |
| Chromium compute device | 51.08 ms | 0 |
| Firefox compute device | 99.94 ms | 0 |
| Chromium both devices and no worker refresh | 50.44 ms | 0 |
| Firefox both devices and no worker refresh | 83.14 ms | 0 |
| Chromium GPU process crash | 707.35 ms | 41,984 |

All five races continued without reloading. The first combined Firefox test
missed 288 stereo frames. Starting the recovery clock at the first safe
deadline removed the extra 40 ms wait. The final Firefox combined test
matched 1,248,256 captured stereo frames. These initial Chromium audio checks ended
at the worklet. The process crash interrupted playback in this build.

Firefox publishes status on frame releases, with a 50 ms fallback for
stopped presentation and pauses. The following tests used ordinary play
without injected failures. The recovery timer only runs after device loss.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Firefox Happiness | 0,1 | 90 | 60.000 | 19.92 ms | 23.22 ms | 0 |
| Firefox Happiness repeat | 0,1 | 90 | 60.000 | 19.96 ms | 24.88 ms | 0 |
| Firefox Metro-City | 0,1,8,9 | 90 | 59.998 | 18.30 ms | 21.18 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 18.83 ms | 20.79 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 17.70 ms | 19.56 ms | 0 |
| Chromium Snow Jam repeat | 0,1 | 90 | 59.991 | 20.12 ms | 34.50 ms | 1 |
| Firefox Snow Jam repeat | 0,1 | 90 | 59.989 | 20.24 ms | 26.48 ms | 2 |

These runs had no underruns or frame replacements. Earlier two-thread
Snow Jam failures are excluded from the table. Firefox missed 11 deadlines
and 5,120 audio frames with a 512-frame loopback shift. Chromium stopped
at frame 6,112 during the display callback failure described above.
On the repeats the Chromium refresh handler started 34.39 ms after the
previous submission. Both Firefox misses had three queued images. One
spent 6.04 ms in queue submission. The results do not establish a bound
on browser scheduling or GPU latency.

## Display device recovery on December 15

The presenter makes one replacement attempt per session with a five-second
timeout. It retains the shared queue and reuploads any pinned frame before
resuming. The game and audio workers stay alive. Shutdown cancels recovery.
Another loss or an unavailable adapter triggers the existing failure path.
The original cause of Chromium's device loss remains unknown.

Destroying the display device in the browser fixture exercised a new device
and a pixel comparison, followed by a second loss to check the failure path.
Separate game tests forced loss at about 1,800 displayed frames. Chromium
and Firefox continued beyond 2,000 frames and passed 31 simulated controller
checks each. During 45-second two-thread Happiness tests, the display
device was destroyed after submission 900. The next submission arrived
15.76 ms later in Chromium and 17.14 ms later in Firefox. Other gaps
exceeded 25 ms once in Chromium and three times in Firefox. Both races
continued without audio underruns or replaced frames.

Firefox now rounds its backup delay to the nearest timer tick after adding
the half-millisecond grace period. At an on-time 60 Hz refresh the timer
targets 17 ms instead of 18 ms. These runs had no induced device loss.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.990 | 19.18 ms | 24.78 ms | 0 |
| Firefox Snow Jam | 0,1 | 90 | 60.000 | 19.78 ms | 23.44 ms | 0 |
| Firefox Happiness | 0,1 | 90 | 60.000 | 20.00 ms | 28.12 ms | 1 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 18.58 ms | 20.00 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 18.81 ms | 20.09 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 18.54 ms | 21.12 ms | 0 |

At 15.41 seconds on Happiness the refresh handler started 17.50 ms after
the prior submission. Another 10.58 ms elapsed before the GPU call, which
took 0.04 ms. The trace cannot distinguish browser scheduling from command
preparation in that interval. Alternating textures and allocating the
encoder earlier both failed timing and were discarded.

All 302 clock checks passed. Firefox loopback matched 18,720,384 stereo
frames. Chromium audio coverage ends at the worklet. There were no
underruns, clipping, image replacements, read failures or heap growth.
A separate instrumented 90-second two-thread Firefox Happiness run had
a 23.26 ms maximum gap and exact audio. One texture write took 18.84 ms
between draws. The maximum time inside canvas acquisition was 3.04 ms
and the maximum submission call took 4.80 ms. This run did not reproduce
the earlier stall. All 14 layout and touch checks and 34 native tests
passed. The default local player and private deployment are unchanged.

## Recovery after two missed refreshes on December 15

Firefox now arms its deadline before scheduling texture preparation. A
timer can draw only after that upload is ready. Both browsers can cover
a second consecutive missing callback when the producer has refilled all
three slots. The second opportunity expires after 24 ms. A third timer
draw requires a new real refresh first. The replay checks a partial queue,
a full queue, an expired deadline, return to display callbacks and FIFO
order. The Wasm and audio files are unchanged from the short batch build.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 60.002 | 19.35 ms | 24.59 ms | 0 |
| Firefox Snow Jam | 0,1 | 90 | 60.000 | 18.24 ms | 23.38 ms | 0 |
| Firefox Happiness | 0,1 | 90 | 59.987 | 19.96 ms | 37.52 ms | 1 |
| Firefox Metro-City | 0,1,8,9 | 90 | 59.999 | 17.68 ms | 19.82 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 19.00 ms | 20.31 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 17.68 ms | 22.16 ms | 0 |

At 60.96 seconds on Happiness, the presenter entered GPU submission after
19.12 ms and returned 18.40 ms later. The last sampled refresh had three
images queued. All 302 clock checks passed. Firefox loopback matched
18,720,768 stereo frames. Chromium audio coverage ended at the worklet.
No underruns, clipping, replacements, read failures or heap growth occurred.

A separate experiment delayed Firefox GPU readback polling when video and
audio reserves were high. In instrumented Happiness runs it reduced empty
submissions from 11,827 to 8,592. The six-run experiment still had three
late Firefox Snow Jam frames, so the polling change was discarded.
Chromium bypasses that polling path. During this second set its two-thread
run covered two consecutive missed refreshes with submission intervals of
18.41, 16.82 and 14.77 ms. Elsewhere gaps reached 32.74 and 49.46 ms.
The latter spent 49.44 ms before entering the GPU call. These measurements
do not isolate the source of the delay or establish physical display cadence.

One Chromium controller test stopped with a lost WebGPU device before
input checks began. A diagnostic rerun and the full rerun passed. The
cause is unresolved. Each browser completed 31 simulated controller
checks. All 14 touch and layout checks and 34 native tests passed.
Neither the default local player nor the private site was updated.

## Short graphics batches on December 15

After returning from a browser task with an image buffered, the split
renderer may process one additional batch synchronously if it reaches
the next yield within 0.75 ms. A second yield still suspends, even if
the browser clock has not advanced. The existing late-task recovery
window is unchanged. The new regression fails on the previous source.
Wasm SHA-256 is `c110dd05d850135bc82ec6c04699c05ac3f5d15378390ff88beff31dec85b91f`.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.986 | 19.70 ms | 31.54 ms | 1 |
| Firefox Snow Jam | 0,1 | 90 | 59.989 | 20.60 ms | 26.18 ms | 1 |
| Firefox Happiness | 0,1 | 90 | 59.989 | 17.98 ms | 26.24 ms | 1 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 18.90 ms | 21.10 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.998 | 18.46 ms | 21.15 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 17.96 ms | 21.10 ms | 0 |

All three late submissions had three images at the last sampled refresh.
Chromium went 50 ms between display timestamps spanning a backup draw.
Firefox spent 3.74 ms submitting the late Snow Jam frame and began
submitting the late Happiness frame after 26.22 ms. These are submission
measurements. Timing varies between runs and several p99 gaps increased.

All 302 clock checks passed with no worklet underruns, clipping, replaced
images, failed reads or heap growth. Firefox loopback matched 18,720,768
stereo frames. Chromium coverage ended at the worklet. The previous build
also passed a separate Firefox Snow Jam capture during diagnosis.

In a separate instrumented 45-second Firefox comparison, the previous
worker suspended on all 10,830 yield calls. The new one suspended on
7,841 of 10,671 calls. Both audio captures matched. The previous worker
had a 24.66 ms maximum gap and the new worker had one late gap at
26.42 ms. The reduction in suspensions is measurable. A consistent
improvement in worst-case frame timing is unproven.

Both browsers passed GPU readback, startup, presentation and 31 simulated
controller checks each. All 14 layout and touch checks and 34 native tests
passed. The direct canvas copy and extra window refresh experiments were
discarded. The default local build and private site remain unchanged.

## Returning to display callbacks on December 15

After a timer draw just before a real refresh, the presenter now adjusts
its next deadline toward the new display phase. The adjustment is bounded
to leave room for the backup timer. Firefox also tracks when a draw emptied
the queue so a newly prepared frame can cover the next missing refresh.
The tests reproduce both failures with the previous worker. A delayed
upload experiment was discarded after a 58.88 ms Chromium gap.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.968 | 19.04 ms | 37.70 ms | 3 |
| Firefox Snow Jam | 0,1 | 90 | 59.989 | 19.74 ms | 30.48 ms | 1 |
| Firefox Happiness | 0,1 | 90 | 59.989 | 19.52 ms | 28.54 ms | 2 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 17.66 ms | 24.44 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 18.76 ms | 20.71 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 17.68 ms | 20.66 ms | 0 |

On Firefox Snow Jam the previous two-thread trace had 90 successive draws
where a display stamp followed the previous submission by under 8 ms and
the next submission came over 8 ms after callback delivery. The longest
such sequence in the new trace was one. These timings measure submission
to WebGPU. Run variance prevents attributing the entire change in late
frames to the worker. No two submissions were closer than 9 ms.

All 302 clock checks passed. There were no worklet underruns, clipping,
frame replacements, failed reads or heap growth. Both two-thread Firefox
loopbacks first diverged at recorded frame 625664 and ended 512 stereo
frames later relative to the worklet. Both four-thread Firefox captures
matched exactly. Separate 28-second two-thread Snow Jam captures matched
all 1,344,000 frames each with the new and previous workers. The cause
remains unresolved. Chromium audio coverage ends at the worklet.

Both browsers passed GPU startup and 31 simulated controller checks each.
All 14 layout and touch checks and all 34 native tests passed. The default
local build and private deployment still use their previous workers.

## Sparse frame delivery and controllers on December 15

When a Chromium draw empties the queue, the presenter can use one newly
uploaded image at the next backup deadline. An image already in reserve
still requires a spare. Replaying the two consecutive late refreshes from
the previous build now passes without a duplicate. The browser runs below
had more late submissions overall, all with at least two images at the
last sampled refresh. The replay does not establish a general timing gain.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.978 | 19.67 ms | 38.95 ms | 4 |
| Firefox Snow Jam | 0,1 | 90 | 59.977 | 20.04 ms | 28.62 ms | 4 |
| Firefox Happiness | 0,1 | 90 | 59.999 | 19.94 ms | 28.32 ms | 3 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 17.94 ms | 19.78 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.997 | 18.67 ms | 22.55 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 17.66 ms | 20.28 ms | 0 |

All 302 clock checks passed. Firefox loopback matched 18,720,768 stereo
frames exactly. Chromium measurement ended at the worklet. There were no
underruns, clipping, frame replacements, failed reads or Wasm heap growth.

Each browser passed 31 controller checks with synthetic snapshots. Separate
Linux virtual Bluetooth-bus tests delivered DualSense inputs to both browsers
and Xbox inputs to Firefox. Chromium exposed only an idle Steam virtual pad
during the direct Xbox test. A separate simulated Steam Xbox 360 device
delivered the full standard controls to Chromium. Each browser passed 59
virtual-device checks including disconnection while held. Physical pairing
and latency remain unverified.

## Presenter timer cancellation on December 15

The local presenter cancels each unused backup when the real refresh arrives.
It also handles the first frame after an empty refresh directly in its message
handler, keeping the six-millisecond recovery window. The regression test
checks delivery before any extra timer runs, pause cancellation and frame order.
The runtime, audio worklet and data files are unchanged.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.979 | 19.27 ms | 26.44 ms | 2 |
| Firefox Snow Jam | 0,1 | 90 | 59.989 | 19.84 ms | 24.20 ms | 0 |
| Firefox Happiness | 0,1 | 90 | 60.000 | 20.14 ms | 24.78 ms | 0 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 17.64 ms | 20.38 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 18.51 ms | 20.51 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 17.52 ms | 22.60 ms | 0 |

The two late draws occurred at 18.61 and 18.63 seconds with one image at
each sampled refresh. The first callback arrived 10.75 ms late. These are
GPU submission times and cannot establish physical display cadence.
Two alternatives allowing a deferred refresh to release the last image
were discarded. The first had seven two-thread misses. The Chromium-only
variant had two two-thread misses and one four-thread miss.

All 302 clock checks passed. Firefox loopback matched 18,720,768 stereo
frames exactly. Chromium measurement ended at the worklet. There were no
underruns, clipping, frame replacements, failed reads or Wasm heap growth.

## Audio worklet on December 15

The player now reads contiguous runs of published stereo samples. It checks
for new samples at exhaustion and retains the final pair for a fade during
starvation. In alternating Node trials, 150,000 buffered 128-frame callbacks
took about 39 ms instead of 97 ms. This measures the worklet loop alone.
4,096 comparisons matched both channels, read position and fade state.
Only the player HTML changed in the built files.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.955 | 19.50 ms | 64.97 ms | 2 |
| Firefox Snow Jam | 0,1 | 90 | 59.989 | 20.52 ms | 33.14 ms | 1 |
| Firefox Happiness | 0,1 | 90 | 60.010 | 18.34 ms | 24.54 ms | 0 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 18.42 ms | 20.86 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 18.93 ms | 21.24 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 59.991 | 17.86 ms | 30.82 ms | 1 |

Firefox loopback matched 18,719,744 stereo frames exactly. Chromium audio
coverage ends at the worklet. All 302 clock comparisons passed with no
underruns, clipping, image replacements, failed reads or Wasm heap growth.
The longest gap ended with a timer draw after no intervening display
callback. The GPU submission itself took 0.01 ms. These measurements
do not establish an improvement in worst-case video pacing.

Separate queue wake experiments were discarded after inconsistent timing
and a 512-frame Firefox output shift. A 40 ms audio latency hint left the
Firefox stream buffer unchanged, so the player retains interactive latency.

## Refresh calibration after stalls on December 15

The clock retains its calibrated 60 Hz period through a single short stall.
Previously a 50 ms gap followed by 33.33 ms could disable the spacing guard
and release two frames just 8.67 ms apart. The Chromium presenter replay
fails with the old clock and passes with the fix. Long suspensions still
reset calibration. The Wasm hash is unchanged from the page range build.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.966 | 19.53 ms | 35.20 ms | 3 |
| Firefox Snow Jam | 0,1 | 90 | 59.978 | 19.64 ms | 30.98 ms | 4 |
| Firefox Happiness | 0,1 | 90 | 59.988 | 18.88 ms | 30.28 ms | 1 |
| Firefox Metro-City | 0,1,8,9 | 90 | 59.999 | 17.70 ms | 20.34 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 18.32 ms | 19.89 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 17.72 ms | 21.30 ms | 0 |

No GPU submissions were closer than 9 ms. Seven of eight late submissions
had three images at the last sampled refresh. Two-thread misses rose from
five in the previous sample. The timing replay establishes a spacing fix
only. Larger command batches and early timer draws were tested separately
and discarded.

All 302 clock checks passed. Firefox loopback matched 18,720,768 stereo
frames. Chromium measurement ended at the worklet. No underruns, clipping,
frame replacements, failed reads or heap growth occurred.

## WebGPU page ranges on December 14

Local Wasm SHA-256 `0acf1c0653b8c3766a5fe35d6ebf6e3ebf6e021b5364efb3428fc5c8f3c19a66`.
The renderer uses shifts for page coordinates and reuses framebuffer and
depth bounds across snapshot and write tracking. The old and new bounds
matched for 2,097,152 rectangles across all 64 format codes. A Wasm
microbenchmark of 100 passes over 32,768 mixed rectangles took 22.6–23.1 ms,
down from 28–29 ms. The binary shrank by 417 bytes. Both browsers passed
all 11 GPU checks.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.964 | 19.06 ms | 46.18 ms | 2 |
| Firefox Snow Jam | 0,1 | 90 | 59.989 | 20.02 ms | 27.02 ms | 2 |
| Firefox Happiness | 0,1 | 90 | 59.987 | 19.64 ms | 32.02 ms | 1 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 18.30 ms | 21.18 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.997 | 19.11 ms | 21.19 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 18.18 ms | 19.82 ms | 0 |

The browser tests measure GPU submissions. Actual display timing can differ.
All 302 audio clock checks passed. Firefox loopback matched 18,720,768
stereo frames exactly. Chromium coverage ended at the worklet. There were
no underruns, clipping, frame replacements, failed reads or heap growth.

Four of the five late draws had three images at the last sampled refresh.
Two Firefox submissions took 8.00 and 10.16 ms inside GPUQueue.submit.
The longest Chromium gap followed a timer recovery. A second recovery
after a full refill passed a timing replay but never fired in the three
two-thread races. Those runs missed eight deadlines. The change was discarded.

## Recovery after an empty refresh on December 14

Presenter SHA-256 `8761acef398a60edf60f5de93c791dd3bda7601a7a4507b916cf96a521036676`.
The Wasm file is unchanged from the disc cache build. During Snow Jam loading
in Chromium, a frame was ready for display 19.42 ms after the previous draw
but waited until 35.53 ms. The presenter now accepts one upload within 6 ms
of the first empty 60 Hz refresh. The timing replay fails on the prior worker
and passes with recovery, including the following frame and pause handling.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.983 | 19.31 ms | 32.40 ms | 2 |
| Firefox Snow Jam | 0,1 | 90 | 59.966 | 19.24 ms | 35.50 ms | 3 |
| Firefox Happiness | 0,1 | 90 | 59.999 | 19.90 ms | 29.32 ms | 1 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 18.36 ms | 21.74 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.999 | 18.63 ms | 20.46 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 18.44 ms | 23.36 ms | 0 |

Five of six late draws had three queued images at the last observed refresh.
The two-thread miss count was unchanged. No draws were less than 9 ms apart.
All 302 clock comparisons passed. Firefox loopback matched 18,720,768 stereo
frames. Chromium coverage ended at the worklet. The heap stayed at 256 MiB
with zero underruns, clipping, replacements or read failures.

## Disc cache lookup on December 14

Local Wasm SHA-256 `de6f6907a8841b0f91315a233491f8e933586ae128ac21a652fa24d30a253c72`.
A 1 KiB table remembers recently accessed slots and checks their full chunk
numbers before reuse. Read-ahead, range sizes and the 64 MiB cache are
unchanged. In a Node/Wasm benchmark of 20,480 cached 2 KiB sector reads
with readiness checks, median warm time fell from 69.5 to 3.5 ms.
This excludes network and rendering time. Cache and dispatch tests passed
under address and undefined behavior sanitizers.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.964 | 19.45 ms | 34.72 ms | 2 |
| Firefox Snow Jam | 0,1 | 90 | 59.989 | 19.92 ms | 35.32 ms | 1 |
| Firefox Happiness | 0,1 | 90 | 59.989 | 20.30 ms | 32.00 ms | 3 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 18.80 ms | 20.90 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 60.000 | 18.73 ms | 21.21 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 60.000 | 18.70 ms | 20.90 ms | 0 |

All 302 clock comparisons passed. Firefox loopback matched 18,720,768
stereo frames. Chromium measurement ended at the worklet. No underruns,
clipping, image replacements, read failures or Wasm heap growth occurred.
All six late submissions took at most 0.02 ms inside the GPU submit call.
The last refresh sample showed two or three queued images in each case.
The cache speedup did not reduce the two-thread miss count.

## Command queue on December 14

Previous Wasm SHA-256 `0b4e11ab909d5a4ab5f2d8cd2095ac37444617556b53f88266a1c32954c769ec`.
The producer now reuses known free space until a reservation requires a
new tail observation. In five interleaved two-thread Node/Wasm trials
of two million ordered packets each, median time fell from 76.2 to 58.4
ns per packet. The full game showed no consistent timing improvement.

| Browser and course | CPUs | Seconds | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 90 | 59.984 | 20.00 ms | 36.26 ms | 2 |
| Firefox Snow Jam | 0,1 | 90 | 59.999 | 18.80 ms | 25.62 ms | 1 |
| Firefox Happiness | 0,1 | 90 | 59.999 | 20.72 ms | 25.62 ms | 3 |
| Firefox Metro-City | 0,1,8,9 | 90 | 60.000 | 18.64 ms | 20.86 ms | 0 |
| Chromium Snow Jam | 0,1,8,9 | 120 | 59.996 | 18.88 ms | 23.19 ms | 0 |
| Firefox Snow Jam | 0,1,8,9 | 120 | 59.991 | 17.74 ms | 33.42 ms | 1 |

All 302 clock comparisons passed. Firefox loopback matched 18,720,768
stereo frames exactly. Chromium coverage ends at the worklet. The heap
remained at 256 MiB with no underruns, clipping, replacements or read errors.
Five of the six two-thread misses occurred with three images queued at the
last observed refresh. The four-thread Firefox gap occurred during loading.

Separate trials rejected immediate uploads, JavaScript compute-pass
batching and earlier backup scheduling. The last shifted Firefox loopback
by 512 frames despite zero worklet shortages. Doubling the range size on
a separate server raised transferred bytes by 27–30% and still missed
deadlines in both browsers. The range limit remains 256 KiB.

## Constant-stride VIF transfers on December 14

Local Wasm SHA-256 `2a8ac3dea3ef1b861341b75a964a57e879f405b62bd14f698bf03bc26c50fb5d`.
Unmasked V4-16 and V4-5 transfers skip cycle tracking when writes are
evenly spaced. The module grew by 473 bytes. In warmed Node/Wasm tests
of 200,000 transfers of 63 vectors, V4-16 took 6.2–6.9 ms versus
12.7–13.2 ms previously. Packed colors took 20.8–21.1 ms versus
25.4–26.8 ms. Sanitizer checks matched the prior decoder across 50,000
randomized transfers. These isolated savings did not eliminate stalls.

Each Linux run measured 90 seconds of automated loading and play on
Radeon 780M graphics. CPU affinity covered the browser process tree.

| Browser and course | CPUs | Submissions/s | p99 gap | Max gap | Over 25 ms | Sync |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 59.979 | 19.43 ms | 33.57 ms | 1 | 46/46 |
| Firefox Snow Jam | 0,1 | 59.989 | 20.06 ms | 29.40 ms | 3 | 45/45 |
| Firefox Happiness | 0,1 | 60.000 | 21.00 ms | 24.16 ms | 0 | 45/45 |
| Firefox Metro-City | 0,1,8,9 | 60.000 | 17.66 ms | 19.70 ms | 0 | 45/45 |
| Chromium Snow Jam | 0,1,8,9 | 59.995 | 18.38 ms | 20.02 ms | 0 | 46/46 |
| Firefox Snow Jam | 0,1,8,9 | 60.000 | 17.88 ms | 22.82 ms | 0 | 45/45 |

Two late Firefox callbacks had three frames queued. Chromium spent only
0.01 ms in the submission after its longest gap. These traces cannot
separate OS scheduling from browser delays. All six runs maintained a
256 MiB heap with zero audio underruns, clipping, frame replacements or
read errors. Firefox loopback matched 17,280,512 stereo frames exactly.
Chromium audio coverage ends at the worklet.

## Masked VIF transfers on December 14

Local Wasm SHA-256 `2e88613be2df6337d8da2b2227d492c583c18ffc64e08b4da440c8bf0275423b`.
A Snow Jam sample showed that about half the decoded vectors used masked
V2/V3 16-bit or 32-bit formats. A second capture identified masks that
supply the last components from the ROW register. With one write per cycle
and no arithmetic, these use a specialized loop. The Wasm module grew by
986 bytes.

An isolated Node/Wasm benchmark of 200,000 transfers of 63 vectors per
format took 7.7–11.8 ms per warmed run, down from 97–122 ms. This measures
only unpacking. In a separate sanitizer check, the old and new decoders
matched for 50,000 randomized transfers. The native test checks packet input,
memory wrapping, sign extension, changing masks and arithmetic fallback.

| Browser and course | CPUs | Submissions/s | p99 gap | Max gap | Over 25 ms | Sync |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Snow Jam | 0,1 | 59.984 | 19.47 ms | 31.30 ms | 1 | 46/46 |
| Firefox Snow Jam | 0,1 | 59.988 | 20.18 ms | 25.08 ms | 1 | 45/45 |
| Firefox Happiness | 0,1 | 59.989 | 21.00 ms | 30.66 ms | 1 | 45/45 |
| Firefox Metro-City | 0,1,8,9 | 60.000 | 18.32 ms | 20.38 ms | 0 | 45/45 |

All four 90-second runs kept a 256 MiB heap with no underruns, clipping,
image replacements or read errors. Firefox loopback matched 12,960,768
stereo frames exactly. Chromium audio measurement ends at the worklet.
There were three two-thread misses across the three runs, compared with
eight in the prior sample. Browser scheduling varies between runs. These
results do not establish a consistent worst-case improvement. Alternative
timer implementations using atomic waits were discarded after both
browsers still missed deadlines.

## Firefox GPU submissions on December 14

Firefox split presentation submits pending work at a 64-command threshold
and waits 3 ms before the first readback progress check. Subsequent checks
remain 4 ms apart. Other paths keep their previous settings. The Wasm and
presenter files are unchanged from the sessions below.

In instrumented 90-second Snow Jam runs on CPUs 0,1, the game worker made
29,127 nonempty and 12,244 empty submissions, down from 54,271 and 12,946.
The routes used automated input and varied slightly in frames and workload.
Changing only the delay or only the batch size still missed three deadlines
each. The combined probe missed one at 25.24 ms. These counts exclude the
separate display worker.

The following 90-second Linux runs used the normal timing harness without
the extra game-worker submission counters.

| Browser and course | CPUs | Submissions/s | p99 gap | Max gap | Over 25 ms | Sync |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Firefox Snow Jam | 0,1 | 60.000 | 20.14 ms | 26.78 ms | 2 | 45/45 |
| Firefox Happiness | 0,1 | 60.000 | 21.56 ms | 26.58 ms | 3 | 45/45 |
| Firefox Metro-City | 0,1,8,9 | 60.000 | 18.58 ms | 20.56 ms | 0 | 45/45 |
| Chromium Snow Jam | 0,1 | 59.957 | 19.44 ms | 43.34 ms | 3 | 46/46 |

All Firefox misses occurred within the first 13 seconds. All four runs
recorded zero underruns, clipping, replacements or disc errors. Firefox
loopback matched 12,960,768 stereo frames exactly. Chromium audio coverage
ends at the worklet. Chromium missed three deadlines despite passing an
earlier run with the same graphics settings. A separate Chromium trial at
64 commands still had a 40.14 ms gap, so the change remains Firefox-only.

## Presentation deadlines on December 14

Presenter SHA-256 `ca2e9164c816eeebb5eb6a5efeb5e916b217d1de68dffa29a8b0cae6b5cd3c9b`.
The Wasm build and 90-second Linux race protocol match the next section.
The buffered upload path arms its backup before preparing the texture and
allows 2 ms for a refresh callback. Firefox retains its prepared texture path
and 0.5 ms allowance. Both suppress closely spaced callbacks at 60 Hz.

| Browser and course | CPUs | Submissions/s | p99 gap | Max gap | Over 25 ms | Sync |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Firefox Snow Jam | 0,1 | 59.978 | 18.90 ms | 31.00 ms | 4 | 45/45 |
| Chromium Snow Jam | 0,1 | 59.997 | 19.32 ms | 22.95 ms | 0 | 46/46 |
| Chromium Happiness | 0,1,8,9 | 59.998 | 17.88 ms | 20.46 ms | 0 | 46/46 |
| Firefox Metro-City | 0,1,8,9 | 59.999 | 18.74 ms | 21.52 ms | 0 | 45/45 |

No submissions were less than 9 ms apart. All four runs had zero audio
underruns, clipping, replacements or read failures. Firefox loopback matched
8,640,512 stereo frames exactly. Chromium measurements end at the worklet.
The two-thread Firefox run had more late frames than the previous sample
despite its lower p99. All four occurred in the first 17 seconds with three
images queued. The longest included 13.6 ms inside the submit call.

The separate upload message channel, frame-driven status polling and Firefox
buffer uploads were discarded. The status experiment missed four Chromium
deadlines and shifted Firefox loopback by 512 frames.

## Queue, playback and disc transfers on December 14

Local Wasm SHA-256 `fcfd8729dfeac7db777d9796dda03b02f2f21a4f01e1d0422203551c14c7ce6e`.
Each run includes 90 seconds of loading and automated play on Linux with
Radeon 780M graphics. CPU affinity limits apply to the browser process tree.

| Browser and course | CPUs | Submissions/s | p99 gap | Max gap | Over 25 ms | Sync |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Firefox Snow Jam | 0,1 | 60.000 | 20.06 ms | 27.36 ms | 1 | 45/45 |
| Chromium Snow Jam | 0,1 | 59.983 | 19.32 ms | 41.87 ms | 1 | 46/46 |
| Chromium Happiness | 0,1,8,9 | 59.999 | 17.94 ms | 20.04 ms | 0 | 46/46 |
| Firefox Metro-City | 0,1,8,9 | 60.000 | 18.40 ms | 23.22 ms | 0 | 45/45 |

All four runs kept a 256 MiB heap and recorded zero missing or clipped PCM
frames, image replacements, read failures or application errors. Firefox
PipeWire loopback matched 8,640,512 stereo frames exactly. Chromium audio
coverage ends at the worklet. Each two-thread run missed one deadline with
three images queued. Firefox spent 10.28 ms inside the submit call. Chromium
entered submission late and returned in 0.01 ms. Neither observation identifies
how much wall time the OS spent running other threads.

The first publication for a waiting graphics thread now triggers its wake.
In separate 44-second Chromium Snow Jam samples, instrumented proxy callback
counts fell from 2,774,217 to 19,657. The audio worklet wakes the producer
when playback reaches its reserve instead of polling every millisecond.
Range fetches skip staging for up to 16 fragments. The renderer no longer
scans 256 cache slots every iteration. Contiguous disc transfers write
directly into guest RAM, preserving the fallback for boundary and device
writes. These changes reduce measured work without guaranteeing frame timing.

## Retained optimizations and constraints

- Upload caching uses 4 MiB each on CPU/GPU instead of 16 MiB each. Exact payload
  comparisons, initialized guard words, eviction rules and uncached fallback
  remain. Allocation reductions are not claims about process/GPU resident memory.
- Browser command rings start at 16 MiB each and can grow to their previous
  32 MiB maximum. Held pointers, wrap padding and wake publication must remain
  correct. Small race captures are not whole-game capacity limits.
- The disc cache remains 64 MiB. Bounded desktop runs hold a 256 MiB Wasm heap;
  that observation does not bound memory on every device or throughout the game.
- ELF segments load directly into guest RAM. Checked binary file I/O, released
  preload references, explicit GPU-buffer destruction and omitted production
  diagnostics remove temporary storage or code while retaining developer tools.
- Swizzle upload tables are built in one allocation with identical pixel-address
  words. This startup cleanup does not establish a sustained FPS gain.
- Production Web builds omit machine-snapshot loading/saving. Native and
  developer builds retain it; career memory-card saves remain. The verified cut
  is 316,275 raw Wasm bytes and 38,516 gzip bytes, without an established FPS gain.
- Production Web builds also omit the remaining PATH3, DMA-interrupt,
  memory-card and IPU trace switches. Native/developer object code is identical;
  the verified cut is 1,231 raw Wasm bytes and 272 gzip bytes. This is code cleanup,
  not an established playback or M1 improvement.
- Production Web builds omit IPU statistics counters and their printer; native
  and developer objects remain identical. This removes 2,159 raw Wasm bytes
  and 269 gzip bytes without an established playback improvement.
- Upper-instruction decode caches omit an unused lower-word key, freeing 16 KiB
  within the existing Wasm memory reservation. Lower words still execute afresh;
  full-code compiled-program validation remains. No FPS gain is established.
- Normalized SIMD VU arithmetic, guarded register-only VU0 compilation and
  synchronous Asyncify exemptions are retained. GPU submission/readback and
  renderer waits still suspend. Exempt preparation paths must reject attempted
  suspension before unwind, including through allocator/proxy callbacks.
- Preserve all 215 compiled VU1 registrations. The apparent direct-object-link
  size saving actually selected an empty weak registration table and lost them.
  Symbol names are valid only for their verified emitted Wasm bytes.
- Preserve PS2 floating-point, alias routing, VU code-cache invalidation, save
  layouts and cache-collision behavior. Smaller code alone cannot justify losing
  acceleration or changing these rules.

## Tile construction on December 14

Local Wasm SHA-256 `0addbca03ec21f12bc28e8b1a979a20a3a99e275288037280874ebc45ef77bfd`.
Tile spans carry the first tile and primitive index. A linear pass counts
references, then the prefix sum resets counters. Packed fixed-point edge
comparisons preserve the top-left rule in both winding directions.
The old and new tile lists matched byte for byte at scales 1–3 through
65,536 primitives per batch. Across two sets of five synthetic Wasm runs
with 1,024 primitives, median tile construction time fell 17–28%.
This measures tile construction in isolation.

In 90 seconds on Snow Jam with CPU affinity 0,1, Chromium averaged 59.986
submissions/s with two gaps above 25 ms (maximum 34.84 ms). Firefox averaged
60.000 with five such gaps (maximum 28.20 ms). Both passed every sync check
with no worklet shortages or clipping. Firefox loopback matched 4,320,256
stereo frames. The two-thread timing gate still fails.

With CPU affinity 0,1,8,9, Chromium Happiness reached 59.997 submissions/s
with a 19.75 ms maximum gap. Firefox Metro-City reached 60.000 with a 20.64 ms
maximum gap and exact loopback. Both passed the 90-second checks. An earlier
Happiness process received SIGTERM before measurement and was restarted.
All 11 GPU modes per browser passed with exact coverage for both windings.

Writing directly to the canvas texture was rejected. Chromium had four late
writes and Firefox showed a black canvas and lost 512 audio frames. Texture
write counts alone cannot qualify a presentation path.

## WebGPU presentation on December 14

Local Wasm SHA-256 `95a4fd21d70fb23de6c824e9f0a3a60a0d065b799ca14c9f851f5b8f16122dde`.
The split presenter now wakes on the first pending image and on storage changes.
A queued or pinned image already guarantees another scan. The 90-second runs
below counted messages about new frames, excluding releases and control events.

| Browser and course | CPUs | Messages | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Chromium Happiness | 0,1,8,9 | 0 | 59.997 | 17.88 ms | 22.20 ms | 0 |
| Firefox Metro-City | 0,1,8,9 | 0 | 60.000 | 17.72 ms | 24.04 ms | 0 |
| Chromium Snow Jam | 0,1 | 8 | 59.976 | 19.55 ms | 36.16 ms | 2 |
| Firefox Snow Jam | 0,1 | 8 | 59.978 | 20.42 ms | 51.02 ms | 3 |

All 182 sync checks passed with a fixed 256 MiB heap, zero replacements,
no missing or clipped PCM and no disc failures. Firefox loopback matched
8,640,000 stereo frames exactly. Chromium measurements stop at the worklet.
The renderer still mapped 5,399–5,402 full images per run, about 55 MB/s.
Fewer messages did not consistently improve the worst frame gap.

The optional direct path caches four display bindings and render bundles.
In 30-second Snow Jam checks on four hardware threads, neither browser made
display uniform writes or GPU read mappings during measurement. Chromium still
missed one deadline (37.22 ms), Firefox three (30.38 ms maximum). A VideoFrame
transfer prototype stalled in Firefox and reached 55.03 ms in Chromium.
A separate scheduling experiment avoided display readbacks but missed deadlines
and showed a 512-frame Firefox output shift. Its scheduling and audio changes
were discarded. The default remains the split presenter.

## WebGPU and command queues at 72b045a

Local Wasm SHA-256 `4ec060a8d7fb56bfd1368958a2db23a6794e92a67955a0c775c50e5ac770b69a`.
Each 90-second run included loading and automated gameplay, using the Linux
browser settings below. These timings measure WebGPU submissions.

| Browser and course | CPUs | Submissions/s | p99 gap | Max gap | Over 25 ms |
| --- | --- | ---: | ---: | ---: | ---: |
| Chromium Happiness | 0,1,8,9 | 59.998 | 17.81 ms | 20.49 ms | 0 |
| Firefox Metro-City | 0,1,8,9 | 59.999 | 18.56 ms | 22.90 ms | 0 |
| Chromium Snow Jam | 0,1 | 59.986 | 20.06 ms | 32.24 ms | 3 |
| Firefox Snow Jam | 0,1 | 59.966 | 20.00 ms | 33.32 ms | 3 |

All 182 source-clock checks passed. Firefox loopback matched all 8,640,000
stereo frames. Chromium audio measurement ended at the worklet. No worklet
shortages, clipping, replacements, failed reads or heap growth occurred.

The single consumer reuses its acquired command boundary until drained.
Median WebAssembly queue time fell from 125.0 to 85.4 ns per packet across
six runs per variant with two million mixed-size packets each. Four 45-second
Chromium runs used 4.4% less mean browser CPU time with the queue change, but
courses diverged and late frames increased from three to eight in aggregate.
The microbenchmark does not establish an end-to-end frame pacing gain.

Fixed-point triangle bounds matched the prior calculation across 393,213
offset and scale combinations. New 3× coverage checks exposed a diagonal
rounding error. Both browsers passed all 11 fixture modes after evaluating
3× edges on the scaled grid. Direct GPU presentation still missed deadlines,
and transferring ImageBitmaps lost Firefox's canvas configuration. The
separate pixel presenter remains in use.

## Firefox startup and low-CPU checks at 55e619f

In this build Firefox started both Wasm helper workers from the window. Private message
ports connect them directly to the runtime. A startup probe previously hung
once in 24 launches near nested worker creation. Serial startup still hung
twice in 32 launches. With the window owning the helpers, 36 of 36 instrumented
launches reached Play in 766–960 ms and 10 of 10 uninstrumented launches in
879–1,021 ms. Ten more fresh launches passed on the byte-verified local server.
Both browsers passed the GPU rejection and card recovery tests
and 28 controller checks each. Chromium passed 14 layout and touch checks.
All 32 native checks passed.

The following 90-second windows used the unchanged presenter and the same
Linux host and browser settings as the priority scheduling tests below.

| Browser and course | CPU affinity | Submissions/s | Max gap | Over 25 ms | Sync passed |
| --- | --- | ---: | ---: | ---: | ---: |
| Firefox Snow Jam | 0,1 | 59.955 | 35.80 ms | 5 | 45/45 |
| Firefox Metro-City | 0,1,8,9 | 60.000 | 20.50 ms | 0 | 45/45 |
| Chromium Happiness | 0,1,8,9 | 59.997 | 20.22 ms | 0 | 46/46 |
| Chromium Snow Jam | 0,1 | 59.975 | 41.71 ms | 2 | 46/46 |
| Chromium Snow Jam, fresh profile | 0,1 | 59.998 | 41.24 ms | 1 | 46/46 |
| Chromium Snow Jam, returning profile | 0,1 | 59.998 | 23.48 ms | 0 | 46/46 |

All six runs had zero worklet shortages, clipping, replacements or failed
reads. Both Firefox captures matched all 4,320,256 stereo frames each.
Chromium output after the worklet was unmeasured. The last refresh before the fresh-profile
stall saw three queued frames. GPU submission took 16.94 ms. A separate
scheduler trace showed a Chromium browser thread using 40 ms of CPU in a
42 ms interval. That trace cannot establish the cause of other runs' gaps.

Moving uploads to microtasks still left a 28.32 ms gap on Happiness. Submitting
3.5 ms before predicted refresh improved some windows but left a 57.32 ms
Chromium gap on two threads. In Firefox the early submission experiment had
two gaps over 25 ms and the captured stream shifted by 512 samples. Neither
experiment was adopted. Two-thread qualification remains open.

## Single Event coverage at 0e0dea3

Across all three peaks, 19 events beyond Snow Jam each passed at least one
three-core run. The 21 timed windows included loading and automated play
for 90 seconds in Race mode or 45 seconds in Freestyle. Most covered only
part of the course. Peaks 2 and 3 used temporary profiles with progress
flags set in guest memory. Career unlocks remain untested.

| Peak | Firefox 162 | Chromium 158 |
| --- | --- | --- |
| 1 | Metro-City, Happiness, Crow’s Nest, Happiness Jam | Metro-City, Happiness (video failure), R&B, The Junction |
| 2 | Intimidator, Ruthless, Launch Time, Ruthless Jam | Ruthless Ridge, Style Mile, Schizophrenia |
| 3 | Gravitude, Kick Doubt, Perpendiculous | The Throne, Much-2-Much, Throne Jam |

20 of 21 runs passed. Happiness in Chromium recorded a 26.65 ms submission
gap at 26.54 seconds. All 685 sync checks passed. No worklet underruns,
clipping, replacements or read failures occurred. Firefox loopback matched
all 34,561,536 stereo frames. One instrumented Firefox launch timed out
before Play. Ten subsequent fresh launches without probes reached Play
in 0.866–1.040 seconds. The startup timeout remains unexplained.

## Local race tests with priority scheduling

Workers with scheduler.postTask prepare uploads between refreshes and post one
high-priority task to cover a late 60 Hz refresh. Firefox retains a timer
fallback. A fresh display callback must arrive before another backup can run.
The tests below used Linux, a Radeon 780M, the Wasm build identified below
and CPU affinity applied to the browser and all its workers. The 90-second
windows include loading, the race opening, steering, jumps and boost.

| Browser | CPU affinity | Submissions/s | Max gap | Over 25 ms | Missing PCM | Sync passed |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Firefox 162 | 0,1,2 | 60.00 | 20.90 ms | 0 | 0 | 45/45 |
| Firefox 162 | 0,1,8,9 | 60.00 | 22.02 ms | 0 | 0 | 45/45 |
| Chromium 158 | 0,1,2 | 60.00 | 22.12 ms | 0 | 0 | 46/46 |
| Chromium 158 | 0,1,8,9 | 59.99 | 20.83 ms | 0 | 0 | 46/46 |

CPUs 0 and 8 share a physical core, as do 1 and 9. In each Firefox run
above, all 4,320,256 stereo frames matched the isolated PipeWire stream.
Chromium audio checks used the worklet and source clock only. All four
runs retained a 256 MiB heap, with no replacements, clipping or failed reads.
Each browser passed 14 presenter checks and 28 controller checks. Chromium
also passed 14 layout and touch checks.

Under two-thread affinity (0,1), Firefox passed a race-only window at 60.00
submissions/s and a 24.86 ms maximum. Starting earlier exposed six gaps over
25 ms, a 33.38 ms maximum and one failed sync sample. PipeWire alignment
shifted by 512 samples despite zero worklet shortages. Chromium with priority
scheduling measured 59.98 submissions/s, two gaps over 25 ms (max 30.78 ms)
and 46/46 sync checks during racing, compared with a 67.71 ms maximum before
priority scheduling. These are individual runs and include browser scheduling
variance.

## Cinematic and vertex changes

Performance mode takes the game's own skip branch when the game queries
NISSkip. Original mode preserves manual control. The hook validates the query
and branch in both translations. It does not inject pad events. The renderer
decodes complete PACKED STQ, RGBA, XYZF2 runs directly, retaining scalar
handling for incomplete triples and developer traces.

In a Wasm microbenchmark, 40,000 batches of 64 vertices took a median 20.71 ms
versus 38.85 ms with scalar dispatch (two runs of seven samples per variant,
reversed order). Draw counts and checksums matched. These times cover only
packet decoding and vertex assembly with a stub draw sink.

The same six-confirm Snow Jam route below was repeated with Wasm SHA-256
`fa48c9bab85d615804d9b7eaa6a5b8910e522a4dcf5c274356610b23c15c3e98`.
Before priority scheduling, two-core Firefox submitted 59.986 frames/s for 90 seconds. All 45 source-clock
checks passed. All 4,319,744 stereo frames matched the isolated PipeWire
capture at a single offset. Four submissions exceeded 25 ms (max 30.92 ms,
p99 20.16 ms). A separate 18-second test starting during loading measured
59.78 submissions/s, six gaps over 25 ms and zero audio loss. Neither passes
the video deadline. The earlier VIF batching experiment lost 6,976 audio
frames in 12 seconds and was discarded.

## Local WebGPU playback at f8b9b4f

The worker streams Wasm without a compiled-code cache URL on Chromium. The split
presenter targets 96 ms of audio, adding up to 32 ms of latency. Native resolution
on a 960 × 599 CSS canvas at DPR 2 now draws 960 × 599 instead of 1920 × 1198.
Explicit 2× and 3× resolution settings retain their output sizing. Firefox can
submit one prepared frame when a 60 Hz refresh arrives late. The next real
refresh must arrive before another timer can submit.

This earlier Firefox build created its two game threads after the runtime script import
returned. The rebuilt player reached Play in 0.77–1.10 s on 12/12 fresh local
Firefox launches. An earlier build timed out on two of ten launches. The
local server now reuses HTTP connections across asset ranges.

The presenter now reads shared Wasm vectors directly. At 512 × 448 this
removes a 917,504-byte copy per submission (55 MB/s at 60 Hz). In instrumented
two-core runs, mean time inside the handoff fell from 56 to 4 µs in Chromium
and 155 to 77 µs in Firefox. These measurements cover the handoff only.

The 90-second Snow Jam runs below include steering, jump and boost. The menu
script used one fewer confirm press than the earlier audit, exposing a busier
race opening. All runs used a Linux Radeon 780M with CPU affinity limits,
held a 256 MiB Wasm heap and reported no clipped PCM, replacements or read
failures. Wasm SHA-256 was `1f92a302f00d17d373748b5fffb9b7258b80bd65b0fe758860aaa702fce5fc9a`.

| Browser | Cores | Submissions/s | Max gap | Over 25 ms | Missing PCM frames | Sync passed |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Firefox 162 | 2 | 59.82 | 38.66 ms | 16 | 12,416 | 2/45 |
| Firefox 162 | 3 | 60.00 | 21.44 ms | 0 | 0 | 45/45 |
| Chromium 158 | 3 | 60.01 | 24.65 ms | 0 | 0 | 46/46 |

The three-core Firefox PipeWire capture matched all 4,319,744 stereo frames
from the worklet after aligning the stream offset. Two-core Firefox exhausted
its audio queue in the first three seconds. The two-core loopback offset also
shifted by 512 samples, so a fixed-offset audio comparison failed.
During that opening, the browser used nearly all available CPU time. Serializing VU execution and increasing
the GPU batch limit to 256 each failed to prevent audio shortages.

Two-core Chromium also missed the gap limit on the progressive-frame prototype
(56.30 ms, three images ready). Earlier scheduler traces recorded the presenter
waiting 30.1 ms for CPU during a 46.04 ms gap. A timer fallback still reached
46.63 ms and was discarded.

After these measurements, the worker was changed to neutralize both pads
after the guest stops and before announcing a pause. Two Chromium runs passed
all 14 touch and layout checks. Both browsers passed 28 controller checks
including immediate neutral input while hidden and held input on resume.

## Validation and interpretation

Use [building](building.md) and [validation](validation.md) for reproducible local
commands. Current native coverage has 34 checks. The current renderer checks exercise
11 fixture modes per browser, including negative shader/decode and failed-readback
cases. The 600-image native comparisons apply to earlier builds. Controller checks cover 31
keyboard/virtual-controller checkpoints per browser; they are separate from
physical-device qualification.

The tested Linux browsers explicitly enable WebGPU: Firefox 162 uses
`dom.webgpu.enabled=true`; Chromium 158 uses
`--enable-unsafe-webgpu --enable-features=Vulkan`. Those results do not establish
stock-browser compatibility on other platforms.

Release timing gates remain at least 59 successful GPU submissions/s, no interval
above 25 ms, zero counted missing/clipped PCM, source-clock agreement, stable heap,
correct slot ownership, and no application/disc failures. These counters do not
measure physical scanout or audible output. Keep profiling off and competing
build/compression/GPU jobs stopped during timing; retain failed windows and
predeclare comparisons instead of repeating unchanged candidates to seek a pass.

Private publication additionally requires authentication on every asset,
COOP/COEP, MIME/range checks, raw/compressed hashes and exact packaged HTML.
Inherited passing results do not qualify a changed renderer or game-data pack.

## Experiments not adopted

Bounds-first shader setup loading, extra format pipelines, direct presentation,
SIMD audio, VU history/writeback changes, ThinLTO, growable-buffer shims, smaller
disc caches and several early-presentation/wake changes did not establish a
sufficient benefit or failed qualification. Disabling upload caching increased
traffic. Recent rejected or held candidates also include typed primitive records, in-place
parameter construction and an earlier attempt to remove the duplicate
primitive bounds. The December 15 raster change revisits that removal.

Earlier experiment narratives and deployment measurements remain in Git history;
private captures are retained outside the source checkout. They are historical
evidence, not a substitute for qualifying the exact current build. The performance
audit remains open.
