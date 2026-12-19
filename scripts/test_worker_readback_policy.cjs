// Boot the actual worker initialization up to Wasm setup and check the
// readback progress policy for each browser and presentation mode.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, '../web/game-runtime-worker.js'), 'utf8');
async function exercise(userAgent, splitPresenter, failProducer = false, assetUrls, failDownload = false, lowLatency = false) {
  let initialize,
    methods,
    producerUrl,
    installs = 0,
    closes = 0,
    fatals = 0,
    terminated = 0;
  let imported = false,
    firstPoll,
    poll,
    delay;
  const snapshots = [];
  const firefoxPresenter = (splitPresenter || lowLatency) && /Firefox\//.test(userAgent);
  const mobileWebKit = (splitPresenter || lowLatency) && /iPhone|iPad/.test(userAgent);
  const chromium = /(?:Chrom(?:e|ium)|Edg)\//.test(userAgent);
  const shareDisplay = splitPresenter && (mobileWebKit || chromium);
  const adaptive = splitPresenter && (firefoxPresenter || shareDisplay);
  const expected = Number(splitPresenter);
  const scope = {
    navigator: userAgent === undefined ? undefined : { userAgent },
    ENV: {},
    URL,
    Float64Array,
    Response,
    WebAssembly,
    OffscreenCanvas: class {},
    GL: { offscreenCanvases: {} },
    wasmMemory: {},
    FS: { analyzePath: () => ({ exists: false }) },
    setInterval(fn, ms) {
      poll = fn;
      delay = ms;
      return 1;
    },
    clearInterval(id) {
      assert.equal(id, failDownload ? undefined : 1);
      poll = null;
    },
    importScripts(url) {
      if (!url.endsWith('/ps2web.js')) return;
      assert.equal(scope.PThread.unusedWorkers.length, 0);
      imported = true;
    },
    addEventListener(name, listener) {
      if (name === 'message') initialize = listener;
    },
    ps2WorkerRuntime: {
      fields: Array(14),
      makeStatus() {
        return {};
      },
      publishStatus(_, values) {
        snapshots.push(values[11]);
      },
      installHost(worker, session, handlers) {
        methods = handlers;
        return {
          ready() {},
          fatal() {
            ++fatals;
          },
          event() {},
        };
      },
    },
    ps2ReadbackProgress: {
      install(worker, failure, delay) {
        firstPoll = delay;
        ++installs;
        let closed = false;
        return {
          close() {
            if (closed) return;
            closed = true;
            ++closes;
          },
        };
      },
    },
    ps2PixelProducer: {
      create(options) {
        assert.equal(options.prepareTexture, shareDisplay);
        assert.equal(options.primeFrames, lowLatency ? 2 : 3);
        producerUrl = String(options.url);
        if (failProducer) throw new Error('Controlled presenter failure');
        return { frames: [], close() {}, pause() {} };
      },
    },
    PThread: {
      unusedWorkers: [],
      allocateUnusedWorker() {
        assert(imported, 'Nested workers must wait for importScripts to return');
        this.unusedWorkers.push({});
      },
      terminateAllThreads() {
        ++terminated;
      },
    },
  };
  scope.self = scope;
  vm.runInContext(source, vm.createContext(scope));
  const threadPorts = /Firefox\//.test(userAgent)
    ? Array.from({ length: splitPresenter || lowLatency ? 1 : 2 }, () => ({
        closed: false,
        close() {
          this.closed = true;
        },
      }))
    : undefined;
  await initialize({
    data: {
      type: 'init',
      session: 'fixture',
      config: {
        splitPresenter,
        lowLatency,
        threadPorts,
        noCard: true,
        runtimeUrl: 'https://example.test/releases/player/ps2web.js',
        assetBase: 'https://example.test/releases/player/',
        assetUrls,
      },
    },
  });
  assert.equal(installs, expected, `Incorrect polling setup for ${userAgent}`);
  if (expected)
    assert.equal(adaptive ? firstPoll() : firstPoll, adaptive ? 3 : 1, 'Unexpected GPU polling delay');
  if (failProducer) {
    assert.equal(scope.Module.failed, true);
    assert.equal(fatals, 1);
    assert.equal(closes, expected, 'A partial startup closes only an installed workaround');
  } else {
    if (splitPresenter)
      assert.equal(
        producerUrl,
        new URL(
          assetUrls?.['pixel-presenter-worker.js'] || 'pixel-presenter-worker.js',
          'https://example.test/releases/player/'
        ).href
      );
    assert.equal(
      scope.Module.batchRenderWakes,
      (!splitPresenter && lowLatency) || shareDisplay
    );
    assert(imported);
    scope.Module.preRun[0]();
    assert.equal(
      scope.ENV.PS2_GPU_HW_RASTER,
      /iPhone/.test(userAgent) ? '0' : undefined,
      `Unexpected raster policy for ${userAgent} (split=${splitPresenter})`
    );
    assert.equal(
      scope.ENV.PS2_GPU_SUBMIT_COMMANDS,
      mobileWebKit ? (/iPhone/.test(userAgent) ? '256' : '128') : firefoxPresenter ? '64' : undefined,
      'Unexpected split graphics command batch'
    );
    assert.equal(fatals, 0);
    assert.equal(scope.Module.inlineVU, splitPresenter || lowLatency);
    assert.equal(scope.Module.recoverSurface, !splitPresenter && lowLatency);
    assert.equal(scope.Module.surfaceLimit, lowLatency ? 2 : 3);
    assert.equal(scope.Module.shareDisplay, shareDisplay);
    assert.equal(scope.ENV.PS2_NO_VU_THREAD, splitPresenter || lowLatency ? '1' : undefined);
    assert.equal(scope.PThread.unusedWorkers.length, threadPorts?.length ?? 0);
    if (threadPorts) {
      assert.deepEqual(scope.PThread.unusedWorkers, threadPorts);
      for (const port of threadPorts) {
        port.terminate();
        assert(port.closed);
      }
    }
    const load = scope.Module.instantiateWasm;
    if (/Chrom(?:e|ium)\//.test(userAgent)) {
      const bytes = Uint8Array.of(0, 97, 115, 109, 1, 0, 0, 0);
      for (const type of ['application/wasm', 'application/octet-stream']) {
        const url = new URL(
          assetUrls?.['ps2web.wasm'] || 'ps2web.wasm',
          'https://example.test/releases/player/'
        ).href;
        const original = new Response(bytes, { headers: { 'Content-Type': type } });
        Object.defineProperty(original, 'url', { value: url });
        scope.fetch = async (requested, options) => {
          assert.equal(requested, url);
          assert.equal(options.credentials, 'same-origin');
          return original;
        };
        let streamed = false;
        scope.WebAssembly = {
          instantiate: WebAssembly.instantiate,
          instantiateStreaming(response, imports) {
            streamed = true;
            assert.equal(response.url, '');
            assert.equal(response.body, original.body);
            return WebAssembly.instantiateStreaming(response, imports);
          },
        };
        const [instance, module] = await new Promise((resolve, reject) => {
          const timer = setTimeout(() => reject(Error('Wasm load timeout')), 2000);
          load({}, (...result) => {
            clearTimeout(timer);
            resolve(result);
          });
        });
        assert.equal(streamed, type === 'application/wasm');
        assert(instance instanceof WebAssembly.Instance && module instanceof WebAssembly.Module);
      }
    } else {
      assert.equal(load, undefined);
    }
    if (failDownload) {
      scope.fetch = async () => new Response(null, { status: 403 });
      load({}, assert.fail);
      await new Promise((resolve) => setImmediate(resolve));
      assert.equal(fatals, 1);
    } else {
      for (const name of [
        'frames',
        'primitives',
        'gpu_ms',
        'idle_ms',
        'vu_interpreted',
        'pause_ready',
        'card_pending',
        'rumble',
        'audio_queued_ms',
        'audio_ring',
        'card_pending_address',
        'pause',
      ])
        scope.Module['_ps2web_' + name] = () => 0;
      await scope.Module.onRuntimeInitialized();
      if (adaptive) {
        const frames = scope.Module.blitFrames;
        scope.Module._ps2web_audio_queued_ms = () => 40;
        assert.equal(firstPoll(), 3);
        scope.Module._ps2web_audio_queued_ms = () => 39;
        assert.equal(firstPoll(), 1);
        frames.push(1, 2);
        assert.equal(firstPoll(), 3, 'Low audio must not defer polling behind queued images');
        scope.Module._ps2web_audio_queued_ms = () => 40;
        assert.equal(firstPoll(), shareDisplay ? 12 : 3);
        scope.Module._ps2web_audio_queued_ms = () => 39;
        frames.pop();
        assert.equal(firstPoll(), 1);
        scope.Module.paused = true;
        assert.equal(firstPoll(), 3);
        scope.Module.paused = false;
      }
      assert.equal(delay, splitPresenter ? 50 : 16);
      scope.Module.onPresent();
      assert.deepEqual(snapshots, splitPresenter ? [0, 1] : [0]);
      poll();
      assert.deepEqual(snapshots, [0, 1], 'No redundant sample after a release');
      poll();
      assert.deepEqual(snapshots, [0, 1, 1], 'Keep status current without releases');
      scope.Module.onPresent();
      methods.pause(true, 1);
      const before = snapshots.length;
      poll();
      assert.equal(snapshots.length, before + 1, 'A recent release cannot suppress pause acknowledgement');
    }
    methods.stop();
    assert.equal(poll, null);
    assert.equal(closes, expected);
    assert.equal(terminated, 1);
  }
}

