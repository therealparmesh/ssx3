const assert = require('node:assert/strict'),
  fs = require('node:fs'),
  vm = require('node:vm'),
  os = require('node:os'),
  path = require('node:path'),
  { execFileSync } = require('node:child_process');
const { create } = require('../web/pixel-producer.js');
const root = path.join(__dirname, '..'),
  temp = fs.mkdtempSync(path.join(os.tmpdir(), 'ssx3-prime-'));
execFileSync('python3', [
  root + '/scripts/export_frame_clock.py',
  root + '/web/frame-presentation.js',
  temp + '/frame-clock.js',
]);
async function exercise(
  firefox,
  hasScheduler = false,
  hasAsyncWait = false,
  mobile = false,
  primeFrames = 3,
  refill = true,
  supplySpare = true
) {
  let raf,
    listener,
    shown = 0,
    workerCreated = 0;
  const messages = [],
    timers = new Map(),
    pixels = [],
    failures = [];
  let timerId = 0;
  class Worker {
    constructor() {
      ++workerCreated;
    }
    addEventListener(type, fn) {
      if (type === 'message') listener = fn;
    }
    removeEventListener() {}
    postMessage(m) {
      messages.push(structuredClone(m));
    }
    terminate() {}
  }
  for (const depth of [0, 1, 4, 2.5, NaN])
    assert.throws(() => create({ Worker, primeFrames: depth }), /priming depth/);
  assert.equal(workerCreated, 0, 'Invalid depth must fail before creating a worker');
  const queue = {
    writeTexture(_destination, data) {
      pixels.push(data[0]);
    },
    submit() {},
  };
  const device = {
    queue,
    lost: new Promise(() => {}),
    addEventListener() {},
    createShaderModule() {
      return {};
    },
    createRenderPipeline() {
      return {
        getBindGroupLayout() {
          return {};
        },
      };
    },
    createSampler() {
      return {};
    },
    createTexture() {
      return {
        createView() {
          return {};
        },
        destroy() {},
      };
    },
    createBindGroup() {
      return {};
    },
    createRenderBundleEncoder() {
      return {
        setPipeline() {},
        setBindGroup() {},
        draw() {},
        finish() {
          return {};
        },
      };
    },
    createCommandEncoder() {
      return {
        beginRenderPass() {
          return { setViewport() {}, executeBundles() {}, end() {} };
        },
        finish() {
          return {};
        },
      };
    },
  };
  const canvas = {
    width: 4,
    height: 3,
    getContext() {
      return {
        configure() {},
        getCurrentTexture() {
          return {
            createView() {
              return {};
            },
          };
        },
      };
    },
  };
  const wakes = [];
  let wakeAt;
  const atomics = Object.create(Atomics);
  atomics.waitAsync = hasAsyncWait
    ? (array, index, value, delay) => {
        assert.ok(
          firefox || hasScheduler || mobile,
          'Only a presenter with prepared uploads can request a wake'
        );
        assert.equal(Atomics.load(array, index), value);
        assert.ok(delay > 0);
        wakeAt = stamp + delay;
        return { async: true, value: new Promise((resolve) => wakes.push(resolve)) };
      }
    : undefined;
  const scope = {
    performance: { now: () => stamp },
    Uint8Array,
    Int32Array,
    SharedArrayBuffer,
    Atomics: atomics,
    MessagePort: class {},
    navigator: {
      userAgent: firefox ? 'Firefox/158.0' : 'Chromium/156.0',
      gpu: {
        requestAdapter: async () => ({ requestDevice: async () => device }),
        getPreferredCanvasFormat: () => 'bgra8unorm',
      },
    },
    GPUTextureUsage: { COPY_DST: 1, TEXTURE_BINDING: 2 },
    setTimeout(fn, delay) {
      const id = ++timerId;
      timers.set(id, { fn, due: stamp + delay });
      return id;
    },
    clearTimeout(id) {
      timers.delete(id);
    },
    requestAnimationFrame(fn) {
      raf = fn;
    },
    addEventListener() {},
    postMessage(m) {
      listener({ data: structuredClone(m) });
    },
  };
  // A browser with the scheduling API should still cancel an unused timer.
  if (hasScheduler)
    scope.scheduler = {
      postTask() {
        assert.fail('An unused backup must be cancellable');
      },
    };
  scope.self = scope;
  const context = vm.createContext(scope);
  scope.importScripts = () => vm.runInContext(fs.readFileSync(temp + '/frame-clock.js', 'utf8'), context);
  vm.runInContext(fs.readFileSync(root + '/web/pixel-presenter-worker.js', 'utf8'), context);
  const producer = create({
    Worker,
    url: 'presenter',
    canvas: {},
    slotBytes: 4,
    prepareTexture: mobile,
    primeFrames,
    onPresent() {
      ++shown;
    },
    onFailure(e) {
      failures.push(e.message);
    },
  });
  const deliver = async () => {
    for (const m of messages.splice(0)) {
      if (m.type === 'init') m.canvas = canvas;
      await scope.onmessage({ data: m });
    }
  };
  await deliver();
  await producer.ready;
  let stamp = 0;
  const tick = () => {
    raf((stamp += 1000 / 60));
  };
  const publish = async (value) => {
    producer.publish(new Uint8Array([value, 0, 0, 255]), 1, 1, false);
    await deliver();
  };
  const prepare = () => {
    for (const [id, task] of [...timers])
      if (task.due <= stamp) {
        timers.delete(id);
        task.fn();
      }
  };
  await publish(1);
  await publish(2);
  tick();
  if (primeFrames === 2) {
    assert.equal(shown, 1);
    prepare();
    assert.equal(wakes.length, 1, 'Arm before the producer publishes the spare');
    const refresh = stamp + 1000 / 60;
    if (refill) await publish(3);
    stamp = wakeAt;
    wakes.pop()('timed-out');
    await Promise.resolve();
    assert.equal(shown, refill ? 2 : 1, 'An early submission requires a spare at wake time');
    // When a spare arrives just after an early draw, preparation can
    // reserve a refill timer before the covered RAF callback arrives.
    if (refill) {
      prepare();
      assert.equal(wakes.length, 0, 'The refill cannot submit early without a real callback');
      await publish(4);
    }
    stamp = refresh + 4;
    raf(refresh);
    prepare();
    assert.equal(shown, 2, 'Submit exactly once across the wake and refresh');
    if (refill) {
      assert.equal(wakes.length, 1, 'Reuse the timer and restore its independent Firefox wake');
      stamp = wakeAt;
      wakes.pop()('timed-out');
      await Promise.resolve();
      assert.equal(shown, 3, 'A prepared image and spare can cover the next delayed task');
      stamp = refresh + 1000 / 60;
      raf(stamp);
      prepare();
      assert.equal(shown, 3, 'A covered callback cannot consume the spare');
      // Reach a steady phase with the next texture prepared and one spare.
      // These refresh stamps alternate around the 60 Hz period like Firefox.
      for (let value = 4; value <= 12; ++value) {
        await publish(value + 1);
        const expected = stamp + (value % 2 === 0 ? 16.1 : 17.2);
        assert.equal(wakes.length, 1);
        assert(wakeAt < expected);
        stamp = wakeAt;
        wakes.pop()('timed-out');
        await Promise.resolve();
        assert.equal(shown, value);
        prepare();
        if (value < 12) {
          stamp = expected;
          raf(expected);
          prepare();
          assert.equal(shown, value);
        }
      }
      // Omit the callback for the last early draw. Only a refilled queue
      // may cover one more interval, even when the second task runs late.
      const last = stamp;
      assert.equal(wakes.length, 0);
      if (supplySpare) await publish(14);
      stamp = last + 15.9;
      prepare();
      assert.equal(shown, 12, 'Keep the prepared texture for a full period');
      stamp = last + 20;
      prepare();
      assert.equal(shown, supplySpare ? 13 : 12, 'Leave room for browser dispatch inside 25 ms');
      prepare();
      if (supplySpare) await publish(15);
      stamp = last + 39;
      prepare();
      assert.equal(shown, supplySpare ? 13 : 12, 'Never chain another extension without a refresh');
      assert.deepEqual(
        pixels,
        Array.from({ length: supplySpare ? 14 : 13 }, (_, i) => i + 1)
      );
    } else {
      tick();
      assert.deepEqual(pixels, [1, 2]);
    }
    assert.equal(producer.replacements, 0);
    assert.deepEqual(failures, []);
    producer.close();
    return;
  }
  assert.equal(shown, 0, 'Two images cannot satisfy full-depth startup');
  await publish(3);
  tick();
  assert.equal(shown, 1);
  prepare();
  tick();
  prepare();
  tick();
  assert.equal(shown, 3);
  assert.deepEqual(pixels, [1, 2, 3]);
  // Pause with one pinned/prepared image. Resume must count it toward depth,
  // retain its ownership and wait for two fresh images, then show it first.
  await publish(4);
  prepare();
  producer.pause(true);
  await deliver();
  tick();
  producer.pause(false);
  await deliver();
  tick();
  assert.equal(shown, 3);
  await publish(5);
  tick();
  assert.equal(shown, 3);
  await publish(6);
  tick();
  assert.equal(shown, 4);
  prepare();
  tick();
  prepare();
  tick();
  assert.equal(shown, 6);
  assert.deepEqual(pixels, [1, 2, 3, 4, 5, 6]);
  assert.equal(producer.free.length, 3);
  if (firefox || hasScheduler) {
    await publish(7);
    await publish(8);
    await publish(9);
    tick();
    prepare();
    assert.equal(shown, 7);
    assert.equal([...timers.values()].filter((job) => job.due > stamp + 10).length, 1);
    const delayedStamp = stamp + 1000 / 60;
    if (!firefox) {
      stamp = delayedStamp + 1.5;
      prepare();
      assert.equal(shown, 7, 'Normal refresh delivery gets priority over the backup');
    }
    stamp = delayedStamp + 3;
    if (!firefox && hasScheduler && hasAsyncWait) {
      const wake = wakes.pop();
      for (const stale of wakes.splice(0)) stale('timed-out');
      await Promise.resolve();
      assert.equal(shown, 7, 'Expired waits cannot consume the current deadline');
      wake('timed-out');
      await Promise.resolve();
      assert.equal(shown, 8, 'The independent wake can win before a delayed timer');
    }
    prepare();
    assert.equal(shown, 8, 'One overdue refresh should use the prepared upload');
    await publish(10);
    prepare();
    prepare();
    assert.equal(shown, 8, 'Do not consume a partial refill on a timer');
    raf(delayedStamp);
    assert.equal(shown, 8, 'Delayed callback must not present twice');
    tick();
    assert.equal(shown, 9);
    prepare();
    stamp += 20;
    prepare();
    assert.equal(shown, 9, 'Preserve the last queued frame');
    tick();
    assert.equal(shown, 10);
    assert.deepEqual(pixels, [1, 2, 3, 4, 5, 6, 7, 8, 9, 10]);
    tick();
    tick();
    await publish(11);
    await publish(12);
    prepare();
    prepare();
    assert.equal(shown, 10, 'Empty refreshes invalidate the previous deadline');
    tick();
    assert.equal(shown, 11);
    prepare();
    producer.pause(true);
    await deliver();
    assert.equal(timers.size, 0);
    producer.pause(false);
    await deliver();
    await publish(13);
    await publish(14);
    tick();
    prepare();
    assert.equal(shown, 12);
    assert.equal([...timers.values()].filter((job) => job.due > stamp + 10).length, 1);
    producer.pause(true);
    await deliver();
    assert.equal(timers.size, 0, 'Pause cancels a live backup');
    if (!firefox && hasScheduler && hasAsyncWait) {
      for (const wake of wakes.splice(0)) wake('timed-out');
      await Promise.resolve();
      assert.equal(shown, 12, 'Pause invalidates all pending wakes');
    }
    producer.pause(false);
    await deliver();
    await publish(15);
    // A faster display should remain on its own refresh multiple.
    const fast = () => {
      raf((stamp += 1000 / 120));
    };
    fast();
    const afterResume = shown;
    prepare();
    assert.equal(shown, afterResume, 'A cancelled timer must not release a new frame');
    fast();
    prepare();
    fast();
    prepare();
    assert.equal(shown, 14);
    assert.equal(timers.size, 0);
    fast();
    fast();
    assert.equal(shown, 15);

    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    await publish(16);
    await publish(17);
    await publish(18);
    tick();
    assert.equal(shown, 16);
    // Hold the upload task and deliver the deadline first. The two queued
    // frames permit one synchronous upload, never a second immediate submit.
    if (firefox) prepare(); // Texture writes stay outside the timer callback.
    const refresh = stamp + 1000 / 60;
    stamp = refresh + 14;
    for (const [id, task] of [...timers])
      if (task.due > refresh - 1 && task.due <= stamp) {
        timers.delete(id);
        task.fn();
      }
    assert.equal(shown, 17, 'A delayed upload task must not prevent deadline coverage');
    raf(refresh);
    stamp = refresh + 1000 / 60;
    raf(stamp);
    assert.equal(shown, 17, 'Two close refreshes must not drain queued frames in a burst');
    prepare();
    tick();
    assert.equal(shown, 18);
    assert.deepEqual(pixels.slice(-3), [16, 17, 18]);
    // Replay the Snow Jam trace in milliseconds from the previous draw.
    // Its empty tick was between two display stamps 33.33 ms apart.
    const previous = stamp;
    prepare();
    stamp = previous + 16.67;
    raf(previous + 15.32);
    stamp = previous + 17.675;
    await publish(19);
    assert.equal(shown, 19, 'Do not defer the only image for an empty refresh to another task');
    stamp = previous + 19.42;
    prepare();
    assert.equal(shown, 19, 'A slightly late image should use the empty refresh');
    stamp = previous + 31.26;
    await publish(20);
    prepare();
    assert.equal(shown, 19, 'A recovered refresh must release only one image');
    stamp = previous + 35.125;
    raf(previous + 31.985);
    prepare();
    assert.equal(shown, 20, 'Recovery must preserve the next real refresh');
    tick();
    stamp += 9;
    await publish(21);
    prepare();
    assert.equal(shown, 20, 'An expired refresh must not trigger a late draw');
    tick();
    prepare();
    assert.equal(shown, 21);
    tick();
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    await publish(22);
    await publish(23);
    await publish(24);
    prepare();
    assert.equal(shown, 21, 'Pause must invalidate the unused refresh');
    tick();
    prepare();
    tick();
    prepare();
    tick();
    assert.equal(shown, 24);
    assert.deepEqual(pixels.slice(-6), [19, 20, 21, 22, 23, 24]);

    // Chromium skipped two refreshes, then one more. A late callback
    // followed by an on-time callback left just 8.67 ms between draws.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    await publish(25);
    await publish(26);
    for (let id = 27; id <= 58; id++) {
      await publish(id);
      tick();
      prepare();
    }
    for (const gap of [50, 33.33]) {
      await publish(shown + 3);
      stamp += gap;
      raf(stamp);
      prepare();
    }
    await publish(shown + 3);
    const late = stamp + 1000 / 60;
    stamp = late + 10.07;
    raf(late);
    prepare();
    const before = shown;
    await publish(before + 3);
    stamp = late + 1000 / 60 + 2.025;
    raf(late + 1000 / 60);
    assert.equal(shown, before, 'A missed refresh must not disable the spacing guard');
    stamp += 10;
    prepare();
    assert.equal(shown, before + 1, 'The deferred frame must keep its deadline');
    assert.equal(pixels.at(-1), before + 1, 'Recovery must preserve FIFO order');

    tick();
    prepare();
    tick();
    prepare();
    assert.equal(producer.free.length, 3);
    const last = shown,
      start = stamp;
    // Replay the sparse queue in Snow Jam. The producer sends
    // just one fresh image before each late display callback.
    stamp = start + 14;
    await publish(last + 1);
    prepare();
    stamp = start + 20;
    prepare();
    assert.equal(shown, last + 1, 'Use a fresh upload when the last draw drained the queue');
    stamp = start + 26.44;
    raf(start + 16.67);
    assert.equal(shown, last + 1, 'The late refresh must not submit twice');
    stamp = start + 31;
    await publish(last + 2);
    prepare();
    stamp = start + 37;
    prepare();
    assert.equal(shown, last + 2, 'The following fresh image should also meet its deadline');
    stamp = start + 51.77;
    raf(start + 50);
    assert.deepEqual(pixels.slice(-2), [last + 1, last + 2]);

    // Snow Jam shifted display phase after a backup. The refresh 6.25 ms
    // after the draw is covered, but the next real tick should win again.
    for (let i = 0; i < 3; i++) {
      tick();
      prepare();
    }
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    for (let i = 1; i <= 2; i++) await publish(i);
    for (let i = 3; i <= 19; i++) {
      await publish(i);
      tick();
      prepare();
    }
    tick();
    prepare();
    tick();
    prepare();
    const base = shown;
    for (let i = 1; i <= 3; i++) await publish(base + i);
    tick();
    prepare();
    const first = stamp;
    await publish(base + 4);
    stamp = first + 19;
    prepare();
    prepare();
    assert.equal(shown, base + 2, 'Backup must cover the missing refresh');
    stamp = first + 25.25;
    raf(stamp);
    prepare();
    assert.equal(shown, base + 2, 'Nearby display tick is already covered');
    stamp = first + 25.25 + 1000 / 60;
    prepare();
    assert.equal(shown, base + 2, 'Backup must follow the shifted display phase');
    raf(stamp);
    assert.equal(shown, base + 3, 'Return to the display callback after one backup');
    tick();
    assert.equal(shown, base + 4);
    assert.deepEqual(pixels.slice(-4), [base + 1, base + 2, base + 3, base + 4]);

    // A larger shift leaves the next display callback almost 25 ms away.
    // The previous timer fired at 19 ms and the callback arrived 7.94 ms
    // later with a stamp 7.32 ms after that draw.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    await publish(shown + 1);
    await publish(shown + 2);
    for (let i = 0; i < 18; i++) {
      await publish(shown + 3);
      tick();
      prepare();
    }
    tick();
    prepare();
    tick();
    prepare();
    const shifted = shown;
    for (let i = 1; i <= 3; i++) await publish(shifted + i);
    tick();
    prepare();
    const beforeShift = stamp;
    await publish(shifted + 4);
    stamp = beforeShift + 19;
    prepare();
    prepare();
    assert.equal(shown, shifted + 2);
    await publish(shifted + 5);
    stamp += 7.94;
    raf(beforeShift + 19 + 7.32);
    prepare();
    assert.equal(shown, shifted + 2, 'A shifted callback cannot present in a burst');
    stamp = beforeShift + 19 + 19;
    prepare();
    assert.equal(shown, shifted + 3, 'Leave headroom for a late timer after a large phase shift');
    stamp = beforeShift + 19 + 24;
    raf(stamp);
    prepare();
    assert.equal(shown, shifted + 3, 'The real tick must not duplicate the timer draw');
    tick();
    prepare();
    tick();
    prepare();
    assert.equal(shown, shifted + 5);

    // Firefox delivered an already covered tick 14.24 ms late. Its next
    // backup task did not run until 25.40 ms after the previous submission.
    if (firefox) {
      const prior = shown;
      for (let i = 1; i <= 3; i++) await publish(prior + i);
      tick();
      prepare();
      const firstTick = stamp;
      await publish(prior + 4);
      stamp = firstTick + 18.3;
      prepare();
      prepare();
      assert.equal(shown, prior + 2);
      const lastDraw = stamp;
      stamp = lastDraw + 12.6;
      raf(lastDraw - 1.64);
      assert.equal(shown, prior + 3, 'Use a very late covered callback to service the next prepared frame');
      stamp = lastDraw + 15.04;
      raf(stamp);
      prepare();
      assert.equal(shown, prior + 3, 'The following real refresh must not release another frame');
      tick();
      prepare();
      assert.equal(shown, prior + 4);
      assert.equal(producer.free.length, 3);
    }

    // Snow Jam skipped two callbacks in a 50 ms display interval. Permit
    // the second draw only when both released slots have been refilled.
    for (const scenario of ['partial', 'full', 'expired']) {
      const refill = scenario !== 'partial',
        covered = scenario === 'full';
      producer.pause(true);
      await deliver();
      producer.pause(false);
      await deliver();
      const start = shown;
      for (let i = 1; i <= 3; i++) await publish(start + i);
      tick();
      const origin = stamp;
      if (firefox) {
        const deadlines = [...timers.values()].filter((t) => t.due > stamp + 10);
        assert.equal(deadlines.length, 1, 'Arm Firefox before running the upload task');
        assert.equal(
          deadlines[0].due,
          stamp + 17,
          'Allow the 60 Hz refresh without rounding the backup up to 18 ms'
        );
      }
      prepare();
      await publish(start + 4);
      stamp = origin + 19.1;
      prepare();
      if (firefox)
        assert.equal(
          [...timers.values()].filter((t) => t.due > stamp + 10).length,
          1,
          'Reserve the refill deadline before the next upload task'
        );
      prepare();
      assert.equal(shown, start + 2);
      if (refill) await publish(start + 5);
      stamp = origin + (scenario === 'expired' ? 44 : 36.5);
      prepare();
      prepare();
      const expected = start + (covered ? 3 : 2);
      assert.equal(shown, expected, 'Only a full refill may cover another missing callback');
      if (covered) await publish(start + 6);
      stamp = origin + 55;
      prepare();
      prepare();
      assert.equal(shown, expected, 'No third draw without a display callback');
      raf(origin + 50);
      assert.equal(shown, expected + 1, 'Return to the next real refresh');
      tick();
      prepare();
      if (refill) tick();
      assert.equal(producer.free.length, 3);
      assert.deepEqual(
        pixels.slice(start),
        Array.from({ length: shown - start }, (_, i) => start + i + 1)
      );
    }

    // Snow Jam can finish a late upload before the queued deadline task
    // is dispatched. Use the remaining headroom without another timer turn.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    const previousShown = shown;
    for (let i = 1; i <= 3; ++i) await publish(previousShown + i);
    tick();
    const time = stamp;
    const [id, upload] = [...timers].find(([, task]) => task.due === time);
    timers.delete(id);
    stamp = time + 22;
    upload.fn();
    assert.equal(shown, previousShown + 2, 'Finish an overdue prepared frame in the upload turn');
    prepare();
    raf(time + 1000 / 60);
    assert.equal(shown, previousShown + 2, 'Retire the old timer and delayed display tick');
    tick();
    assert.equal(shown, previousShown + 3);
    const drainedAt = stamp;
    stamp += 22;
    await publish(previousShown + 4);
    assert.equal(
      shown,
      previousShown + 4,
      'Use the first overdue publication after draining without another timer'
    );
    prepare();
    raf(drainedAt + 1000 / 60);
    assert.equal(shown, previousShown + 4, 'Do not repeat the fresh frame on a late callback');
    assert.equal(producer.free.length, 3);
  }
  if (firefox) {
    // A backup wins just before RAF. The next timer is already queued
    // for the correct tick. The covered RAF must relax the refill check
    // without putting that timer back at the end of the task queue.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    const base = shown;
    for (let i = 1; i <= 3; ++i) await publish(base + i);
    tick();
    const origin = stamp;
    prepare();
    await publish(base + 4);
    stamp = origin + 17;
    prepare();
    prepare();
    assert.equal(shown, base + 2);
    const deadline = [...timers].find(([, task]) => task.due > stamp + 10);
    assert.ok(deadline);
    stamp = origin + 18;
    raf(origin + 1000 / 60);
    assert.ok(timers.has(deadline[0]), 'Retain the matching timer on a covered callback');
    stamp = origin + 35;
    prepare();
    assert.equal(shown, base + 3, 'Two images suffice after the real callback');
    prepare();
    raf(origin + 2000 / 60);
    assert.equal(shown, base + 3);
    tick();
    assert.equal(shown, base + 4);
    assert.equal(producer.free.length, 3);
  }
  if (firefox || mobile) {
    // Snow Jam skipped the callback after a timer drew from a two-image queue.
    // A publication after that draw leaves a spare even without a third image.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    const start = shown;
    for (let i = 1; i <= 3; ++i) await publish(start + i);
    tick();
    const origin = stamp;
    prepare();
    stamp = origin + (mobile ? 19 : 18);
    prepare();
    prepare();
    assert.equal(shown, start + 2);
    if (mobile && hasAsyncWait) {
      // The predicted tick arrives just before the spare. The later timer
      // must retain the opportunity to draw once that publication arrives.
      stamp = origin + 34;
      wakes.pop()('timed-out');
      await Promise.resolve();
      assert.equal(shown, start + 2, 'Keep the last frame until a spare arrives');
    }
    if (mobile && !hasAsyncWait) {
      stamp = origin + 37;
      prepare();
      assert.equal(shown, start + 2);
      assert.equal(timers.size, 1, 'Keep one bounded scan for a silent refill');
    }
    await publish(start + 4);
    stamp = origin + (mobile ? (hasAsyncWait ? 37 : 41) : 36);
    prepare();
    prepare();
    assert.equal(shown, start + 3, 'Cover the second tick after a proven refill with a spare');
    await publish(start + 5);
    stamp = origin + 54;
    prepare();
    assert.equal(shown, start + 3, 'No third timer draw');
    raf(origin + 50);
    tick();
    assert.equal(producer.free.length, 3);
    assert.deepEqual(
      pixels.slice(start),
      [1, 2, 3, 4, 5].map((i) => start + i)
    );
  }
  if (!firefox && (mobile || hasScheduler)) {
    // Replenishment after an empty refresh still has time to use that
    // refresh when the upload finishes within 24 ms of the last draw.
    for (const [refresh, callback, upload, nextRefresh, nextCallback, recovered, silent] of [
      [15.69, 16.18, 23.55, 32.35, 32.9, true],
      [14.07, 14.66, 20.92, 30.74, 31.49, true],
      [15.69, 16.18, 24.01, 32.35, 32.9, false],
      [15.69, 16.18, 20.49, 32.35, 32.9, true, true],
      [11.46, 11.64, 22.72, 28.54, 28.7, true],
      [11.46, 11.64, 24.01, 28.54, 28.7, false],
    ]) {
      for (let i = 0; i < 3; i++) {
        tick();
        prepare();
      }
      producer.pause(true);
      await deliver();
      producer.pause(false);
      await deliver();
      for (let i = 1; i <= 3; i++) await publish(i);
      for (let i = 0; i < 3; i++) {
        tick();
        prepare();
      }
      const origin = stamp;
      const before = shown;
      stamp = origin + callback;
      raf(origin + refresh);
      stamp = origin + upload;
      if (silent) {
        producer.publish(new Uint8Array([4, 0, 0, 255]), 1, 1, false);
        stamp = origin + 21.25;
        prepare();
        assert.equal(shown, before + 1, 'Discover the published image before its message arrives');
        stamp = origin + 24.25;
        await deliver();
      } else await publish(4);
      assert.equal(shown, before + Number(recovered), 'Use only the remaining budget of the empty refresh');
      if (recovered) await publish(5);
      stamp = origin + nextCallback;
      raf(origin + nextRefresh);
      prepare();
      if (recovered && nextCallback - upload < 9) {
        assert.equal(shown, before + 1, 'A short interval cannot release a second frame immediately');
        stamp = origin + nextCallback + 1000 / 60;
        raf(origin + nextRefresh + 1000 / 60);
        prepare();
      }
      assert.equal(shown, before + (recovered ? 2 : 1), 'The next refresh keeps FIFO frame order');
      assert.deepEqual(pixels.slice(recovered ? -2 : -1), recovered ? [4, 5] : [4]);
      assert.equal(producer.free.length, 3);
    }
  }
  if (mobile) {
    // The first backup ran 28 ms after the last submission. One image
    // remained ready while Chromium held the next refresh callback.
    for (let i = 0; i < 3; i++) {
      tick();
      prepare();
    }
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    for (let i = 1; i <= 2; i++) await publish(i);
    for (let i = 3; i <= 21; i++) {
      await publish(i);
      tick();
      prepare();
    }
    const opening = shown;
    const origin = stamp;
    stamp = origin + 27.97;
    prepare();
    prepare();
    assert.equal(shown, opening + 1, 'Use the first late backup');
    stamp = origin + 43;
    prepare();
    assert.equal(shown, opening + 1, 'Keep a normal interval before draining the last prepared image');
    stamp = origin + 45;
    prepare();
    assert.equal(shown, opening + 2, 'Cover one more refresh with the sole prepared image');
    await publish(22);
    await publish(23);
    prepare();
    stamp = origin + 70;
    prepare();
    assert.equal(shown, opening + 2, 'Wait for a real refresh before extending the backup again');
    raf(stamp);
    assert.equal(shown, opening + 3, 'Resume FIFO presentation on a real refresh');
    assert.deepEqual(pixels.slice(-3), [20, 21, 22]);
    tick();
    prepare();
    assert.equal(producer.free.length, 3);

    if (hasAsyncWait) {
      for (let i = 31; i <= 33; ++i) await publish(i);
      tick();
      prepare();
      const first = stamp;
      const start = shown;
      const refresh = first + 1000 / 60;
      assert.ok(wakeAt >= first + 14 && wakeAt < refresh, 'Target the refresh with enough spacing');
      stamp = wakeAt;
      wakes.pop()('timed-out');
      await Promise.resolve();
      assert.equal(shown, start + 1, 'Submit the prepared image before the refresh while a spare remains');
      stamp = refresh;
      raf(stamp);
      assert.equal(shown, start + 1, 'The real callback cannot submit the same refresh twice');
      tick();
      prepare();
      assert.deepEqual(pixels.slice(-3), [31, 32, 33]);
      assert.equal(producer.free.length, 3);
    }

    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    const start = shown;
    for (let i = 1; i <= 3; ++i) await publish(start + i);
    tick();
    prepare();
    tick();
    prepare();
    stamp += 19;
    prepare();
    assert.equal(timers.size, 1, 'A pinned frame gets one final scan');
    if (hasAsyncWait) {
      // Happiness had the next texture prepared but no spare or display
      // callback at the final scan. Release it once, then resume on RAF.
      assert.equal(shown, start + 2);
      stamp += 4;
      prepare();
      assert.equal(shown, start + 3, 'A missing callback must not strand the only prepared frame');
      assert.equal(producer.free.length, 3);
      stamp += 12;
      raf(stamp - 4);
      assert.equal(shown, start + 3, 'A delayed callback cannot repeat the frame');
      await publish(start + 4);
      tick();
      assert.equal(shown, start + 4);
      assert.equal(producer.free.length, 3);
      assert.deepEqual(
        pixels.slice(start),
        [1, 2, 3, 4].map((i) => start + i)
      );
    } else {
      await publish(start + 4);
      stamp += 6;
      prepare();
      assert.equal(shown, start + 2, 'An expired scan must leave the frame for a real tick');
      assert.equal(timers.size, 0, 'An expired scan cannot rearm itself');
      raf(stamp);
      tick();
      assert.equal(shown, start + 4);
      assert.equal(producer.free.length, 3);
    }
  }
  if (firefox) {
    // Snow Jam published a frame 10.26 ms after an emptying draw. Its
    // notification still had not arrived when the refresh ran at 23.76 ms.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    for (let i = 1; i <= 3; ++i) await publish(shown + i);
    tick();
    prepare();
    tick();
    prepare();
    tick();
    const start = shown;
    const origin = stamp;
    prepare();
    stamp = origin + 10.26;
    producer.publish(new Uint8Array([start + 1, 0, 0, 255]), 1, 1, false);
    stamp = origin + 14;
    prepare();
    assert.equal(shown, start, 'Preparation alone cannot advance the display clock');
    stamp = origin + 19;
    prepare();
    assert.equal(shown, start + 1, 'Discover a silent publication before the late refresh');
    stamp = origin + 23.76;
    raf(origin + 1000 / 60);
    await deliver();
    prepare();
    assert.equal(shown, start + 1, 'Late message and refresh cannot repeat a shared slot');
    assert.equal(producer.free.length, 3);
  }
  if (firefox || hasScheduler) {
    // Snow Jam delivered a second empty refresh 11.35 ms after a late
    // draw. The producer published before its message reached this worker.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    const start = shown;
    for (let i = 1; i <= 3; ++i) await publish(i);
    for (let i = 0; i < 3; ++i) {
      tick();
      prepare();
    }
    const origin = stamp;
    stamp = origin + 16.8;
    raf(origin + 1000 / 60);
    stamp = origin + 22.57;
    await publish(4);
    assert.equal(shown, start + 4);
    prepare();
    stamp = origin + 32.6;
    prepare();
    stamp = origin + 33.92;
    raf(origin + 2000 / 60);
    stamp = origin + 39.65;
    producer.publish(new Uint8Array([5, 0, 0, 255]), 1, 1, false);
    stamp = origin + 40.8;
    prepare();
    assert.equal(shown, start + 5, 'Find the new frame even if its message is delayed');
    stamp = origin + 43.08;
    await deliver();
    stamp = origin + 51.62;
    raf(origin + 50);
    prepare();
    assert.equal(shown, start + 5, 'The delayed message must not repeat the frame');
    assert.deepEqual(pixels.slice(-5), [1, 2, 3, 4, 5]);
    assert.equal(producer.free.length, 3);
  }
  if (firefox) {
    // The refresh stamp came 2.04 ms before its callback. The first
    // publication was ready 5.92 ms after the callback. The next real
    // refresh can be too close to drain another image immediately.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    for (let i = 1; i <= 2; ++i) await publish(i);
    for (let i = 3; i <= 20; ++i) {
      await publish(i);
      tick();
      prepare();
    }
    tick();
    prepare();
    tick();
    prepare();
    const base = shown,
      origin = stamp;
    stamp = origin + 16.02;
    raf(origin + 13.98);
    stamp = origin + 21.94;
    await publish(21);
    assert.equal(shown, base + 1, 'Recover the late-delivered empty refresh');
    stamp = origin + 25;
    await publish(22);
    prepare();
    stamp = origin + 30.66;
    raf(stamp);
    assert.equal(shown, base + 1, 'An early next refresh cannot cause a burst');
    stamp = origin + 33;
    await publish(23);
    prepare();
    stamp = origin + 36;
    prepare();
    assert.equal(shown, base + 2, 'Use the next eligible backup only once');
    stamp = origin + 47;
    raf(origin + 46.68);
    prepare();
    assert.equal(shown, base + 3);
    assert.deepEqual(pixels.slice(-3), [21, 22, 23]);
    // A previous late draw put this empty refresh only 10.6 ms after
    // submission. The next upload still landed within one tick plus 1.2 ms.
    const prior = stamp;
    stamp = prior + 10.76;
    raf(prior + 10.6);
    stamp = prior + 17.86;
    await publish(24);
    assert.equal(shown, base + 4, 'Recover a short interval after a late draw');
    stamp = prior + 27.22;
    raf(prior + 26.54);
    assert.equal(shown, base + 4, 'A later callback must not repeat the recovered image');
    assert.equal(producer.free.length, 3);
  }
  if (firefox) {
    for (const [wake, recover] of [
      [17, true],
      [24.1, false],
    ]) {
      // A late draw leaves one uploaded image and a shortened backup.
      // The next real refresh is late and the spare is published at 21 ms.
      for (let i = 0; i < 3; ++i) {
        tick();
        prepare();
      }
      const base = shown;
      await publish(1);
      await publish(2);
      const lastRefresh = stamp + 1000 / 60;
      const origin = lastRefresh + 7.56;
      stamp = origin;
      raf(lastRefresh);
      assert.equal(shown, base + 1);
      stamp = origin + 0.72;
      prepare();
      stamp = origin + 8.92;
      raf(origin + 8.82);
      stamp = origin + 12.82;
      prepare();
      assert.equal(shown, base + 1, 'Preserve a full interval with a single uploaded frame');
      stamp = origin + wake;
      prepare();
      assert.equal(shown, base + 1 + Number(recover), 'Cover a late Firefox callback within the budget');
      stamp = origin + Math.max(wake + 0.05, 21.2);
      await publish(3);
      stamp = origin + 29.4;
      raf(origin + 25.76);
      prepare();
      assert.equal(shown, base + 2 + Number(recover));
      assert.deepEqual(pixels.slice(-3), [1, 2, 3]);
      tick();
      prepare();
      assert.equal(shown, base + 3);
      assert.equal(producer.free.length, 3);
    }
    // Timings from the two Snow Jam traces, relative to the last draw.
    // The third case crosses the deadline and must wait for a real refresh.
    for (const [empty, callback, upload, next, recover] of [
      [11.46, 11.64, 22.72, 28.54, true],
      [10.54, 11.24, 22.18, 27.74, true],
      [11.46, 11.64, 23.1, 28.54, false],
      [9.5, 9.7, 21.6, 26.17, false],
    ]) {
      producer.pause(true);
      await deliver();
      producer.pause(false);
      await deliver();
      for (let i = 1; i <= 3; ++i) await publish(i);
      tick();
      prepare();
      tick();
      prepare();
      const lastStamp = stamp + 1000 / 60;
      const origin = lastStamp + 1000 / 60 - empty;
      stamp = origin;
      raf(lastStamp);
      prepare();
      const base = shown;
      assert.equal(producer.free.length, 3);
      stamp = origin + callback;
      raf(origin + empty);
      stamp = origin + upload;
      await publish(4);
      assert.equal(shown, base + Number(recover), 'Respect both shortened-refresh limits');
      if (recover) {
        stamp += 1;
        await publish(5);
        prepare();
      }
      stamp = origin + next + 0.2;
      raf(origin + next);
      prepare();
      assert.equal(shown, base + 1, 'A close callback must not draw twice');
      tick();
      prepare();
      assert.equal(shown, base + (recover ? 2 : 1));
      assert.equal(producer.free.length, 3);
      if (recover) assert.deepEqual(pixels.slice(-2), [4, 5]);
    }
  }
  if (firefox && hasAsyncWait) {
    // Recalibrate the refresh clock after the uneven intervals above.
    producer.pause(true);
    await deliver();
    producer.pause(false);
    await deliver();
    for (let i = 1; i <= 3; ++i) await publish(i);
    for (let i = 0; i < 18; ++i) {
      tick();
      prepare();
      await publish(99);
    }
    for (let i = 0; i < 3; ++i) {
      tick();
      prepare();
    }
    const wakesBefore = wakes.length;
    const base = shown;
    for (let i = 1; i <= 3; ++i) await publish(i);
    tick();
    prepare();
    const origin = stamp;
    const refresh = origin + 1000 / 60;
    assert.equal(wakes.length, wakesBefore + 1, 'Arm a Firefox wake when the queue has a spare');
    assert.equal(shown, base + 1);
    assert.ok(wakeAt >= origin + 14 && wakeAt < refresh);
    stamp = wakeAt;
    wakes.pop()('timed-out');
    await Promise.resolve();
    assert.equal(shown, base + 2, 'Use the independent wake before the late timer');
    stamp = origin + 16.75;
    raf(refresh);
    prepare();
    assert.equal(shown, base + 2, 'Consume the early refresh once');
    tick();
    prepare();
    assert.equal(shown, base + 3);
    assert.deepEqual(pixels.slice(-3), [1, 2, 3]);
  }
  assert.equal(producer.replacements, 0);
  assert.deepEqual(failures, []);
  producer.close();
}
(async () => {
  await exercise(false);
  await exercise(false, false, false, true);
  await exercise(false, false, true, true);
  await exercise(true);
  await exercise(true, false, true, false, 2);
  await exercise(true, false, true, false, 2, true, false);
  await exercise(true, false, true, false, 2, false);
  await exercise(true, true, true);
  await exercise(false, true);
  await exercise(false, true, true);
  console.log(
    'PASS: full-depth startup/resume; two-frame wait; prepared-frame ownership/order; recovered slots; invalid-depth side-effect guard; Firefox, Chromium, with and without the scheduling API.'
  );
})()
  .catch((e) => {
    console.error(e);
    process.exitCode = 1;
  })
  .finally(() => fs.rmSync(temp, { recursive: true, force: true }));
