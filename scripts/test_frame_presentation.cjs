// Exercise both real EM_JS presenters and their shared clock. Simulated display
// refreshes must deliver ordered images, even when audio catch-up produces pairs.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const os = require('node:os'),
  { execFileSync } = require('node:child_process');
const root = path.join(__dirname, '..');
const clockTemp = fs.mkdtempSync(path.join(os.tmpdir(), 'ssx3-frame-clock-'));
process.on('exit', () => fs.rmSync(clockTemp, { recursive: true, force: true }));
execFileSync('python3', [
  path.join(root, 'scripts/export_frame_clock.py'),
  path.join(root, 'web/frame-presentation.js'),
  clockTemp + '/clock.js',
]);
const exportedClock = fs.readFileSync(clockTemp + '/clock.js', 'utf8');

// A short callback pair on startup or resume must not lock the clock to
// a fraction of the display period and disable 60 Hz deadline protection.
for (const hz of [60, 90, 120, 144, 240]) {
  const clock = vm.runInNewContext(exportedClock + '\nps2webFrameClock()');
  const tick = (now) => {
    if (clock.due(now)) clock.presented(now);
  };
  for (let gap = 1; gap <= 33; ++gap) {
    const start = gap * 2000;
    tick(start);
    tick(start + gap);
    for (let i = 1; i <= 40; ++i) {
      tick(start + gap + Math.round((i * 1000) / hz));
      if (i >= 32)
        assert(Math.abs(clock.refreshInterval() - 1000 / hz) < 0.3, `Recalibrate ${hz} Hz after ${gap} ms`);
    }
  }
}

// Measured gaps after 60 Hz callbacks stalled in Chromium and Firefox.
// A single noisy sample after the stall must not disable the 60 Hz guard.
for (const gaps of [
  [50, 33.33, 16.665],
  [34.14, 16.1, 17.22],
]) {
  const clock = vm.runInNewContext(exportedClock + '\nps2webFrameClock()');
  let now = 0;
  const tick = (gap) => {
    now += gap;
    if (clock.due(now)) clock.presented(now);
  };
  for (let i = 0; i < 32; ++i) tick(1000 / 60);
  for (const gap of gaps) {
    tick(gap);
    assert(
      Math.abs(clock.refreshInterval() - 1000 / 60) < 0.3,
      'Keep the calibrated period through a brief callback stall'
    );
  }
  tick(1000);
  tick(1000 / 120);
  assert(
    Math.abs(clock.refreshInterval() - 1000 / 120) < 0.01,
    'A long suspension must allow immediate recalibration'
  );
}

