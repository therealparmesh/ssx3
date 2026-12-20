// Exercise real worker startup after the page's GPU capability check succeeds.
const fs = require('node:fs'),
  path = require('node:path'),
  os = require('node:os');
const assert = require('node:assert/strict');
const puppeteer = require(process.env.PUPPETEER_MODULE || 'puppeteer-core');
const kind = process.argv[2] || 'firefox';
assert(['chrome', 'firefox'].includes(kind));
const output = process.env.SSX3_TEST_OUTPUT || fs.mkdtempSync(path.join(os.tmpdir(), 'ssx3-gpu-startup-'));
fs.mkdirSync(output, { recursive: true });
let browser;
(async () => {
  browser = await puppeteer.launch(
    kind === 'firefox'
      ? {
          browser: 'firefox',
          executablePath: '/usr/bin/firefox',
          headless: false,
          extraPrefsFirefox: { 'dom.webgpu.enabled': true },
        }
      : {
          executablePath: '/usr/bin/chromium',
          headless: false,
          args: ['--enable-unsafe-webgpu', '--enable-features=Vulkan'],
        }
  );
  const results = [];
  // Firefox presents pixels on a separate worker. Only a canvas attached
  // to the game worker can lose its device before allocating a field queue.
  const scenarios = kind === 'chrome' ? ['running', 'attached', 'reject'] : ['running', 'reject'];
  for (const mode of scenarios) {
    const rejectDevice = mode === 'reject';
    const beforeFirst = mode === 'attached';
    const page = await browser.newPage(),
      errors = [],
      warnings = [];
    page.on('pageerror', (error) => errors.push(error.message));
    page.on('console', (message) => {
      if (message.type() === 'warn') warnings.push(message.text());
    });
    await page.evaluateOnNewDocument(
      (rejectDevice, beforeFirst) => {
        const NativeWorker = Worker;
        window.Worker = class extends NativeWorker {
          constructor(url, options) {
            const runtime =
              options?.name === 'ssx3-runtime' &&
              new URL(url, location.href).pathname.endsWith('/game-runtime-worker.js');
            let target = url;
            if (runtime) {
              const code = `
              const base = ${JSON.stringify(new URL('.', url).href)};
              const originalImport = importScripts.bind(self);
              self.importScripts = (...urls) => originalImport(...urls.map(url => new URL(url, base).href));
              let starts = 0, requests = 0, device;
              function observeThread(thread) {
                const post = thread.postMessage.bind(thread);
                thread.postMessage = (message, ...rest) => {
                  if (message && 'start_routine' in message && 'pthread_ptr' in message) ++starts;
                  return post(message, ...rest);
                };
              }
              self.Worker = class extends Worker {
                constructor(...args) { super(...args); observeThread(this); }
              };
              self.addEventListener('message', ({data}) => {
                if (data?.type === 'init') data.config.threadPorts?.forEach(observeThread);
              });
              let lostBeforeFirst = false;
              function loseDevice() {
                const notify = Module.onPresent;
                const old = device;
                let presented = 0;
                Module.onPresent = function(...args) {
                  notify.apply(this, args);
                  if (device !== old && ++presented === 60) {
                    Module.onPresent = notify;
                    self.postMessage({qaRestored: true, starts, requests, lostBeforeFirst});
                  }
                };
                old.destroy();
              }
              if (${beforeFirst}) {
                const configure = GPUCanvasContext.prototype.configure;
                GPUCanvasContext.prototype.configure = function(config) {
                  configure.apply(this, arguments);
                  if (config.device !== device || !Module.recoverSurface) return;
                  GPUCanvasContext.prototype.configure = configure;
                  queueMicrotask(() => {
                    lostBeforeFirst = !Module.surfaceFrames;
                    loseDevice();
                  });
                };
              }
              const requestDevice = GPUAdapter.prototype.requestDevice;
              GPUAdapter.prototype.requestDevice = function(...args) {
                ++requests;
                if (${rejectDevice}) return Promise.reject(new Error('Controlled runtime device rejection'));
                return requestDevice.apply(this, args).then(value => (device = value));
              };
              self.addEventListener('message', ({data}) => {
                if (data?.qaLoseSurface) loseDevice();
                if (data?.qaGpuStartup) self.postMessage({qaGpuStartupReply: data.id, starts, requests,
                  pauseReady: Module._ps2web_pause_ready?.()});
              });
              importScripts(${JSON.stringify(new URL(url, location.href).href)});`;
              target = URL.createObjectURL(new Blob([code], { type: 'application/javascript' }));
            }
            super(target, options);
            if (runtime) {
              window.qaGpuRuntime = this;
              if (beforeFirst)
                this.addEventListener('message', ({ data }) => {
                  if (data?.qaRestored) window.qaRecovered = data;
                });
            }
          }
        };
      },
      rejectDevice,
      beforeFirst
    );
    const url = new URL(process.env.SSX3_TEST_URL || 'http://127.0.0.1:8681/');
    if (!rejectDevice) url.searchParams.set('nocard', '');
    await page.goto(url.href);
    await page.waitForFunction(() => Module.failed || !document.getElementById('start').disabled, {
      timeout: 120000,
    });
    assert(!(await page.evaluate(() => Module.failed)), 'The page GPU probe must succeed');
    if (rejectDevice)
      await page.evaluate(async () => {
        const card = new Uint8Array(8650752);
        for (let i = 0; i < card.length; ++i) card[i] = (i * 17 + (i >>> 8)) & 255;
        await Module.workerRuntime.request('writeCard', [card], [card.buffer]);
      });
    await page.click('#start');
    await page.waitForFunction(
      (beforeFirst) => Module.failed || (beforeFirst ? window.qaRecovered : Module._ps2web_frames() >= 5),
      { timeout: 120000 },
      beforeFirst
    );
    // A stopped UI alone is insufficient: the old implementation subsequently
    // launched the game workers and loaded guest state behind the error screen.
    if (rejectDevice) await new Promise((resolve) => setTimeout(resolve, 5000));
    const workers = await page.evaluate(
      () =>
        new Promise((resolve, reject) => {
          const id = crypto.randomUUID(),
            worker = qaGpuRuntime;
          const timer = setTimeout(() => reject(Error('GPU startup observer timeout')), 10000);
          function reply({ data }) {
            if (data?.qaGpuStartupReply !== id) return;
            clearTimeout(timer);
            worker.removeEventListener('message', reply);
            resolve(data);
          }
          worker.addEventListener('message', reply);
          worker.postMessage({ qaGpuStartup: true, id });
        })
    );
    const state = await page.evaluate(() => ({
      frame: Module._ps2web_frames(),
      failed: !!Module.failed,
      running: Module.running,
      audio: audio?.state,
      start: document.getElementById('start').textContent,
    }));
    const observation = { rejectDevice, beforeFirst, workers, state, errors, warnings };
    results.push(observation);
    fs.writeFileSync(path.join(output, 'result.json'), JSON.stringify(results, null, 2) + '\n');
    const screenshot = rejectDevice ? 'gpu-rejected.png' : beforeFirst ? 'gpu-attached.png' : 'gpu-ready.png';
    await page.screenshot({ path: path.join(output, screenshot) });
    assert(workers.requests > 0, 'Observe the native runtime device request');
    assert.deepEqual(errors, []);
    if (rejectDevice) {
      assert.equal(workers.starts, 0, 'GPU failure must precede all native game-worker starts');
      assert.equal(workers.pauseReady, 1, 'The unmodified card must be exportable after failed startup');
      assert.equal(state.frame, 0);
      assert(state.failed && !state.running);
      assert.notEqual(state.audio, 'running');
      assert.match(state.start, /Reload/);
      const recovered = await page.evaluate(async () => {
        const card = await Module.workerRuntime.request('readCard');
        for (let i = 0; i < card.length; ++i)
          if (card[i] !== ((i * 17 + (i >>> 8)) & 255)) return { length: card.length, intact: false };
        return { length: card.length, intact: true };
      });
      observation.cardRecovery = recovered;
      assert.deepEqual(recovered, { length: 8650752, intact: true });
    } else {
      assert.equal(workers.starts, 1, 'Unexpected number of native worker starts');
      assert(!state.failed && state.running);
      if (beforeFirst) {
        const restored = await page.evaluate(() => window.qaRecovered);
        assert(restored.lostBeforeFirst, 'Destroy the first device before the frame queue exists');
        assert.equal(restored.requests, 2, 'Exactly one replacement device');
        assert.equal(restored.starts, workers.starts);
        observation.restored = restored;
        await page.close();
        continue;
      }
      await page.waitForFunction(() => Module._ps2web_frames() >= 180);
      const restored = await page.evaluate(
        () =>
          new Promise((resolve, reject) => {
            const timer = setTimeout(() => reject(Error('No presentations on replacement GPU')), 20000);
            function reply({ data }) {
              if (!data?.qaRestored) return;
              clearTimeout(timer);
              qaGpuRuntime.removeEventListener('message', reply);
              resolve(data);
            }
            qaGpuRuntime.addEventListener('message', reply);
            qaGpuRuntime.postMessage({ qaLoseSurface: true });
          })
      );
      assert.equal(restored.requests, workers.requests + 1);
      assert.equal(restored.starts, workers.starts);
      assert.equal(await page.evaluate(() => !!Module.failed), false);
      assert.deepEqual(errors, []);
      observation.restored = restored;
    }
    await page.close();
  }
  fs.writeFileSync(path.join(output, 'result.json'), JSON.stringify(results, null, 2) + '\n');
  console.log('PASS', kind, 'GPU startup, recovery and rejection');
})()
  .catch((error) => {
    fs.writeFileSync(
      path.join(output, 'failure.json'),
      JSON.stringify({ error: error.message }, null, 2) + '\n'
    );
    console.error(error);
    process.exitCode = 1;
  })
  .finally(async () => {
    await browser?.close();
  });
