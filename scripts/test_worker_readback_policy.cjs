// Boot the actual worker initialization up to Wasm setup. Polling is required
// by Firefox; Chromium's native completion path must remain untouched.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, '../web/game-runtime-worker.js'), 'utf8');
const end = source.indexOf('  self.Module = {\n    canvas:');
assert(end > 0);
const boot = source.slice(0, end) + '\n});';

async function exercise(userAgent, splitPresenter, expected, failProducer = false, assetUrls) {
  let initialize, methods, producerUrl, installs = 0, closes = 0, fatals = 0, terminated = 0;
  const scope = {
    navigator: userAgent === undefined ? undefined : { userAgent },
    URL, Float64Array, clearInterval,
    importScripts() {},
    addEventListener(name, listener) { if (name === 'message') initialize = listener; },
    ps2WorkerRuntime: {
      fields: Array(14),
      makeStatus() { return {}; },
      installHost(worker, session, handlers) {
        methods = handlers;
        return { fatal() { ++fatals; }, event() {} };
      },
    },
    ps2ReadbackProgress: {
      install() { ++installs; return { close() { ++closes; } }; },
    },
    ps2PixelProducer: {
      create(options) {
        producerUrl = String(options.url);
        if (failProducer) throw new Error('Controlled presenter failure');
        return { close() {}, pause() {} };
      },
    },
    PThread: { terminateAllThreads() { ++terminated; } },
  };
  scope.self = scope;
  vm.runInContext(boot, vm.createContext(scope));
  await initialize({ data: { type: 'init', session: 'fixture', config: {
    splitPresenter, runtimeUrl: 'https://example.test/releases/player/ps2web.js',
    assetBase: 'https://example.test/releases/player/', assetUrls,
  } } });
  assert.equal(installs, expected, `Incorrect polling setup for ${userAgent}`);
  if (failProducer) {
    assert.equal(scope.Module.failed, true);
    assert.equal(fatals, 1);
    assert.equal(closes, expected, 'A partial startup closes only an installed workaround');
  } else {
    if (splitPresenter) assert.equal(producerUrl, new URL(assetUrls?.['pixel-presenter-worker.js'] || 'pixel-presenter-worker.js', 'https://example.test/releases/player/').href);
    methods.stop();
    assert.equal(closes, expected);
    assert.equal(terminated, 1);
  }
}

(async () => {
  const cases = [
    ['Mozilla/5.0 Firefox/159.0', 1],
    ['Mozilla/5.0 Chrome/156.0 Safari/537.36', 0],
    ['Mozilla/5.0 Chromium/156.0', 0],
    ['Mozilla/5.0 Chrome/156.0 Edg/156.0', 0],
    ['Mozilla/5.0 (Linux; Android 16) Chrome/156.0 Mobile Safari/537.36', 0],
    ['Mozilla/5.0 (iPhone) CriOS/156.0 Mobile Safari/604.1', 1],
    ['Mozilla/5.0 Version/26.0 Safari/605.1', 1],
    ['', 1],
    [undefined, 1],
  ];
  for (const [agent, expected] of cases) {
    await exercise(agent, true, expected);
    await exercise(agent, false, 0);
  }
  await exercise('Chrome/156.0', true, 0, true);
  await exercise('Firefox/159.0', true, 1, true);
  const mapped = { 'pixel-presenter-worker.js': '/releases/presentation/pixel-presenter-worker.js' };
  await exercise('Chrome/156.0', true, 0, false, mapped);
  await exercise('Firefox/159.0', true, 1, false, mapped);
  console.log('PASS: 22 worker readback-policy cases; mapped/legacy presenter URLs, Chromium bypass, Firefox/WebKit preservation, direct path and partial-startup cleanup');
})().catch(error => { console.error(error); process.exitCode = 1; });
