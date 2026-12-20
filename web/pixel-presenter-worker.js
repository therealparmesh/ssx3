// Keep frame presentation in a small realm, isolated from the Wasm runtime's
// garbage collection. Pixel ownership uses a fixed three-slot shared pool.
'use strict';
importScripts('./frame-clock.js');
(function (scope) {
  const VERSION = 3,
    FREE = 0,
    READY = 1,
    READING = 2,
    COUNT = 3,
    WORDS = 9;
  let initialized = false,
    running = false,
    stopped = false,
    paused = false,
    failed = false,
    primeFrames = 2;
  let transport = scope;
  const send = (message) => transport.postMessage(message);
  let device, context, pipeline, sampler, texture, canvas, state, buffers, clock;
  let uploadBuffer, uploadDestination, uploadLayout, uploadSize, uploadSource;
  // Snapshot shared pixels between refreshes while keeping the slot pinned
  // until draw. Direct texture writes also avoid a staging buffer and copy.
  const firefox = /Firefox\//.test(scope.navigator?.userAgent || '');
  let directTexture, prepareUploads, wake;
  let prepared = null,
    prepareTimer = null,
    preparedUploads = 0,
    fallbackUploads = 0;
  const pending = {
    get length() {
      let count = prepared ? 1 : 0;
      if (state) for (let id = 0; id < COUNT; ++id) if (Atomics.load(state, id * WORDS) === READY) ++count;
      return count;
    },
  };
  const bufferVersions = new Uint32Array(COUNT);
  const records = Array.from({ length: COUNT }, (_, id) => ({ id }));
  function cancelPreparation() {
    if (prepareTimer !== null) clearTimeout(prepareTimer);
    prepareTimer = null;
  }
  function schedulePreparation(delay = 0) {
    if (prepareUploads && !stopped && !recovering && !paused && primed && !prepared && prepareTimer === null)
      prepareTimer = setTimeout(prepareNext, delay);
  }
  function prepareNext() {
    prepareTimer = null;
    if (stopped || recovering || paused || prepared) return;
    try {
      const frame = acquireFrame();
      if (!frame) return;
      upload(frame);
      prepared = frame;
      ++preparedUploads;
      // Only the first empty refresh can be used, with its original
      // display stamp. The next callback still obeys the spacing guard.
      const now = performance.now();
      if (missedStamp && now <= missedDeadline) submitFrame(missedStamp);
      else {
        // If upload completion already crossed the deadline, the timer
        // can be queued behind this task. Run its checks here exactly once.
        if (backup !== null && now >= backupDeadline) cancelBackup();
        armBackup(true);
      }
    } catch (error) {
      failure(error);
    }
  }
  function acquireFrame() {
    // Notifications may arrive after the display callback even when the shared
    // pixels were ready before it. Discover and pin the oldest READY generation
    // directly. Resized storage still waits for its matching buffer reference.
    for (let attempt = 0; attempt < COUNT * 2; ++attempt) {
      let id = -1,
        sequence = 0,
        order = Infinity;
      for (let slot = 0; slot < COUNT; ++slot) {
        const offset = slot * WORDS;
        if (Atomics.load(state, offset) !== READY) continue;
        const generation = Atomics.load(state, offset + 1) >>> 0;
        const position = (state[offset + 7] >>> 0) * 0x100000000 + (state[offset + 6] >>> 0);
        if (Atomics.load(state, offset) !== READY || Atomics.load(state, offset + 1) >>> 0 !== generation)
          continue;
        if (position < order) {
          id = slot;
          sequence = generation;
          order = position;
        }
      }
      if (id < 0) return null;
      const offset = id * WORDS;
      if (Atomics.compareExchange(state, offset, READY, READING) !== READY) continue;
      // Revalidate after pinning: a producer could replace the ready slot
      // between the first version read and the CAS.
      if (
        Atomics.load(state, offset + 1) >>> 0 !== sequence ||
        (state[offset + 7] >>> 0) * 0x100000000 + (state[offset + 6] >>> 0) !== order
      ) {
        Atomics.store(state, offset, READY);
        continue;
      }
      // The producer can publish into an already scanned slot, then into a
      // later slot before we pin it. Recheck the queue after pinning so that
      // such a publication cannot overtake its older image.
      let older = false;
      for (let slot = 0; slot < COUNT; ++slot) {
        if (slot === id) continue;
        const other = slot * WORDS;
        if (
          Atomics.load(state, other) === READY &&
          (state[other + 7] >>> 0) * 0x100000000 + (state[other + 6] >>> 0) < order
        ) {
          older = true;
          break;
        }
      }
      if (older) {
        Atomics.store(state, offset, READY);
        continue;
      }
      if (state[offset + 5] >>> 0 !== bufferVersions[id]) {
        Atomics.store(state, offset, READY);
        return null;
      }
      const width = state[offset + 2],
        height = state[offset + 3],
        wide = state[offset + 4];
      const start = state[offset + 8] >>> 0;
      if (
        !Number.isSafeInteger(order) ||
        order < 1 ||
        width < 1 ||
        height < 1 ||
        width > 4096 ||
        height > 4096 ||
        (wide !== 0 && wide !== 1) ||
        start % 4 ||
        start + width * height * 4 > buffers[id].byteLength
      )
        throw new Error('Invalid shared presenter frame.');
      const frame = records[id];
      frame.start = start;
      frame.sequence = sequence;
      frame.width = width;
      frame.height = height;
      frame.wide = !!wide;
      return frame;
    }
    return null;
  }
  const attachment = { view: null, loadOp: 'clear', storeOp: 'store', clearValue: [0, 0, 0, 1] };
  const passDescriptor = { colorAttachments: [attachment] };
  let format,
    textureWidth = 0,
    textureHeight = 0,
    primed = false,
    shown = 0;
  const uploadViews = new Array(COUNT),
    commands = [null],
    bundles = [null],
    releaseMessage = { type: 'release', id: 0, sequence: 0, shown: 0, refresh: 0 };
  function failure(error) {
    if (stopped) return;
    stopped = failed = true;
    running = false;
    cancelBackup();
    cancelPreparation();
    cancelRecoveryClock();
    send({ type: 'failure', error: String(error?.message || error) });
  }
  scope.addEventListener('unhandledrejection', (event) => {
    event.preventDefault();
    failure(event.reason);
  });
  scope.onmessage = (event) => {
    if (event.data?.type !== 'connect') return receive(event);
    try {
      if (initialized || transport !== scope || !(event.data.port instanceof MessagePort))
        throw new Error('Invalid presenter connection.');
      transport = event.data.port;
      transport.onmessage = receive;
      transport.start();
    } catch (error) {
      failure(error);
    }
  };
  let powerPreference,
    recovering = false,
    retried = false,
    recoveryTimeout = null;
  // Chromium can restore the canvas but permanently stop delivering this
  // worker’s animation callbacks after a GPU-process reset. Keep the original
  // request outstanding and use a clock only while that stream is silent.
  let recoveryClock = null,
    fallbackTick = 0;
  function cancelRecoveryClock() {
    if (recoveryClock !== null) clearTimeout(recoveryClock);
    recoveryClock = null;
    fallbackTick = 0;
  }
  function watchRefresh(replaced = false) {
    cancelRecoveryClock();
    if (retried && !paused && !stopped && !recovering) {
      // On replacement, release a queued image at the first safe deadline.
      // Waiting two more refreshes here can exhaust the audio reserve.
      const delay = replaced ? Math.max(0, Math.ceil(lastSubmit + interval - performance.now())) : 40;
      recoveryClock = setTimeout(recoveryTick, delay);
    }
  }
  function recoveryTick() {
    recoveryClock = null;
    if (stopped || paused || recovering) return;
    const now = performance.now();
    if (!fallbackTick) {
      cancelBackup();
      extended = false;
      coveredUntil = missedStamp = nextStamp = 0;
      clock.reset();
      fallbackTick = now;
    }
    primed ||= pending.length >= primeFrames;
    if (primed && now - lastSubmit >= 9) {
      try {
        submitFrame(now);
      } catch (error) {
        failure(error);
        return;
      }
    }
    // Advance on the original cadence without a burst after a suspension.
    fallbackTick = Math.max(fallbackTick + interval, now + 10);
    recoveryClock = setTimeout(recoveryTick, Math.max(0, Math.round(fallbackTick - performance.now())));
  }
  async function initializeGraphics() {
    const adapter = await navigator.gpu.requestAdapter({ powerPreference });
    if (stopped) return;
    if (!adapter) throw new Error('No graphics adapter is available for presentation.');
    const requestedDevice = await adapter.requestDevice();
    if (stopped) {
      requestedDevice.destroy();
      return;
    }
    if (requestedDevice === device) throw new Error('The lost GPU device was returned again.');
    device = requestedDevice;
    let lost = false;
    device.lost.then((info) => {
      lost = true;
      if (stopped || requestedDevice !== device) return;
      if (retried) {
        failure(new Error('The graphics connection was lost. ' + info.message));
        return;
      }
      restoreGraphics().catch(failure);
    });
    device.addEventListener('uncapturederror', (event) => {
      if (requestedDevice === device && !lost) failure(event.error);
    });
    context = canvas.getContext('webgpu');
    format = navigator.gpu.getPreferredCanvasFormat();
    context.configure({ device, format, alphaMode: 'opaque' });
    const shader = device.createShaderModule({
      code: `
      @group(0) @binding(0) var image: texture_2d<f32>;
      @group(0) @binding(1) var filtering: sampler;
      struct Vertex { @builtin(position) position: vec4f, @location(0) uv: vec2f };
      @vertex fn vs(@builtin(vertex_index) index: u32) -> Vertex {
        let uv = array<vec2f, 3>(vec2f(0, 0), vec2f(2, 0), vec2f(0, 2))[index];
        var out: Vertex; out.uv = uv; out.position = vec4f(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1); return out;
      }
      @fragment fn fs(vertex: Vertex) -> @location(0) vec4f {
        return textureSample(image, filtering, vertex.uv);
      }`,
    });
    pipeline = device.createRenderPipeline({
      layout: 'auto',
      vertex: { module: shader, entryPoint: 'vs' },
      fragment: { module: shader, entryPoint: 'fs', targets: [{ format }] },
      primitive: { topology: 'triangle-list' },
    });
    sampler = device.createSampler({ magFilter: 'linear', minFilter: 'linear' });
  }
  async function restoreGraphics() {
    // The canvas device is independent of the game's compute device. Keep
    // the producer port, shared pixels and single refresh loop alive.
    recovering = retried = true;
    cancelBackup();
    cancelPreparation();
    extended = false;
    missedStamp = coveredUntil = nextStamp = 0;
    clock.reset();
    context.unconfigure();
    uploadBuffer = uploadSource = uploadDestination = texture = bundles[0] = undefined;
    textureWidth = textureHeight = 0;
    recoveryTimeout = setTimeout(() => failure(new Error('Graphics recovery timed out.')), 5000);
    try {
      await initializeGraphics();
      if (stopped) return;
      // A prepared frame still owns its shared slot. Recreate its upload
      // before any draw can use the new device, even while paused.
      if (prepared) upload(prepared);
      recovering = false;
      watchRefresh(true);
      schedulePreparation();
    } finally {
      clearTimeout(recoveryTimeout);
      recoveryTimeout = null;
    }
  }
  async function receive({ data: message }) {
    try {
      if (stopped) return;
      if (message?.type === 'init') {
        if (initialized) throw new Error('Presenter already initialized.');
        initialized = true;
        if (
          message.version !== VERSION ||
          message.buffers?.length !== COUNT ||
          !(message.slotState instanceof SharedArrayBuffer) ||
          message.slotState.byteLength !== COUNT * WORDS * 4
        )
          throw new Error('Invalid presenter initialization.');
        primeFrames = message.primeFrames === undefined ? 2 : message.primeFrames;
        if (!Number.isInteger(primeFrames) || primeFrames < 2 || primeFrames > COUNT)
          throw new Error('Invalid presenter priming depth.');
        directTexture = firefox || message.prepareTexture === true;
        prepareUploads = directTexture || !!scope.scheduler?.postTask;
        if (prepareUploads && typeof Atomics.waitAsync === 'function')
          wake = new Int32Array(new SharedArrayBuffer(4));
        canvas = message.canvas;
        state = new Int32Array(message.slotState);
        buffers = message.buffers.map((buffer) => {
          if (!(buffer instanceof SharedArrayBuffer)) throw new Error('Invalid pixel storage.');
          return new Uint8Array(buffer);
        });
        clock = ps2webFrameClock();
        powerPreference = message.lowPower ? 'low-power' : 'high-performance';
        await initializeGraphics();
        if (stopped) return;
        running = true;
        requestAnimationFrame(present);
        send({ type: 'ready', version: VERSION, notifyFrames: prepareUploads, wakeOnEmpty: true });
      } else if (message?.type === 'frame' && !stopped) {
        if (
          !Number.isInteger(message.id) ||
          message.id < 0 ||
          message.id >= COUNT ||
          !Number.isInteger(message.sequence) ||
          message.sequence < 0 ||
          message.sequence > 0xffffffff ||
          !Number.isInteger(message.bufferVersion) ||
          message.bufferVersion < 0 ||
          message.bufferVersion > 0xffffffff ||
          !Number.isInteger(message.width) ||
          !Number.isInteger(message.height) ||
          message.width < 1 ||
          message.height < 1 ||
          message.width > 4096 ||
          message.height > 4096
        )
          throw new Error('Invalid presenter frame.');
        if (message.buffer !== undefined) {
          if (!(message.buffer instanceof SharedArrayBuffer))
            throw new Error('Invalid resized pixel storage.');
          if (message.width * message.height * 4 > message.buffer.byteLength)
            throw new Error('Frame exceeds its pixel storage.');
          if (message.bufferVersion > bufferVersions[message.id]) {
            buffers[message.id] = new Uint8Array(message.buffer);
            bufferVersions[message.id] = message.bufferVersion;
            uploadViews[message.id] = undefined;
          }
        }
        // The first publication after an empty refresh has a short window.
        // Its message is already a task outside the display callback.
        if (
          (missedStamp || (drained && nextStamp && performance.now() >= nextStamp)) &&
          !paused &&
          !prepared
        ) {
          cancelPreparation();
          prepareNext();
        } else {
          if (firefox && drained && !prepared) cancelPreparation();
          schedulePreparation();
        }
      } else if (message?.type === 'pause') {
        paused = !!message.value;
        clock?.reset();
        cancelBackup();
        extended = false;
        missedStamp = coveredUntil = nextStamp = 0;
        if (paused && primeFrames === COUNT) primed = false;
        if (paused) cancelPreparation();
        else schedulePreparation();
        watchRefresh();
      } else if (message?.type === 'resize') {
        const { width, height } = message;
        if (
          !Number.isInteger(width) ||
          !Number.isInteger(height) ||
          width < 1 ||
          height < 1 ||
          width > 16384 ||
          height > 16384
        )
          throw new Error('Invalid presentation size.');
        if (canvas.width !== width) canvas.width = width;
        if (canvas.height !== height) canvas.height = height;
      } else if (message?.type === 'stop') {
        stopped = true;
        running = false;
        paused = true;
        cancelRecoveryClock();
        cancelBackup();
        cancelPreparation();
        prepared = null;
        if (recoveryTimeout !== null) clearTimeout(recoveryTimeout);
        uploadBuffer?.destroy();
        texture?.destroy();
        device?.destroy();
        context?.unconfigure();
        if (transport !== scope) transport.close();
      }
    } catch (error) {
      failure(error);
    }
  }
  // Firefox can deliver a worker refresh late even with the next texture
  // uploaded. A second missing refresh needs a refill and a spare. Never
  // chain further deadlines until the display callback returns.
  const interval = 1000 / 60;
  function at60Hz() {
    return Math.abs(clock.refreshInterval() - interval) <= 0.3;
  }
  let refillDepth = COUNT,
    drained = false,
    extended = false;
  let backupDue = 0,
    backupDeadline = 0,
    backup = null,
    backupLateRefill = false,
    backupShortFirefox = false,
    missedStamp = 0,
    missedDeadline = 0,
    nextStamp = 0,
    lastSubmit = 0,
    coveredUntil = 0;
  function cancelBackup() {
    if (backup !== null) clearTimeout(backup);
    backup = null;
  }
  function retryBackup() {
    coverBackup(false, true);
  }
  function coverBackup(early = false, retry = false) {
    // The predicted refresh can arrive just before a spare is published.
    // Keep the fallback timer until the early wake can actually draw.
    if (!early) backup = null;
    if (stopped || paused || (firefox && !prepared)) return;
    // After a late backup, an uploaded image can cover one more refresh
    // after a full interval. Other consecutive backups need a refill.
    const canDrain = backupLateRefill && prepared && performance.now() >= lastSubmit + interval;
    const needed = canDrain ? 1 : coveredUntil ? refillDepth : drained && prepared ? 1 : 2;
    if (pending.length < needed) {
      if (early || !prepared || !directTexture || (firefox && !backupShortFirefox)) return;
      // A pinned upload can suppress the producer's next notification.
      // Give a spare until 22 ms on Chromium or one full refresh after a
      // shortened Firefox deadline, then use the uploaded image once.
      if (!retry) {
        const now = performance.now();
        const delay = Math.ceil(lastSubmit + (firefox ? interval : 22) - now);
        if (delay > 0) {
          backupDue = now + delay;
          backup = setTimeout(retryBackup, delay);
          return;
        }
        retry = true;
      }
      if (coveredUntil) return;
    }
    if ((coveredUntil || retry) && performance.now() - lastSubmit > 24) return;
    if (coveredUntil) extended = true;
    if (early) cancelBackup();
    try {
      coveredUntil = nextStamp + interval / 2;
      submitFrame(nextStamp);
    } catch (error) {
      failure(error);
    }
  }
  // An early draw moves the next refresh further from the last submit.
  // Keep some of that time for the browser to actually run the timer.
  // Only a queued spare can justify this advance on consecutive backups.
  const reserve = 18.5;
  function firefoxDeadline() {
    const latest = nextStamp + 0.5;
    return primeFrames === 2 && wake && !drained && latest > lastSubmit + 19.5
      ? lastSubmit + reserve
      : latest;
  }
  function armBackup(afterUpload = false) {
    const refill = !!coveredUntil;
    if (
      fallbackTick ||
      !nextStamp ||
      backup !== null ||
      (refill && (extended || (!firefox && !prepared))) ||
      (!prepared && pending.length < 2) ||
      !at60Hz()
    )
      return;
    // Firefox prepares texture writes outside display callbacks. Its
    // refresh usually arrives within half a millisecond of the timestamp.
    // Allow more delivery time on the buffered upload path.
    const lateRefill = refill && directTexture && !firefox && lastSubmit - (coveredUntil - interval / 2) >= 6;
    const deadline = firefox
      ? Math.max(firefoxDeadline(), lastSubmit + 12)
      : Math.max(nextStamp + 1.5, lastSubmit + (lateRefill ? interval : 14));
    const shortFirefoxBackup =
      firefox && !refill && (deadline < lastSubmit + interval - 2 || deadline < nextStamp);
    backupLateRefill = lateRefill;
    backupShortFirefox = shortFirefoxBackup;
    // Round Firefox's half-millisecond grace to the nearest timer tick.
    // This still targets the refresh or later without adding a second
    // half-tick of latency before the browser can submit the draw.
    backupDeadline = deadline;
    const now = performance.now();
    const remaining = deadline - now;
    const delay = Math.max(0, firefox ? Math.round(remaining) : Math.ceil(remaining));
    backupDue = now + delay;
    if (afterUpload && remaining <= 0) {
      coverBackup();
      return;
    }
    const timer = setTimeout(coverBackup, delay);
    backup = timer;
    armWake(timer, now, refill);
  }
  function armWake(timer, now, refill) {
    // A worker timeout can sit behind other browser tasks even with pixels ready.
    // Race it with a nonblocking wait at the predicted refresh. The private word
    // is never written or notified, so only the timeout can settle the wait.
    // With a two-frame queue the next spare usually arrives after the upload
    // task. Arm now, then require both the prepared image and its spare when
    // the wait settles. Full-depth Firefox keeps the stricter arming check.
    if (!wake || (firefox && (refill || (primeFrames === COUNT && pending.length < 2)))) return;
    // The callback timestamp marks refresh, not the compositor's cutoff.
    // Reserve dispatch and upload time on Firefox. The early draw still
    // requires a prepared texture, a spare and 14 ms since the last submit.
    const lead = firefox ? (primeFrames === 2 ? 8 : 0.75) : directTexture && !refill ? 2.5 : 0;
    const refresh = Math.max(nextStamp - lead, lastSubmit + 14);
    if (refresh > now) {
      const wait = Atomics.waitAsync(wake, 0, 0, refresh - now);
      if (wait.async)
        wait.value.then(() => {
          // A refresh, pause, device loss or the timer itself may have retired
          // this deadline. Only the owner can run the normal refill checks.
          if (backup !== timer) return;
          if (firefox && (!prepared || pending.length < 2)) return;
          // A prepared texture and a spare can reach the compositor
          // just before the predicted refresh, without a synchronous upload.
          if (performance.now() < nextStamp && (!directTexture || !prepared || pending.length < 2)) return;
          coverBackup(true);
        });
    }
  }
  function submitFrame(stamp) {
    const uploaded = prepared !== null;
    const frame = prepared || acquireFrame();
    prepared = null;
    missedStamp = 0;
    if (!frame) {
      // Only the first empty 60 Hz refresh can be recovered. A timer,
      // a longer stall or a different refresh rate needs a new real tick.
      if (nextStamp && !coveredUntil && at60Hz()) {
        missedStamp = stamp;
        // A late draw can shorten the interval before an empty refresh.
        // With no spare, the producer is still on the previous draw's clock.
        // Give it one normal period plus the upload allowance in that case.
        // Bound the age of the real refresh and keep its original timestamp
        // so the next callback still obeys the minimum spacing guard.
        const elapsed = stamp - lastSubmit;
        const shortened = firefox && drained && elapsed >= 9 && elapsed < interval - 2;
        const start = firefox
          ? Math.min(Math.max(performance.now(), nextStamp), stamp + 2, lastSubmit + interval)
          : stamp;
        missedDeadline = shortened ? Math.min(stamp + 12, lastSubmit + 23) : Math.max(stamp, start) + 6;
        // An early refresh timestamp can expire the six-millisecond
        // window while there is still time to submit the queued frame.
        const probeEarly = elapsed > 0 && elapsed < 12;
        if (!firefox && drained) {
          missedDeadline = Math.max(missedDeadline, lastSubmit + 24);
          const now = performance.now();
          if (now < missedDeadline) {
            // The pixels may arrive before the publication message.
            cancelPreparation();
            const delay =
              !directTexture && probeEarly
                ? Math.round(lastSubmit + interval + 1 - now)
                : Math.ceil(lastSubmit + 21 - now);
            schedulePreparation(Math.max(0, delay));
          }
        } else if (drained && probeEarly) {
          // A late draw can leave the producer less than 12 ms to produce
          // the next image. Probe once near the normal submission cadence.
          cancelPreparation();
          schedulePreparation(Math.max(0, Math.round(lastSubmit + interval + 1 - performance.now())));
        }
      }
      nextStamp = 0;
      return;
    }
    if (!uploaded) {
      upload(frame);
      if (prepareUploads) ++fallbackUploads;
    }
    draw(frame);
    ++shown;
    clock.presented(stamp);
    if (prepareUploads) {
      lastSubmit = performance.now();
      nextStamp = Math.max(stamp + interval, lastSubmit + interval - 4);
    }
    Atomics.store(state, frame.id * WORDS, FREE);
    releaseMessage.id = frame.id;
    releaseMessage.sequence = frame.sequence;
    releaseMessage.shown = shown;
    releaseMessage.refresh = clock.refreshInterval();
    send(releaseMessage);
    // Start the deadline before the upload task can be delayed. The backup
    // can still use the synchronous upload path when both tasks run late.
    if (prepareUploads) {
      const remaining = pending.length;
      drained = remaining === 0;
      // A full pool always proves a refill. Direct uploads can also prove one
      // when the pool grew from zero or one image to two after submission.
      refillDepth = directTexture && remaining < 2 ? 2 : COUNT;
      armBackup();
    }
    // An immediate scan of a just-drained queue usually finds nothing.
    // Leave one scan before the next tick in case the publication message
    // is delayed. An earlier message moves the scan to the next task.
    const scan = firefox && drained && at60Hz();
    if (scan) cancelPreparation();
    schedulePreparation(scan ? Math.max(0, Math.floor(nextStamp - performance.now() - 3)) : 0);
  }
  function onRefresh(stamp) {
    if (paused || recovering) {
      clock.reset();
      return;
    }
    primed ||= pending.length >= primeFrames;
    if (!primed || !clock.due(stamp)) return;
    // A late callback for an already submitted image still supplies
    // the display timestamp. Only submit once per nominal tick.
    const now = nextStamp ? performance.now() : 0;
    const covered =
      (coveredUntil && stamp < coveredUntil) ||
      (nextStamp && now < lastSubmit + 9 && (coveredUntil || at60Hz()));
    // A backup can land just before the next real refresh. If the
    // display phase moved forward, follow it again on the next tick
    // instead of letting the timer win every subsequent refresh.
    // A shift that puts the next refresh beyond 23 ms leaves less
    // than 2 ms for dispatch and submission. Keep the existing
    // deadline in that case and resync on a later callback.
    if (covered && coveredUntil && stamp > lastSubmit) {
      // On the two-frame path a timely callback can confirm an early
      // draw. Track the real refresh without paying the lead a second time.
      const predicted = coveredUntil - interval / 2;
      if (firefox && primeFrames === 2 && Math.abs(stamp - predicted) <= 1.6) nextStamp = stamp + interval;
      else if (stamp + interval <= lastSubmit + 23)
        nextStamp = Math.min(stamp, lastSubmit + (firefox ? 6 : 5)) + interval;
    }
    // A delayed callback can arrive just before the next deadline.
    // Use the prepared image only if a spare remains, within the
    // same 4 ms allowance as submitFrame and only once per backup.
    const catchUp =
      firefox &&
      coveredUntil &&
      covered &&
      prepared &&
      !extended &&
      now - stamp >= 10 &&
      now - lastSubmit >= 12 &&
      now - lastSubmit <= 24 &&
      now >= nextStamp - 4 &&
      at60Hz() &&
      pending.length >= 2;
    // A covered callback can turn a second-chance timer back into a
    // normal backup. Keep its place in the task queue when it still
    // targets the same Firefox refresh, within the usual rounding.
    const reuse =
      firefox &&
      covered &&
      !catchUp &&
      backup !== null &&
      at60Hz() &&
      backupDue >= nextStamp &&
      backupDue <= nextStamp + 1;
    if (!reuse && (coveredUntil || !covered)) cancelBackup();
    // A refill timer had no independent wake. Once the real callback
    // confirms that tick, keep the timer's place and restore the normal
    // wake for the next tick. Its callback still requires a spare.
    if (reuse && coveredUntil) armWake(backup, now, false);
    extended = !!catchUp;
    coveredUntil = catchUp ? nextStamp + interval / 2 : 0;
    if (catchUp) submitFrame(nextStamp);
    else if (covered) armBackup();
    else submitFrame(stamp);
  }
  function present(stamp) {
    if (stopped) return;
    if (retried) watchRefresh();
    try {
      onRefresh(stamp);
    } catch (error) {
      failure(error);
    }
    if (!stopped) requestAnimationFrame(present);
  }
  function upload(frame) {
    if (textureWidth !== frame.width || textureHeight !== frame.height) {
      uploadBuffer?.destroy();
      uploadBuffer = undefined;
      texture?.destroy();
      textureWidth = frame.width;
      textureHeight = frame.height;
      texture = device.createTexture({
        size: [textureWidth, textureHeight],
        format: 'rgba8unorm',
        usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.TEXTURE_BINDING,
      });
      uploadDestination = { texture };
      uploadLayout = { bytesPerRow: textureWidth * 4, rowsPerImage: textureHeight };
      uploadSize = { width: textureWidth, height: textureHeight, depthOrArrayLayers: 1 };
      // Buffer-to-texture copies require aligned rows. Other widths retain
      // the ordinary texture upload, with the same pixels and filtering.
      if (!directTexture && (textureWidth * 4) % 256 === 0) {
        uploadBuffer = device.createBuffer({
          size: textureWidth * textureHeight * 4,
          usage: GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST,
        });
        uploadSource = { buffer: uploadBuffer, bytesPerRow: textureWidth * 4, rowsPerImage: textureHeight };
      }
      const group = device.createBindGroup({
        layout: pipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: texture.createView() },
          { binding: 1, resource: sampler },
        ],
      });
      const encoder = device.createRenderBundleEncoder({ colorFormats: [format] });
      encoder.setPipeline(pipeline);
      encoder.setBindGroup(0, group);
      encoder.draw(3);
      bundles[0] = encoder.finish();
    }
    const bytes = textureWidth * textureHeight * 4;
    let view = uploadViews[frame.id];
    if (!view || view.byteLength !== bytes || view.byteOffset !== frame.start)
      view = uploadViews[frame.id] = buffers[frame.id].subarray(frame.start, frame.start + bytes);
    // Both upload calls snapshot the pinned shared pixels before returning.
    // Queue ordering lets the same upload buffer serve the following frame.
    if (uploadBuffer) device.queue.writeBuffer(uploadBuffer, 0, view, 0, bytes);
    else device.queue.writeTexture(uploadDestination, view, uploadLayout, uploadSize);
  }
  function draw(frame) {
    const encoder = device.createCommandEncoder();
    if (uploadBuffer) encoder.copyBufferToTexture(uploadSource, uploadDestination, uploadSize);
    attachment.view = context.getCurrentTexture().createView();
    let pass;
    try {
      pass = encoder.beginRenderPass(passDescriptor);
    } finally {
      attachment.view = null;
    }
    const across = frame.wide ? 16 : 4,
      down = frame.wide ? 9 : 3;
    const cw = canvas.width,
      ch = canvas.height;
    const scale = Math.min(cw / across, ch / down),
      width = scale * across,
      height = scale * down;
    pass.setViewport((cw - width) / 2, (ch - height) / 2, width, height, 0, 1);
    pass.executeBundles(bundles);
    pass.end();
    commands[0] = encoder.finish();
    try {
      device.queue.submit(commands);
    } finally {
      commands[0] = null;
    }
  }
  // Read-only state is useful to the browser QA observer; normal controls use
  // only the narrow init/frame/pause/resize protocol above.
  scope.ps2PixelPresenter = {
    get canvas() {
      return canvas;
    },
    get paused() {
      return paused;
    },
    get running() {
      return running && !stopped;
    },
    get failed() {
      return failed;
    },
    get preparedUploads() {
      return preparedUploads;
    },
    get fallbackUploads() {
      return fallbackUploads;
    },
    get pendingFrames() {
      return pending;
    },
    get shown() {
      return shown;
    },
    get freeSlotCount() {
      let count = 0;
      if (state) for (let id = 0; id < COUNT; ++id) if (Atomics.load(state, id * WORDS) === FREE) ++count;
      return count;
    },
  };
})(self);