function makePresenter(kind) {
  const gpu = kind !== 'copy';
  const source = fs.readFileSync(
    path.join(root, gpu ? 'runtime/src/gs/gpu/gpu.cpp' : 'host/web.cpp'),
    'utf8'
  );
  const marker = gpu ? 'EM_JS(void, ps2_webgpu_queue_frame,' : 'EM_JS(void, ps2web_blit,';
  const declaration = source.indexOf(marker);
  assert(declaration >= 0);
  const start = source.indexOf(', {', declaration) + 3;
  assert(start > declaration);
  const body = source.slice(start, source.indexOf('\n});', start));
  const presented = [],
    callbacks = [],
    canvases = [];
  let now = -1,
    wallNow = -1,
    notified = 0,
    uniforms = 0,
    writes = 0,
    bundles = 0,
    texCreated = 0,
    texDestroyed = 0,
    texCopies = 0,
    params;
  const record = (value, width, height) => presented.push({ value, width, height, time: now });
  class ImageData {
    constructor(width, height) {
      this.width = width;
      this.height = height;
      this.data = new Uint8ClampedArray(width * height * 4);
    }
  }
  class OffscreenCanvas {
    constructor(width, height) {
      this.width = width;
      this.height = height;
      this.pixel = 0;
      this.context = {
        putImageData: (image) => {
          this.pixel = image.data[0];
        },
        drawImage: (source) => {
          this.pixel = source.pixel;
        },
      };
      canvases.push(this);
    }
    getContext() {
      return this.context;
    }
  }
  const copy = {
    fillRect() {},
    drawImage(source) {
      record(source.pixel, source.width, source.height);
    },
  };
  const timers = new Map();
  let timerId = 0,
    texture;
  const surface = { getCurrentTexture: () => (texture ||= { format: 'bgra8unorm', createView: () => ({}) }) };
  const pass = {
    setViewport() {},
    end() {},
    executeBundles(list) {
      assert.equal(list.length, 1);
      params = list[0].data;
    },
  };
  const device = {
    createBuffer: () => (++uniforms, {}),
    createTexture: (desc) => {
      ++texCreated;
      return {
        desc,
        createView: () => ({}),
        destroy: () => ++texDestroyed,
      };
    },
    createBindGroup: ({ entries }) => {
      const uniform = entries.find((e) => e.binding === 1);
      return uniform.resource.buffer;
    },
    createRenderBundleEncoder({ colorFormats }) {
      assert.equal(colorFormats[0], 'bgra8unorm');
      let group;
      return {
        setPipeline() {},
        setBindGroup(index, value) {
          group = value;
        },
        draw(count) {
          assert.equal(count, 3);
        },
        finish() {
          ++bundles;
          return group;
        },
      };
    },
    createCommandEncoder: () => ({
      copyBufferToTexture: () => ++texCopies,
      beginRenderPass: () => pass,
      finish: () => ({}),
    }),
  };
  const queue = {
    writeBuffer(buffer, offset, data) {
      ++writes;
      buffer.data = [...data];
    },
    submit() {
      record(params[2], params[0], params[1]);
    },
  };
  const objects = [
    device,
    queue,
    { getBindGroupLayout: () => ({}) },
    {},
    { getBindGroupLayout: () => ({}) },
    {},
  ];
  const Module = {
    bufferedSurface: gpu,
    canvas: { width: 8, height: 6, getContext: (name) => (name === 'webgpu' ? surface : copy) },
    paused: false,
    failed: false,
    onPresent: () => ++notified,
  };
  const heap = new Uint8Array(64),
    library = {};
  const context = vm.createContext({
    Module,
    performance: { now: () => wallNow },
    setTimeout(callback, delay) {
      timers.set(++timerId, { callback, time: wallNow + delay });
      return timerId;
    },
    clearTimeout(id) {
      timers.delete(id);
    },
    HEAPU8: heap,
    ImageData,
    OffscreenCanvas,
    WebGPU: { getJsObject: (pointer) => objects[pointer] },
    GPUBufferUsage: { UNIFORM: 1, COPY_DST: 2 },
    GPUTextureUsage: { COPY_DST: 8, TEXTURE_BINDING: 4 },
    addToLibrary: (entries) => Object.assign(library, entries),
    requestAnimationFrame: (callback) => callbacks.push(callback),
  });
  vm.runInContext(fs.readFileSync(path.join(root, 'web/frame-presentation.js'), 'utf8'), context);
  context.ps2webFrameClock = library.$ps2webFrameClock;
  context.ps2webSurfacePresenter = library.$ps2webSurfacePresenter;
  if (kind === 'worker-clock') vm.runInContext(exportedClock, context);
  context.ps2webSubmitCommand = library.$ps2webSubmitCommand;
  const args = gpu
    ? 'device_ptr,queue_ptr,pipeline_ptr,tex_pipeline_ptr,sampler_ptr,pixels_ptr,width,height,current,previous,blend,wide'
    : 'rgba,width,height,wide';
  const send = vm.runInContext('(function(' + args + '){' + body + '})', context);
  const host = fs.readFileSync(path.join(root, 'host/web.cpp'), 'utf8');
  const doneStart = host.indexOf('EM_JS(int, ps2web_frame_done,');
  assert(doneStart >= 0);
  const doneBody = host.slice(host.indexOf(', {', doneStart) + 3, host.indexOf('\n});', doneStart));
  const done = vm.runInContext('(function(displayed,budget_ms=6){' + doneBody + '})', context);
  const ready = () => (gpu ? Module.surfaceFrames : Module.blitFrames);
  const free = () => (gpu ? Module.surfaceFree : Module.blitFree);
  return {
    Module,
    presented,
    done,
    callbackCount: () => callbacks.length,
    produce(value, width = 4, height = 3, wide = 0, previous = value - 1, blend = 0) {
      if (gpu) send(0, 1, 2, 4, 5, 3, width, height, value, previous, blend, wide);
      else {
        heap.fill(value);
        send(0, width, height, wide);
        heap.fill(255);
      }
    },
    timers: () => timers.size,
    offer(time, sameTexture = false) {
      wallNow = time;
      if (!sameTexture) texture = undefined;
      Module.presentIfDue?.();
    },
    runTimer(sameTexture = false, extraDelay = 0) {
      assert.equal(timers.size, 1, 'One backup per refresh');
      const [id, { callback, time }] = timers.entries().next().value;
      timers.delete(id);
      if (!sameTexture) texture = undefined;
      wallNow = time + extraDelay;
      callback();
      assert.equal(timers.size, 0, 'A timer cannot arm another backup');
      return wallNow;
    },
    refresh(time, actualTime = time, sameTexture = false) {
      if (!sameTexture) texture = undefined;
      assert(time > now, 'Refresh timestamps must increase');
      now = time;
      wallNow = actualTime;
      for (const callback of callbacks.splice(0)) callback(now);
      assert.equal(callbacks.length, 1, 'Exactly one presentation callback is scheduled');
      assert.equal(notified, presented.length, 'Only real image submissions notify onPresent');
      assert.equal(ready().length + free().length, 3, 'The presentation pool never grows');
      if (gpu) assert.equal(uniforms, 4, 'GPU uniform buffers are allocated only once');
    },
    retireSurface() {
      const surface = source.indexOf('if (restore_surface) {', source.indexOf('bool restore_device() {'));
      const begin = source.indexOf('EM_ASM({', surface);
      assert(surface >= 0 && begin > surface);
      const start = begin + 'EM_ASM({'.length;
      const end = source.indexOf('\n        });', start);
      assert(start >= 0 && end > start);
      vm.runInContext('(function(){' + source.slice(start, end) + '})()', context);
      uniforms = 0;
    },
    sourceCanvases: () => canvases.length,
    resources: () => ({ writes, bundles, params, texCreated, texDestroyed, texCopies }),
    resize(w, h) {
      Module.canvas.width = w;
      Module.canvas.height = h;
    },
  };
}