(async () => {
  // The sibling must use the current Emscripten handler for every message.
  const received = [],
    sent = [],
    port = {
      postMessage(value) {
        sent.push(value);
      },
    };
  const helper = {
    name: 'em-pthread',
    importScripts(url) {
      assert.equal(url, 'https://example.test/ps2web.js');
      helper.onmessage = (event) => {
        received.push(event.data);
        helper.postMessage('ready');
        helper.onmessage = (next) => received.push(next.data);
      };
    },
  };
  helper.self = helper;
  vm.runInContext(source, vm.createContext(helper));
  helper.onmessage({ data: { port, runtimeUrl: 'https://example.test/ps2web.js' } });
  port.onmessage({ data: 'load' });
  port.onmessage({ data: 'run' });
  assert.deepEqual(received, ['load', 'run']);
  assert.deepEqual(sent, ['ready']);

  const cases = [
    'Mozilla/5.0 Firefox/159.0',
    'Mozilla/5.0 Chrome/156.0 Safari/537.36',
    'Mozilla/5.0 Chromium/156.0',
    'Mozilla/5.0 Chrome/156.0 Edg/156.0',
    'Mozilla/5.0 (Linux; Android 16) Chrome/156.0 Mobile Safari/537.36',
    'Mozilla/5.0 (iPhone) AppleWebKit/605.1.15 CriOS/156.0 Mobile/15E148 Safari/604.1',
    'Mozilla/5.0 (iPhone) AppleWebKit/605.1.15 FxiOS/156.0 Mobile/15E148 Safari/605.1',
    'Mozilla/5.0 (iPhone) AppleWebKit/605.1.15 Version/26.0 Mobile/15E148 Safari/605.1',
    'Mozilla/5.0 (iPad) AppleWebKit/605.1.15 Version/26.0 Mobile/15E148 Safari/605.1',
    'Mozilla/5.0 Version/26.0 Safari/605.1',
    '',
    undefined,
  ];
  for (const agent of cases) {
    await exercise(agent, true);
    await exercise(agent, false);
    await exercise(agent, false, false, undefined, false, true);
  }
  await exercise('Firefox/162.0', true, false, undefined, false, true);
  await exercise('Chrome/156.0', true, false, undefined, true);
  await exercise('Chrome/156.0', true, true);
  await exercise('Firefox/159.0', true, true);
  const mapped = {
    'ps2web.wasm': '/release/hash.wasm',
    'pixel-presenter-worker.js': '/releases/presentation/pixel-presenter-worker.js',
  };
  await exercise('Chrome/156.0', true, false, mapped);
  await exercise('Firefox/159.0', true, false, mapped);
  console.log(
    'PASS: 42 worker cases including status polling and pause acknowledgement; mapped/legacy presenter URLs, Chromium uncached Wasm streaming, MIME fallback and HTTP failures, Firefox/WebKit preservation, direct path and partial-startup cleanup'
  );
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
