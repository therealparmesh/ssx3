const assert = require('node:assert/strict'),
  fs = require('node:fs'),
  vm = require('node:vm'),
  path = require('node:path');
const source = fs.readFileSync(path.join(__dirname, '../web/game-runtime-client.js'), 'utf8');
const shell = fs.readFileSync(path.join(__dirname, '../web/shell.html'), 'utf8');
const publisher = shell.slice(shell.indexOf('let padWords;'), shell.indexOf('const keys = new Set();'));
async function exercise(userAgent, query, expectedSplit, failureMode, assetUrls) {
  const calls = [],
    status = { pauseSequence: 0, pauseReady: 0 },
    heap = new Uint8Array(new SharedArrayBuffer(256));
  const ring = new Int32Array(heap.buffer, 32, 4);
  ring[0] = 4800;
  ring[1] = 2400;
  ring[2] = 16384;
  let resolveReady,
    rejectReady,
    transferred = 0,
    initialized = 0,
    cardGeneration = 0,
    onEvent,
    onFatal,
    savedEvents = 0,
    failures = 0;
  const ready = new Promise((resolve, reject) => {
    resolveReady = resolve;
    rejectReady = reject;
  });
  ready.catch(() => {});
  const bridge = {
    phase: 'connecting',
    ready,
    cardGeneration: () => (bridge.phase === 'ready' ? cardGeneration : 0),
    heap: () => heap,
    status: (name) => status[name] || 0,
    close() {
      this.phase = 'closed';
      rejectReady(new Error('Worker closed'));
    },
    start(config, transfer) {
      calls.push(['init', config, transfer]);
      if (failureMode === 'early') {
        workers[1].emit('error', { message: 'Early failure', preventDefault() {} });
        return;
      }
      this.phase = 'ready';
      resolveReady({
        audioRing: 32,
        cardPendingAddress: failureMode === 'metadata' ? -1 : 64,
        padInput: failureMode === 'truncated' ? 204 : failureMode === 'unaligned' ? 103 : 128,
      });
    },
    notify(method, args) {
      calls.push([method, ...args]);
      return true;
    },
    request(method, args = []) {
      calls.push([method, ...args]);
      return Promise.resolve(method === 'cardExists' ? true : undefined);
    },
  };
  const Module = {
    arguments: ['/game/core.elf'],
    discUrl: 'disc.iso',
    noCard: false,
    locateFile: (file, prefix) => assetUrls?.[file] || prefix + file,
    onRuntimeInitialized() {
      ++initialized;
    },
    print() {},
    setStatus() {},
    onPresent() {},
    onFrame() {},
    ps2CardSaved() {
      ++savedEvents;
    },
    ps2CardSaveFailed() {},
  };
  const canvas = {
    width: 1280,
    height: 760,
    transferControlToOffscreen() {
      if (failureMode === 'canvas') throw new Error('Canvas transfer failed');
      ++transferred;
      return { offscreen: true };
    },
  };
  const workers = [],
    ports = [];
  class Worker {
    constructor(url, options) {
      this.name = options.name;
      if (failureMode === 'constructor' && this.name === 'ssx3-presenter')
        throw new Error('Presenter constructor failed');
      if (this.name === 'em-pthread' && failureMode === 'first-helper')
        throw new Error('Thread constructor failed');
      this.url = String(url);
      this.listeners = new Map();
      this.messages = [];
      this.terminated = 0;
      workers.push(this);
    }
    addEventListener(type, listener) {
      this.listeners.set(type, listener);
    }
    removeEventListener(type) {
      this.listeners.delete(type);
    }
    postMessage(message, transfer) {
      this.messages.push({ message, transfer });
    }
    terminate() {
      ++this.terminated;
    }
    emit(type, event) {
      this.listeners.get(type)?.(event);
    }
  }
  class MessageChannel {
    constructor() {
      this.port1 = {
        closed: 0,
        close() {
          ++this.closed;
        },
      };
      this.port2 = {
        closed: 0,
        close() {
          ++this.closed;
        },
      };
      ports.push(this);
    }
  }
  let afterAudioLoad = null;
  const clientAtomics = Object.create(Atomics);
  clientAtomics.load = (array, index) => {
    const value = Atomics.load(array, index);
    if (afterAudioLoad) {
      const advance = afterAudioLoad;
      afterAudioLoad = null;
      advance();
    }
    return value;
  };
  const context = vm.createContext({
    Module,
    canvas,
    setTimeout,
    clearTimeout,
    URL,
    Uint8Array,
    Int32Array,
    Atomics: clientAtomics,
    MessageChannel,
    SSX3_ASSET_URLS: assetUrls,
    Worker,
    ps2WorkerRuntime: {
      createBridge: (worker, options) => {
        onEvent = options.onEvent;
        onFatal = options.onFatal;
        return bridge;
      },
    },
    navigator: { userAgent },
    document: { baseURI: 'http://localhost/game/' },
    discSize: async () => 4096,
    chooseGpu: async () => 'GPU test',
    acquireCardStorage: async () => {},
    cardStorageOwned: true,
    cardPersistenceBlocked: false,
    fitCanvas() {},
    scale: '1',
    params: new URLSearchParams(query),
    statusEl: {},
    failPlayer() {
      ++failures;
    },
  });
  vm.runInContext(source, context);
  vm.runInContext(publisher + '\nModule._ps2web_pad = publishPad;', context);
  const operation = vm.runInContext("startWorkerPlayer(new URL('http://localhost/game/ps2web.js'))", context);
  if (failureMode && failureMode !== 'thread') {
    await assert.rejects(operation);
    assert.equal(bridge.phase, 'closed');
    assert.equal(initialized, 0);
    for (const worker of workers.slice(1)) assert.equal(worker.terminated, 1);
    if (expectedSplit) {
      assert.equal(ports[0].port1.closed, 1);
      assert.equal(ports[0].port2.closed, 1);
    }
    if (failureMode === 'metadata') assert.equal(Module._ps2web_card_pending(), false);
    return;
  }
  await operation;
  assert.equal(
    workers[0].url,
    new URL(assetUrls?.['game-runtime-worker.js'] || 'game-runtime-worker.js', 'http://localhost/game/').href
  );
  assert.equal(calls[0][1].assetUrls, assetUrls || null);
  assert.equal(transferred, 1);
  assert.equal(initialized, 1);
  const helpers = workers.filter((w) => w.name === 'em-pthread');
  assert.equal(helpers.length, userAgent.startsWith('Firefox/') ? 1 : 0);
  assert.equal(workers.length, (expectedSplit ? 2 : 1) + helpers.length);
  for (const [i, thread] of helpers.entries()) {
    const channel = ports[i + Number(expectedSplit)];
    assert.equal(thread.url, workers[0].url);
    assert.equal(thread.messages[0].message.port, channel.port2);
    assert.equal(thread.messages[0].transfer[0], channel.port2);
    assert.equal(thread.messages[0].message.runtimeUrl, 'http://localhost/game/ps2web.js');
    assert.equal(calls[0][1].threadPorts[i], channel.port1);
    assert(calls[0][2].includes(channel.port1));
  }
  if (failureMode === 'thread') {
    helpers[0].emit('error', { message: 'Thread failed', preventDefault() {} });
    assert.equal(failures, 1);
    assert.equal(bridge.phase, 'closed');
    assert(context.cardPersistenceBlocked);
    assert(helpers.every((w) => w.terminated === 1));
    return;
  }
  if (expectedSplit) {
    assert.match(workers[1].url, /pixel-presenter-worker.js$/);
    assert.equal(
      workers[1].url,
      new URL(
        assetUrls?.['pixel-presenter-worker.js'] || 'pixel-presenter-worker.js',
        'http://localhost/game/'
      ).href
    );
    assert.equal(workers[1].messages[0].message.port, ports[0].port2);
    assert.equal(calls[0][1].presenterPort, ports[0].port1);
    assert.equal(calls[0][2][1], ports[0].port1);
    // Renderer errors keep the game filesystem alive for card recovery.
    workers[1].emit('error', { message: 'Renderer failed', preventDefault() {} });
    assert.equal(bridge.phase, 'ready');
    assert(calls.some((call) => call[0] === 'presentationFailed'));
    assert.equal(workers[1].terminated, 1);
  }
  assert.equal(Module.HEAPU8, heap);
  assert.equal(Module._ps2web_audio_queued_ms(), 50);
  assert.equal(!!Module._ps2web_card_pending(), false);
  Atomics.store(heap, 64, 1);
  assert.equal(
    Module._ps2web_card_pending(),
    true,
    'A native write must be visible before the next telemetry tick'
  );
  Atomics.store(heap, 64, 0);
  cardGeneration = 2;
  assert.equal(
    !!Module._ps2web_card_pending(),
    true,
    'Queued native save notifications must prevent an unguarded unload'
  );
  onEvent('card-saved', { generation: 1 });
  assert.equal(
    !!Module._ps2web_card_pending(),
    true,
    'Handling one save must not conceal a later queued save'
  );
  onEvent('card-saved', { generation: 2 });
  assert.equal(!!Module._ps2web_card_pending(), false);
  assert.equal(savedEvents, 2);
  ring[0] = 32;
  ring[1] = -16;
  assert.equal(Module._ps2web_audio_queued_ms(), 1, 'Audio counters retain uint32 wrap semantics');
  for (const [read, write, nextRead, nextWrite, maxFrames] of [
    [2900, 3000, 3100, 3200, 300],
    [0xffffff00, 0xffffff64, 0x9c, 0x100, 512],
    [100, 200, 49900, 50000, 16384],
  ]) {
    ring[0] = write;
    ring[1] = read;
    // The producer and worklet both progress while this observer is stopped
    // between its counter reads. All real queues in this schedule hold 100 frames.
    afterAudioLoad = () => {
      Atomics.store(ring, 0, nextWrite);
      Atomics.store(ring, 1, nextRead);
    };
    const ms = Module._ps2web_audio_queued_ms();
    assert(ms >= 0 && ms <= maxFrames / 48, 'A preempted observer must report a bounded audio queue');
    assert.equal(afterAudioLoad, null, 'Concurrent advancement actually exercised');
  }
  Module._ps2web_pause(1);
  status.pauseSequence = 1;
  status.pauseReady = 1;
  assert.equal(Module._ps2web_pause_ready(), 1);
  const inputs = new Int32Array(heap.buffer, 128, 14);
  inputs[0] = -2;
  Module._ps2web_pad(0, 0x4100, 128, 0, 255, 64, true, [-1, -1, -103, -1]);
  assert.deepEqual([...inputs.slice(0, 7)], [0, 0x14100, 0x8040ff, -1, -1, -103, -1]);
  Module._ps2web_pad(1, 0, 128, 128, 128, 128, false, [-1, -1, -1, -1]);
  assert.equal(inputs[1], 0x14100);
  assert.deepEqual([...inputs.slice(7)], [2, 0, 0x80808080 | 0, -1, -1, -1, -1]);
  Module._ps2web_pause(0);
  Module._ps2web_pause(1);
  assert.equal(Module._ps2web_pause_ready(), false, 'A new pause cannot reuse an old acknowledgement');
  status.pauseSequence = 2;
  assert.equal(Module._ps2web_pause_ready(), false);
  status.pauseSequence = 3;
  status.pauseReady = 0;
  assert.equal(Module._ps2web_pause_ready(), 0);
  status.pauseReady = 1;
  assert.equal(Module._ps2web_pause_ready(), 1);
  assert.deepEqual(
    calls.filter((c) => ['pad', 'connected', 'pressure', 'pause'].includes(c[0])).map((c) => c[0]),
    ['pause', 'pause', 'pause']
  );
  assert.equal((await Module.cardFS.analyzePath()).exists, true);
  let syncResult = 'unset';
  await Module.cardFS.syncfs(false, (error) => {
    syncResult = error;
  });
  assert.equal(syncResult, null);
  assert.equal(
    workers.some((thread) => thread.name === 'ssx3-card'),
    false
  );
  const request = bridge.request;
  bridge.request = (method, args) =>
    method === 'syncCard' && args?.[0]
      ? Promise.resolve({ entry: { contents: Uint8Array.of(9, 2, 5) } })
      : request(method, args);
  let cardWriter;
  for (const failure of [null, 'Quota exceeded', 'Worker stopped']) {
    let acknowledgement = 'pending';
    const saved = Module.cardFS.syncfs(false, (error) => {
      acknowledgement = error?.message || null;
    });
    await new Promise(setImmediate);
    const writer = workers.at(-1);
    assert.equal(writer.name, 'ssx3-card');
    assert.equal(writer.url, workers[0].url);
    if (cardWriter) assert.equal(writer, cardWriter, 'Healthy card writer must be reused');
    else cardWriter = writer;
    const { message, transfer } = writer.messages.at(-1);
    assert.equal(transfer[0], message.entry.contents.buffer);
    assert.equal(acknowledgement, 'pending');
    if (failure === 'Worker stopped') writer.onerror({ message: failure });
    else writer.onmessage({ data: failure });
    await saved;
    assert.equal(acknowledgement, failure);
    assert.equal(writer.terminated, failure === 'Worker stopped' ? 1 : 0);
  }
  assert.equal(workers.filter((thread) => thread.name === 'ssx3-card').length, 1);
  // A live healthy writer must be terminated cleanly when the bridge closes.
  let liveAck = 'pending';
  const liveSave = Module.cardFS.syncfs(false, (error) => {
    liveAck = error?.message || null;
  });
  await new Promise(setImmediate);
  const liveWriter = workers.at(-1);
  assert.notEqual(liveWriter, cardWriter, 'A failed writer must be replaced on the next save');
  assert.equal(liveWriter.name, 'ssx3-card');
  liveWriter.onmessage({ data: null });
  await liveSave;
  assert.equal(liveAck, null);
  assert.equal(liveWriter.terminated, 0);
  bridge.request = request;
  bridge.phase = 'failed';
  onFatal(new Error('Worker crashed'));
  assert.equal(
    context.cardPersistenceBlocked,
    true,
    'A lost worker filesystem must allow reload from the stored card'
  );
  assert.equal(Module._ps2web_card_pending(), false, 'A cleared bridge cannot leave a phantom save pending');
  assert.equal(failures, 1);
  bridge.close();
  bridge.close();
  assert.equal(liveWriter.terminated, 1, 'Card writer cleanup must be idempotent');
  assert(helpers.every((w) => w.terminated === 1));
  if (expectedSplit) assert.equal(workers[1].terminated, 1, 'Presenter cleanup must be idempotent');
  bridge.phase = 'closed';
  assert.equal(Module._ps2web_audio_queued_ms(), 0);
  const config = calls[0][1];
  assert.equal(config.splitPresenter, expectedSplit);
  assert.equal(config.discUrl, 'http://localhost/game/disc.iso');
  assert.equal(config.cardStorageOwned, true);
}
(async () => {
  for (const [userAgent, query, split] of [
    ['Firefox/158', '', true],
    ['Chrome/156', '', false],
    ['Firefox/158', 'presenter=direct', true],
    ['Chrome/156', 'presenter=direct', false],
    ['Chrome/156', 'presenter=pixels', false],
    ['Mozilla/5.0 (iPhone) AppleWebKit/605.1.15 FxiOS/156.0 Mobile/15E148', '', false],
    ['Firefox/158', 'presenter=gpu', true],
    ['Chrome/156', 'presenter=gpu', false],
    ['Mozilla/5.0 (iPhone) AppleWebKit/605.1.15 FxiOS/156.0 Mobile/15E148', 'presenter=gpu', false],
  ])
    await exercise(userAgent, query, split);
  for (const failure of ['constructor', 'canvas', 'metadata', 'truncated', 'unaligned', 'early'])
    await exercise('Firefox/159', '', true, failure);
  await exercise('Firefox/159', '', true, 'first-helper');
  await exercise('Firefox/159', '', true, 'thread');
  const urls = {
    'game-runtime-worker.js': '/releases/runtime/game-runtime-worker.js',
    'pixel-presenter-worker.js': '/releases/presentation/pixel-presenter-worker.js',
    'ps2web.wasm': '/releases/wasm/ps2web.wasm',
    'ps2web.data': '/releases/data/ps2web.data',
  };
  await exercise('Chrome/156', '', false, undefined, urls);
  await exercise('Firefox/159', '', true, undefined, urls);
  console.log(
    'PASS: mapped/legacy worker URLs, renderer selection, worker-crash recovery, pause generations, input ordering, shared audio counters and card dispatch'
  );
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