// A field acknowledgement follows the same refresh even when the first
// queued image is waiting for its spare. No parallel RAF or empty array churn.
{
  const p = makePresenter('surface');
  p.produce(1);
  p.done(true);
  p.done(true);
  assert.equal(p.callbackCount(), 1);
  let wakes = 0;
  p.Module.shownWaiters.push(() => ++wakes);
  p.refresh(0);
  assert.equal(wakes, 1);
  assert.equal(p.Module.shownPending, false);
  assert.equal(p.presented.length, 0);
  const idleWaiters = p.Module.shownWaiters;
  p.produce(2);
  p.done(true);
  p.refresh(1000 / 60);
  assert.equal(p.Module.shownWaiters, idleWaiters);
  assert.equal(p.Module.shownPending, false);
  assert.equal(p.presented.length, 1);
  assert.equal(wakes, 1);
}
{
  const p = makePresenter('surface');
  p.done(false);
  p.done(false);
  assert.equal(p.callbackCount(), 1, 'Coalesce standalone refresh before the first GPU field');
}

// A render slice may consume the rest of the refresh. Only yield early
// with a spare image, a known presentation time and an active GPU presenter.
{
  const p = makePresenter('surface');
  p.Module.yieldForBufferedFrames = true;
  p.produce(1);
  p.produce(2);
  assert.equal(p.done(true), 0, 'No deadline before the first submission');
  p.refresh(0);
  p.Module.surfacePresentedAt = -15;
  assert.equal(p.done(true), 0, 'Keep producing until a spare image exists');
  p.produce(3);
  assert.equal(p.done(true), 1, 'The next slice would cross the refresh deadline');
  p.Module.surfacePresentedAt = -2;
  assert.equal(p.done(true), 0, 'Enough time remains for another slice');
  p.Module.surfacePresentedAt = -20;
  assert.equal(p.done(true), 1, 'An overdue refresh takes priority');
  assert.equal(p.callbackCount(), 1);
  p.refresh(1000 / 60);
  assert.deepEqual(
    p.presented.map((frame) => frame.value),
    [1, 2]
  );
}

