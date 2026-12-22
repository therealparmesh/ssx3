// Adapt the established DOM shell to a worker-owned game. Only read-only
// telemetry is cached; pause completion is tied to the page's latest request.
async function startWorkerPlayer(runtimeUrl) {
  const assetUrl = (file) => new URL(Module.locateFile(file, new URL('.', runtimeUrl).href), runtimeUrl);
  // Firefox can deliver a refresh to the busy renderer worker too late even
  // when two complete fields are waiting. Give the canvas its own worker.
  const splitPresenter = /Firefox\//.test(navigator.userAgent);
  Module.ENV = {};
  Module.presentCopy = false;
  Module.bufferedSurface = true;
  const [bytes, gpu] = await Promise.all([
    discSize(),
    chooseGpu(),
    Module.noCard ? Promise.resolve() : acquireCardStorage(),
  ]);
  if (Module.failed) return;
  if (Module.presentCopy || Module.noSurface)
    throw new Error(
      'This browser could not present accelerated graphics. Enable hardware acceleration, then reload.'
    );
  Module.discSize = bytes;
  Module.gpuInfo = gpu;
  Module.presentCopy = splitPresenter;
  Module.bufferedSurface = !splitPresenter;
  fitCanvas();
  const worker = new Worker(assetUrl('game-runtime-worker.js'), { name: 'ssx3-runtime' });
  const threads = [];
  function stopThreads() {
    for (const thread of threads.splice(0)) {
      thread.removeEventListener('error', threadError);
      thread.removeEventListener('messageerror', threadError);
      thread.terminate();
    }
  }
  function threadError(event) {
    event.preventDefault?.();
    cardPersistenceBlocked = true;
    bridge.close();
    failPlayer(
      'The game thread stopped. Reload to return to your last stored save.',
      new Error(event.message || 'Thread failure')
    );
  }
  let presenter = null,
    presenterChannel = null;
  function stopPresenter() {
    if (presenter) {
      presenter.removeEventListener('error', presenterError);
      presenter.removeEventListener('messageerror', presenterError);
      presenter.terminate();
      presenter = null;
    }
    presenterChannel?.port1.close();
    presenterChannel?.port2.close();
    presenterChannel = null;
  }
  let cardWriter = null,
    cardWriterBusy = false;
  function stopCardWriter() {
    if (cardWriter) {
      cardWriter.onmessage = cardWriter.onerror = cardWriter.onmessageerror = null;
      cardWriter.terminate();
      cardWriter = null;
    }
    cardWriterBusy = false;
  }
  function presenterError(event) {
    event.preventDefault?.();
    const message = event.message || 'The presentation worker stopped.';
    stopPresenter();
    // Preserve the game worker's filesystem for export after a renderer crash.
    // Before readiness the game has not started or modified its stored card.
    if (bridge.phase === 'ready') bridge.notify('presentationFailed', [message]);
    else {
      cardPersistenceBlocked = true;
      bridge.close();
      failPlayer('The display could not start. Reload to try again.', new Error(message));
    }
  }
  let pauseSequence = 0,
    audioRing = 0,
    cardPendingAddress = 0,
    handledCardGeneration = 0;
  const bridge = (Module.workerRuntime = ps2WorkerRuntime.createBridge(worker, {
    onFatal: (error) => {
      stopThreads();
      stopPresenter();
      // A terminated worker has lost its filesystem. Keep the stored card and
      // allow recovery instead of waiting forever for an unavailable writer.
      cardPersistenceBlocked = true;
      failPlayer('The game worker stopped. Reload to return to your last stored save.', error);
    },
    onEvent(name, value) {
      if (name === 'card-saved') {
        handledCardGeneration = value.generation;
        Module.ps2CardSaved();
      } else if (name === 'card-save-failed') Module.ps2CardSaveFailed();
      else if (name === 'runtime-failed') {
        stopPresenter();
        failPlayer('The player could not continue. Export your memory card, then reload.', value);
      } else if (name === 'status') Module.setStatus(value);
      else if (name === 'log') Module.print(value);
    },
  }));
  const closeBridge = bridge.close.bind(bridge);
  bridge.close = (...args) => {
    stopCardWriter();
    stopThreads();
    stopPresenter();
    closeBridge(...args);
  };
  if (splitPresenter) {
    try {
      // Chromium requires the display worker to be created by a window for
      // worker animation callbacks. Transfer only a port to the game owner.
      presenterChannel = new MessageChannel();
      presenter = new Worker(assetUrl('pixel-presenter-worker.js'), { name: 'ssx3-presenter' });
      presenter.addEventListener('error', presenterError);
      presenter.addEventListener('messageerror', presenterError);
      presenter.postMessage({ type: 'connect', port: presenterChannel.port2 }, [presenterChannel.port2]);
    } catch (error) {
      bridge.close();
      throw error;
    }
  }
  const pauseArgs = [0, 0];
  const resizeArgs = [0, 0];
  Module._ps2web_pause = (value) => {
    pauseArgs[0] = value;
    pauseArgs[1] = ++pauseSequence;
    return bridge.notify('pause', pauseArgs);
  };
  Module._ps2web_pause_ready = () =>
    bridge.status('pauseSequence') === pauseSequence && bridge.status('pauseReady');
  Module._ps2web_card_pending = () => {
    if (bridge.phase !== 'ready') return false;
    const pending = cardPendingAddress
      ? Atomics.load(bridge.heap(), cardPendingAddress)
      : bridge.status('cardPending');
    return !!pending || bridge.cardGeneration() !== handledCardGeneration;
  };
  Module._ps2web_resize = (width, height) => {
    resizeArgs[0] = width;
    resizeArgs[1] = height;
    return bridge.notify('resize', resizeArgs);
  };
  Module._ps2web_rumble = (port) => bridge.status(port ? 'rumble1' : 'rumble0');
  Module._ps2web_frames = () => bridge.status('frames');
  Module._ps2web_primitives = () => bridge.status('primitives');
  Module._ps2web_gpu_ms = () => bridge.status('gpuMs');
  const idleFields = ['eeIdleMs', 'renderIdleMs', 'vuIdleMs'];
  Module._ps2web_idle_ms = (which) => bridge.status(idleFields[which]);
  Module._ps2web_vu_interpreted = () => bridge.status('vuInterpreted');
  Module._ps2web_audio_ring = () => audioRing;
  let cachedAudioBuffer = null,
    cachedAudioRingView = null;
  Module._ps2web_audio_queued_ms = () => {
    if (!audioRing || bridge.phase !== 'ready') return 0;
    const buffer = bridge.heap().buffer;
    if (cachedAudioBuffer !== buffer) {
      cachedAudioBuffer = buffer;
      cachedAudioRingView = new Int32Array(buffer, audioRing, 4);
    }
    const ring = cachedAudioRingView;
    // Read the consumer first, matching the native observer. A preempted
    // page must not subtract a new read counter from an old write counter.
    const read = Atomics.load(ring, 1),
      write = Atomics.load(ring, 0);
    return Math.min((write - read) >>> 0, ring[2]) / 48;
  };
  Object.defineProperty(Module, 'HEAPU8', { get: () => bridge.heap() });
  Module.callMain = () => bridge.request('start');
  // IndexedDB serializes the entire 8 MiB card synchronously inside put().
  // Reuse one sibling writer for live saves so that neither rendering nor
  // input pays worker startup or blocks on that work. flushCard serializes
  // revisions through commit.
  async function syncCard() {
    const snapshot = await bridge.request('syncCard', [true]);
    if (!snapshot) return;
    const reuse = !cardWriterBusy;
    let writer = reuse ? cardWriter : null;
    let created = false;
    if (!writer) {
      try {
        writer = new Worker(assetUrl('game-runtime-worker.js'), { name: 'ssx3-card' });
        created = true;
      } catch {
        // Nothing has been submitted. The original IDBFS path is still safe.
        return bridge.request('syncCard');
      }
      if (reuse) cardWriter = writer;
    }
    if (reuse) cardWriterBusy = true;
    let timer,
      broken = false;
    try {
      await new Promise((resolve, reject) => {
        timer = setTimeout(() => {
          broken = true;
          reject(new Error('Memory-card storage timed out'));
        }, 10000);
        writer.onmessage = ({ data }) => (data === null ? resolve() : reject(new Error(String(data))));
        writer.onerror = writer.onmessageerror = (event) => {
          event.preventDefault?.();
          broken = true;
          reject(new Error(event.message || 'Memory-card writer failed'));
        };
        writer.postMessage(snapshot, [snapshot.entry.contents.buffer]);
      });
    } finally {
      clearTimeout(timer);
      writer.onmessage = writer.onerror = writer.onmessageerror = null;
      if (reuse) {
        cardWriterBusy = false;
        if (broken && cardWriter === writer) stopCardWriter();
      } else if (created) writer.terminate();
    }
  }
  Module.cardFS = {
    analyzePath: async () => ({ exists: await bridge.request('cardExists') }),
    readFile: () => bridge.request('readCard'),
    writeFile: (path, bytes) => bridge.request('writeCard', [bytes]),
    unlink: () => bridge.request('removeCard'),
    syncfs: (populate, callback) => syncCard().then(() => callback(null), callback),
  };
  try {
    const offscreen = canvas.transferControlToOffscreen();
    Module.offscreenTransferred = true;
    Module.workerCanvasWidth = canvas.width;
    Module.workerCanvasHeight = canvas.height;
    const transfer = presenterChannel ? [offscreen, presenterChannel.port1] : [offscreen];
    let threadPorts;
    // Firefox can block the owner worker in a nested Worker constructor.
    // Start its helper as a sibling instead, before handing over the canvas.
    if (splitPresenter) {
      threadPorts = [];
      const thread = new Worker(assetUrl('game-runtime-worker.js'), { name: 'em-pthread' });
      threads.push(thread);
      thread.addEventListener('error', threadError);
      thread.addEventListener('messageerror', threadError);
      const { port1, port2 } = new MessageChannel();
      thread.postMessage({ runtimeUrl: runtimeUrl.href, port: port2 }, [port2]);
      threadPorts.push(port1);
      transfer.push(port1);
    }
    bridge.start(
      {
        canvas: offscreen,
        runtimeUrl: runtimeUrl.href,
        threadPorts,
        splitPresenter,
        presenterPort: presenterChannel?.port1,
        assetBase: new URL(globalThis.SSX3_ASSET_BASE || '.', runtimeUrl).href,
        assetUrls: globalThis.SSX3_ASSET_URLS || null,
        arguments: Module.arguments,
        discUrl: new URL(Module.discUrl, document.baseURI).href,
        discSize: bytes,
        stateUrl: Module.stateUrl ? new URL(Module.stateUrl, document.baseURI).href : null,
        fastBoot: Module.fastBoot,
        fullEffects: Module.fullEffects,
        noCard: Module.noCard,
        cardStorageOwned,
        scale,
        debug: params.has('debug'),
        stagedUploads: Module.stagedUploads,
        lowPower: Module.ENV.PS2_GPU_LOW_POWER === '1',
      },
      transfer
    );
    const metadata = await bridge.ready;
    const address = metadata.cardPendingAddress;
    if (!Number.isInteger(address) || address <= 0 || address >= bridge.heap().byteLength)
      throw new Error('The game worker returned an invalid memory-card status address.');
    const padInput = metadata.padInput;
    if (
      !Number.isInteger(padInput) ||
      padInput <= 0 ||
      padInput % 4 ||
      padInput + 56 > bridge.heap().byteLength
    )
      throw new Error('The game worker returned an invalid controller input address.');
    Module._ps2web_pad_input = () => padInput;
    audioRing = metadata.audioRing;
    cardPendingAddress = address;
  } catch (error) {
    cardPersistenceBlocked = true;
    bridge.close();
    throw error;
  }
  // A resize posted during startup may precede the ready handshake. Apply the
  // latest dimensions once the owner can accept commands.
  Module._ps2web_resize(Module.workerCanvasWidth, Module.workerCanvasHeight);
  statusEl.textContent = params.has('debug') ? 'Ready, ' + gpu : 'Ready to play';
  Module.onRuntimeInitialized();
}