// The device can be lost after attaching the canvas but before the
// first field creates the queue or starts the presentation callback.
{
  const p = makePresenter('surface');
  assert.equal(p.Module.surfaceFrames, undefined);
  p.retireSurface();
  p.produce(10);
  p.produce(11);
  p.refresh(0);
  p.refresh(1000 / 60);
  assert.deepEqual(
    p.presented.map((frame) => frame.value),
    [10, 11]
  );
}

// A device loss can leave an old RAF queued when the replacement device
// has already published two fields. Only the new callback may consume them.
{
  const p = makePresenter('surface');
  p.produce(1);
  p.produce(2);
  p.done(true);
  const releases = [];
  p.Module.shownWaiters.push(() => releases.push('shown'));
  p.Module.surfaceYield = () => {
    assert.equal(p.Module.surfaceYield, undefined);
    releases.push('yield');
  };
  p.retireSurface();
  assert.deepEqual(releases, ['shown', 'yield']);
  assert.equal(p.Module.shownPending, false);
  assert.equal(p.Module.surfaceAck, undefined);
  p.produce(10);
  p.produce(11);
  p.done(true);
  p.Module.shownWaiters.push(() => releases.push('replacement'));
  p.refresh(0);
  assert.deepEqual(releases, ['shown', 'yield', 'replacement']);
  p.refresh(1000 / 60);
  assert.deepEqual(
    p.presented.map((frame) => frame.value),
    [10, 11]
  );
}

// The fourth field reuses the first binding on the next cycle. The
// queue length and presentation count need not stay in phase with it.
{
  const p = makePresenter('surface');
  p.produce(1);
  for (let i = 0; i < 20; ++i) {
    p.produce(((i + 1) % 4) + 1);
    p.refresh((i * 1000) / 60);
    assert.equal(p.presented.at(-1).value, (i % 4) + 1);
  }
  assert.equal(p.resources().writes, 4);
  assert.equal(p.resources().bundles, 4);
  p.resize(16, 12);
  p.produce(99);
  p.refresh((20 * 1000) / 60);
  assert.deepEqual(p.resources().params.slice(5, 7), [16, 12]);
  p.refresh((21 * 1000) / 60);
  assert.equal(p.presented.at(-1).value, 99);
  assert.equal(p.resources().writes, 6);
  assert.equal(p.resources().bundles, 4);
}

for (const kind of ['copy', 'surface', 'worker-clock']) {
  const p = makePresenter(kind),
    step = 1000 / 60;
  let tick = 0;
  const refresh = () => p.refresh(tick++ * step);
  p.produce(1);
  refresh();
  assert.equal(p.presented.length, 0, 'Prime before consuming the only completed frame');
  p.produce(2);
  refresh();
  let next = 3;
  for (let i = 0; i < 100; ++i) {
    if (i % 2) {
      p.produce(next++);
      p.produce(next++);
    }
    refresh();
  }
  assert.deepEqual(
    p.presented.map((f) => f.value),
    Array.from({ length: 101 }, (_, i) => i + 1),
    kind + ': FIFO with zero/two-frame production at 60 Hz'
  );
  assert(p.sourceCanvases() <= 4, 'At most three source canvases and one scaling canvas are needed');
  p.Module.paused = true;
  let pausedWake = 0;
  if (kind === 'surface') p.Module.surfaceYield = () => ++pausedWake;
  for (const value of [150, 151, 152, 153]) p.produce(value);
  const count = p.presented.length;
  refresh();
  refresh();
  assert.equal(p.presented.length, count, 'Pause freezes the displayed image');
  if (kind === 'surface')
    assert.equal(pausedWake, 1, 'Pause releases a pending capacity wake without submitting an image');
  p.Module.paused = false;
  refresh();
  refresh();
  refresh();
  assert.deepEqual(
    p.presented.slice(-3).map((f) => f.value),
    [151, 152, 153],
    'Overflow keeps the newest three images'
  );
  refresh();
  assert.equal(p.presented.length, count + 3, 'An empty queue must not report a duplicate');
  p.produce(160, 2, 2, 1);
  refresh();
  assert.equal(p.presented.at(-1).value, 160, 'Size and aspect changes retain the new frame');
  p.Module.failed = true;
  p.produce(170);
  refresh();
  assert.equal(p.presented.at(-1).value, 160, 'Failure stops presentation');

  // The old presenter drains a pair on adjacent 120 Hz refreshes, resulting in
  // alternating 8.3/25 ms image gaps despite its apparently correct 60 fps average.
  const paired = makePresenter(kind);
  let released = 0;
  if (kind === 'surface')
    paired.Module.surfaceYield = () => {
      assert.equal(paired.presented.length, 1, 'Submit the prepared image before waking native preparation');
      assert.equal(paired.Module.surfaceYield, undefined, 'Retire the wake before resuming its producer');
      ++released;
    };
  let value = 1;
  for (let i = 0; i < 1200; ++i) {
    if (i % 4 === 0) {
      paired.produce(value++ % 251);
      paired.produce(value++ % 251);
    }
    paired.refresh((i * 1000) / 120);
  }
  assert.equal(paired.presented.length, 600, kind + ': paired producer sustains 60 fps on a 120 Hz display');
  if (kind === 'surface')
    assert.equal(released, 1, 'The presenter releases a capacity suspension exactly once');
  assert.deepEqual(
    paired.presented.map((f) => f.value),
    Array.from({ length: 600 }, (_, i) => (i + 1) % 251)
  );
  for (let i = 1; i < paired.presented.length; ++i)
    assert(
      Math.abs(paired.presented[i].time - paired.presented[i - 1].time - step) < 1e-6,
      kind + ': no 8.3/25 ms catch-up judder'
    );

  for (const hz of [64, 72, 75, 90, 120, 144, 165, 240]) {
    const paced = makePresenter(kind),
      expected = [];
    let produced = 0;
    const produce = () => {
      const value = ++produced % 251;
      expected.push(value);
      paced.produce(value);
    };
    produce();
    produce();
    if (kind === 'surface')
      assert.equal(
        paced.Module.surfaceClock.refreshInterval(),
        step,
        'Before calibration the audio reserve assumes a 60 Hz refresh'
      );
    for (let i = 0; i <= hz * 5; ++i) {
      while (produced < 2 + Math.floor((i * 60) / hz + 1e-8)) produce();
      paced.refresh((i * 1000) / hz);
    }
    assert.equal(
      paced.presented.length,
      301,
      kind + ': retain 60 fps rather than rounding deadlines at ' + hz + ' Hz'
    );
    if (kind === 'surface')
      assert(
        Math.abs(paced.Module.surfaceClock.refreshInterval() - 1000 / hz) < 1e-6,
        'The audio reserve uses the measured display period at ' + hz + ' Hz'
      );
    assert.deepEqual(
      paced.presented.map((f) => f.value),
      expected.slice(0, 301)
    );
    for (let i = 1; i < paced.presented.length; ++i) {
      const ticks = ((paced.presented[i].time - paced.presented[i - 1].time) * hz) / 1000;
      assert(
        ticks >= Math.floor(hz / 60) - 1e-6 && ticks <= Math.ceil(hz / 60) + 1e-6,
        'Use adjacent available display intervals'
      );
    }
  }

  // Real display clocks are rarely exact nominal multiples. Avoid periodic
  // third-refresh gaps at 120.005 Hz and follow 119.88 Hz without phase skips.
  for (const hz of [119.88, 120.0048, 239.76, 240.0096]) {
    const paced = makePresenter(kind),
      multiple = Math.round(hz / 60);
    let produced = 0;
    for (let i = 0; i < hz * 180; ++i) {
      while (produced < 2 + Math.floor((i * 60) / hz + 1e-8)) paced.produce(++produced % 251);
      paced.refresh((i * 1000) / hz);
      assert.equal(
        paced.presented.length,
        Math.floor(i / multiple) + 1,
        kind + ': follow nominal display multiple without clock-drift skips at ' + hz + ' Hz'
      );
    }
  }

  // Uneven timestamp precision must not turn a steady display into a
  // different refresh rate. Warm up the estimate, then check actual delivery.
  for (const hz of [60, 120]) {
    const noisy = makePresenter(kind),
      multiple = hz / 60;
    let produced = 0;
    for (let i = 0; i < hz * 10; ++i) {
      while (produced < 2 + Math.floor(i / multiple)) noisy.produce(++produced % 251);
      const timestamp = (i * 1000) / hz + [0, -0.25, -0.5][i % 3];
      noisy.refresh(timestamp);
      if (i > 100) {
        const previous = noisy.presented.at(-2),
          last = noisy.presented.at(-1);
        const gap = last.time - previous.time;
        assert(
          gap >= 1000 / 60 - 0.51 && gap <= 1000 / 60 + 0.51,
          kind + ': timestamp noise must not skip a display interval'
        );
      }
    }
  }

  for (const hz of [50, 59.94, 60, 60.0024]) {
    const paced = makePresenter(kind);
    let produced = 0;
    for (let i = 0; i < hz * 180; ++i) {
      while (produced < 2 + Math.floor((i * 60) / hz + 1e-8)) paced.produce(++produced % 251);
      paced.refresh((i * 1000) / hz);
      assert.equal(
        paced.presented.length,
        i + 1,
        kind + ': follow near-60/slow refresh directly without phase-drift skips at ' + hz + ' Hz'
      );
    }
  }

  // Firefox timestamp error can drift across several refreshes, so a short
  // average temporarily resembles 117/123 Hz despite a steady 120 Hz stream.
  // There are no missing callbacks: every pair must still deliver one image.
  const drifting = makePresenter(kind);
  let produced = 0,
    lastDelivery = -2;
  for (let i = 0; i < 2400; ++i) {
    if (i % 4 === 0) {
      drifting.produce(++produced % 251);
      drifting.produce(++produced % 251);
    }
    let jitter = 0;
    if (i >= 240) {
      const phase = (i - 240) % 64;
      jitter = phase < 16 ? phase * 0.2 : phase < 48 ? 3.2 - (phase - 16) * 0.2 : -3.2 + (phase - 48) * 0.2;
    }
    const count = drifting.presented.length;
    drifting.refresh((i * 1000) / 120 + jitter);
    if (drifting.presented.length !== count) {
      assert.equal(
        i - lastDelivery,
        2,
        kind + ': gradual timestamp drift must not produce one/three-refresh judder'
      );
      lastDelivery = i;
    }
  }
  assert.equal(drifting.presented.length, 1200);
  assert.deepEqual(
    drifting.presented.map((f) => f.value),
    Array.from({ length: 1200 }, (_, i) => (i + 1) % 251)
  );

  const changing = makePresenter(kind);
  let time = 0,
    generated = 0;
  for (const hz of [60, 120, 90, 144, 240, 60]) {
    const start = time;
    for (let i = 0; i < hz * 3; ++i) {
      const now = start + (i * 1000) / hz;
      while (generated < 2 + Math.floor((now * 60) / 1000 + 1e-8)) changing.produce(++generated % 251);
      changing.refresh(now);
    }
    time += 3000;
    const settled = changing.presented.filter((frame) => frame.time >= start + 1000 && frame.time < time);
    assert(
      settled.length >= 118 && settled.length <= 122,
      kind + ': retain 60 fps after changing to ' + hz + ' Hz'
    );
    for (let i = 1; i < settled.length; ++i)
      assert(
        settled[i].time - settled[i - 1].time <= (Math.ceil(hz / 60) * 1000) / hz + 0.51,
        'Display-rate changes must not leave the clock in the previous pacing mode'
      );
  }

  // Recover from a long pause/stall at high refresh without draining stale
  // deadlines as a rapid burst. The queue must remain bounded throughout.
  for (const pause of [false, true]) {
    const resumed = makePresenter(kind);
    resumed.produce(1);
    resumed.produce(2);
    resumed.refresh(0);
    if (pause) {
      resumed.Module.paused = true;
      resumed.refresh(1000 / 120);
    }
    for (const value of [3, 4, 5, 6]) resumed.produce(value);
    resumed.Module.paused = false;
    for (let i = 0; i < 6; ++i) resumed.refresh(1000 + (i * 1000) / 120);
    assert.deepEqual(
      resumed.presented.map((f) => f.value),
      [1, 4, 5, 6]
    );
    assert.deepEqual(
      resumed.presented.slice(1).map((f) => Math.round(f.time * 1000)),
      [1000000, 1016667, 1033333]
    );
  }
}
{
  const p = makePresenter('surface');
  p.produce(1);
  p.produce(2);
  p.refresh(10, 15.4);
  assert.equal(
    p.Module.surfacePresentedAt,
    15.4,
    'Capacity prediction uses actual submission time when RAF timestamps lag'
  );
  p.Module.paused = true;
  p.refresh(26.7, 35);
  assert.equal(p.Module.surfacePresentedAt, 15.4, 'A paused refresh does not claim a new submission');
  p.Module.paused = false;
  p.refresh(43.4, 49);
  assert.equal(p.Module.surfacePresentedAt, 49, 'Resuming records the next actual submission');
}
function steadySurface(hz = 60) {
  const p = makePresenter('surface');
  p.produce(1);
  for (let i = 1; i <= 40; ++i) {
    if (p.Module.surfaceFrames.length < 2) p.produce(i + 1);
    p.refresh((i * 1000) / hz);
    if (hz !== 60) assert.equal(p.timers(), 0, 'No extra timer at ' + hz + ' Hz');
  }
  return p;
}
for (const hz of [24, 30, 50, 75, 90, 120, 144, 240]) steadySurface(hz);

{
  const p = steadySurface();
  const step = 1000 / 60;
  p.produce(42);
  p.done(true);
  let ack = 0,
    wake = 0;
  p.Module.shownWaiters.push(() => ++ack);
  p.Module.surfaceYield = () => ++wake;
  const wall = p.runTimer();
  assert.equal(p.presented.length, 41);
  assert.equal(p.presented.at(-1).value, 41);
  assert.equal(p.Module.surfacePresentedAt, wall);
  assert.equal(ack, 1);
  assert.equal(wake, 1);
  p.refresh(41 * step, wall + 4);
  assert.equal(p.presented.length, 41, 'The delayed refresh is already covered');
  assert.equal(p.Module.surfaceFrames.length, 1);
  p.refresh(42 * step);
  assert.equal(p.presented.at(-1).value, 42);
  assert.equal(ack, 1);
  assert.equal(wake, 1);
}
{
  const p = steadySurface();
  p.produce(42);
  p.runTimer();
  p.refresh((42 * 1000) / 60);
  assert.equal(p.presented.at(-1).value, 42, 'Next distinct refresh after a skipped callback');
}
{
  const p = steadySurface();
  p.produce(42);
  const wall = p.runTimer(false, 14);
  p.refresh((42 * 1000) / 60, wall + 1);
  assert.equal(p.presented.length, 41, 'A delayed timer cannot trigger a burst');
  p.refresh((43 * 1000) / 60);
  assert.equal(p.presented.at(-1).value, 42);
}
{
  const p = steadySurface();
  const wall = p.runTimer(true);
  assert.equal(p.presented.length, 40, 'The same canvas texture cannot be overwritten');
  assert.equal(p.Module.surfaceFrames.length, 1);
  p.refresh((41 * 1000) / 60, wall + 2);
  assert.equal(p.presented.at(-1).value, 41);
  p.runTimer();
  assert.equal(p.presented.length, 41, 'Empty backup cannot report a duplicate');
  p.produce(42);
  p.refresh((42 * 1000) / 60, (42 * 1000) / 60 + 4);
  assert.equal(p.presented.at(-1).value, 42, 'Normal refresh still dequeues after an empty backup');
}
for (const state of ['failed', 'paused', 'stoppedForReload']) {
  const p = steadySurface();
  p.Module[state] = true;
  p.runTimer();
  assert.equal(p.presented.length, 40);
  p.refresh((41 * 1000) / 60, (41 * 1000) / 60 + 3);
  assert.equal(p.timers(), 0);
  assert.equal(p.Module.surfaceFrames.length, 1);
}
{
  const p = steadySurface();
  p.retireSurface();
  p.produce(100);
  p.produce(101);
  p.done(true);
  let woke = false;
  p.Module.surfaceYield = () => {
    woke = true;
  };
  p.runTimer();
  assert.equal(woke, false);
  assert.equal(p.presented.length, 40);
  p.refresh((42 * 1000) / 60);
  assert.equal(woke, true);
  assert.equal(p.presented.at(-1).value, 100, 'Retired timers cannot consume replacement fields');
}

{
  const p = steadySurface();
  const due = (41 * 1000) / 60;
  p.produce(42);
  p.offer(due - 1);
  assert.equal(p.presented.length, 40, 'A render boundary cannot advance the clock');
  p.offer(due + 0.1);
  assert.equal(p.presented.at(-1).value, 41);
  assert.equal(p.timers(), 0);
  p.offer(due + 1);
  p.refresh(due, due + 5);
  assert.equal(p.presented.length, 41);
  p.refresh((42 * 1000) / 60);
  assert.equal(p.presented.at(-1).value, 42);
}
{
  const p = steadySurface();
  p.offer((41 * 1000) / 60 + 1, true);
  assert.equal(p.presented.length, 40, 'A busy canvas keeps its queued field');
  assert.equal(p.timers(), 1);
  p.runTimer();
  assert.equal(p.presented.at(-1).value, 41);
}
{
  const p = makePresenter('gpu');
  p.produce(10, 64, 32, 0, 9, 0);
  p.produce(11, 64, 32, 0, 10, 1);
  p.refresh(16.6, 16.6);
  assert.equal(p.resources().texCreated, 2, 'Allocate ping-pong RGBA8 textures for 64-aligned width');
  assert.equal(p.resources().texCopies, 1, 'Initial frame copies only current');
  p.refresh(33.2, 33.2);
  assert.equal(p.resources().texCopies, 2, 'Sequential blended frame reuses previous texture');
  p.produce(15, 64, 32, 0, 14, 1);
  p.refresh(49.8, 49.8);
  assert.equal(p.resources().texCopies, 4, 'Dropped blended frame copies both current and previous');
  p.produce(16, 128, 64, 0, 15, 0);
  p.refresh(66.4, 66.4);
  assert.equal(p.resources().texCreated, 4);
  assert.equal(p.resources().texDestroyed, 2, 'Resize destroys old ping-pong textures');
  p.retireSurface();
  assert.equal(p.resources().texDestroyed, 4, 'Device loss destroys live presentation textures');
}
console.log(
  'Both presenters: FIFO pixels/fields, 24–240 Hz pacing, paired production, timestamp drift and display changes, bounded pool, pause/stall recovery, late callbacks, device retirement, resize and failure passed'
);
