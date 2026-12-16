// Exercise the actual EM_JS network bridge without downloading a game image.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, '../host/web.cpp'), 'utf8');
const start = source.indexOf('EM_JS(void, ps2web_fetch,');
const bodyStart = source.indexOf('{\n', start) + 1;
const body = source.slice(bodyStart, source.indexOf('\n});', bodyStart));

// A failed player still needs outstanding reads to settle before its EE thread
// can acknowledge pause. Only teardown makes a queued Wasm entry unsafe.
const dispatchStart = source.indexOf('void dispatch_fetch(Slot &slot) {');
assert.ok(dispatchStart >= 0, 'Missing queued disc dispatch');
const dispatchMatch = source.slice(dispatchStart).match(/MAIN_THREAD_ASYNC_EM_ASM\(\{([\s\S]*?)\n {4}\},/);
assert.ok(dispatchMatch, 'Missing main-thread disc dispatch body');
for (const failed of [false, true]) {
  for (const stoppedForReload of [false, true]) {
    const calls = [];
    const Module = { failed, stoppedForReload };
    Object.defineProperty(Module, '_ps2web_start_fetch', {
      get() {
        assert.equal(stoppedForReload, false, 'A queued task entered a torn-down runtime');
        return (slot) => calls.push(slot);
      },
    });
    vm.runInNewContext(dispatchMatch[1], { Module, $0: 17 });
    assert.deepEqual(
      calls,
      stoppedForReload ? [] : [17],
      `Queued fetch must settle before failure pause (failed=${failed}, stopped=${stoppedForReload})`
    );
  }
}

async function check({
  steps = [{}],
  expectedRequests = 1,
  ok = true,
  failed = false,
  stopped = false,
  stopDuringBackoff = false,
  warnings = ok ? 0 : 1,
  expectedDelay,
  size = 16,
} = {}) {
  const heap = new SharedArrayBuffer(1024),
    HEAP32 = new Int32Array(heap),
    HEAPU8 = new Uint8Array(heap);
  HEAP32[0] = 2;
  HEAP32[1] = 1;
  const requests = [],
    delays = [],
    timers = new Set(),
    notices = [];
  const Module = { failed, stoppedForReload: stopped };
  const staging = [];
  let cancelled = 0,
    read = 0,
    done;
  const finished = new Promise((resolve) => {
    done = resolve;
  });
  const context = vm.createContext({
    Uint8Array: class extends Uint8Array {
      constructor(size) {
        super(size);
        staging.push(size);
      }
    },
    HEAP32,
    HEAPU8,
    Module,
    UTF8ToString: () => 'https://game.example/game-data',
    Atomics: { load: Atomics.load, add: Atomics.add, store: Atomics.store, notify: () => done() },
    console: { warn: (...args) => notices.push(String(args[0])) },
    AbortController,
    setTimeout(callback, ms) {
      delays.push(ms);
      const timer = setTimeout(
        () => {
          timers.delete(timer);
          if (ms !== 15000 && stopDuringBackoff) Module.stoppedForReload = true;
          callback();
        },
        ms === 15000 ? 10 : 1
      );
      timers.add(timer);
      return timer;
    },
    clearTimeout(timer) {
      timers.delete(timer);
      clearTimeout(timer);
    },
    fetch: async (url, options) => {
      assert.equal(HEAP32[0], 2, 'A retry must retain loading-slot ownership');
      const step = steps[Math.min(requests.length, steps.length - 1)];
      requests.push({ url, options, attempt: HEAP32[1] });
      if (step.hang)
        return new Promise((resolve, reject) =>
          options.signal.addEventListener('abort', () => reject(Error('header timeout')), { once: true })
        );
      if (step.reject) throw Error('connection lost');
      const status = step.status ?? 206,
        range = step.range ?? 'bytes 1000-' + (999 + size) + '/4096';
      const headers = new Headers({ 'Content-Range': range });
      if (step.retryAfter) headers.set('Retry-After', step.retryAfter);
      let cursor = 0;
      const chunks = step.chunks || [
        Array.from({ length: 8 }, (_, i) => i + 1),
        Array.from({ length: 8 }, (_, i) => i + 9),
      ];
      const body = new ReadableStream(
        {
          start(controller) {
            options.signal.addEventListener('abort', () => controller.error(Error('body timeout')), {
              once: true,
            });
          },
          pull(controller) {
            ++read;
            if (step.bodyHang) return;
            if (cursor < chunks.length) controller.enqueue(Uint8Array.from(chunks[cursor++]));
            else controller.close();
          },
          cancel() {
            ++cancelled;
          },
        },
        { highWaterMark: 0 }
      );
      return {
        status,
        headers,
        body,
        arrayBuffer() {
          throw Error('Unbounded arrayBuffer must never be used');
        },
      };
    },
  });
  vm.runInContext(
    'globalThis.readChunk=function(url,offset,size,out,state,attempts){' + body + '\n}',
    context
  );
  context.readChunk(0, 1000, size, 128, 0, 4);
  await finished;
  assert.equal(requests.length, expectedRequests);
  for (let i = 0; i < requests.length; ++i) {
    assert.equal(requests[i].options.headers.Range, 'bytes=1000-' + (999 + size));
    assert.equal(requests[i].attempt, i + 1, 'Retries must share the native four-attempt budget');
  }
  assert.equal(HEAP32[0], ok ? 3 : 4);
  assert.equal(HEAP32[1], ok ? expectedRequests : 4);
  assert.deepEqual(
    [...HEAPU8.subarray(128, 128 + size)],
    ok ? Array.from({ length: size }, (_, i) => i + 1) : new Array(size).fill(0),
    'Only complete, validated data may enter the native heap'
  );
  assert.equal(notices.length, warnings);
  assert.equal(Module.discFetchStats.attempts, expectedRequests);
  assert.equal(Module.discFetchStats.retries, Math.max(0, expectedRequests - 1));
  assert.equal(Module.discFetchStats.loadedBytes, ok ? size : 0);
  assert.equal(Module.discFetchStats.failures, warnings);
  assert.equal(timers.size, 0, 'No request timeout may survive completion');
  if (expectedDelay) assert(delays.includes(expectedDelay), 'Retry-After must be honored');
  return { cancelled, read, staging };
}

(async () => {
  await check();
  for (const size of [1, 16, 17, 64]) {
    const chunks = Array.from({ length: size }, (_, i) => [i + 1]);
    const result = await check({ size, steps: [{ chunks: [[], ...chunks, []] }] });
    assert.deepEqual(
      result.staging,
      size <= 16 ? [] : [size],
      'Only fragmented ranges should need a single bounded staging buffer'
    );
    await check({ size, steps: [{ chunks: [...chunks, [99]] }], expectedRequests: 4, ok: false });
    await check({ size, steps: [{ chunks: chunks.slice(1) }, { chunks }], expectedRequests: 2 });
  }
  for (const step of [
    { status: 200 },
    { status: 401 },
    { status: 403 },
    { status: 404 },
    { range: 'bytes 2000-2015/4096' },
    { range: 'bytes 1000-1015/1000' },
  ]) {
    const result = await check({ steps: [step], ok: false });
    assert.equal(result.cancelled, 1);
    assert.equal(result.read, 0, 'Invalid headers must be rejected before reading any body');
  }
  for (const transient of [
    { status: 503 },
    { status: 429, retryAfter: '1' },
    { reject: true },
    { hang: true },
    { bodyHang: true },
    { chunks: [[1, 2, 3]] },
  ])
    await check({
      steps: [transient, {}],
      expectedRequests: 2,
      expectedDelay: transient.retryAfter ? 1000 : undefined,
    });
  await check({ steps: [{ status: 503 }], expectedRequests: 4, ok: false });
  await check({ steps: [{ status: 503, retryAfter: '30' }], expectedRequests: 1, ok: false });
  await check({ steps: [{ hang: true }], expectedRequests: 4, ok: false });
  await check({ steps: [{ bodyHang: true }], expectedRequests: 4, ok: false });
  const oversized = await check({
    steps: [{ chunks: [new Array(17).fill(9), new Array(10000).fill(9)] }],
    expectedRequests: 4,
    ok: false,
  });
  assert.equal(oversized.cancelled, 4);
  assert.equal(oversized.read, 4, 'Oversized bodies must be canceled before reading their remaining chunks');
  await check({ steps: [{ status: 503 }, {}], expectedRequests: 2, failed: true });
  await check({
    steps: [{ status: 503 }, {}],
    expectedRequests: 1,
    ok: false,
    stopDuringBackoff: true,
    warnings: 0,
  });
  await check({ stopped: true, expectedRequests: 0, ok: false, warnings: 0 });
  console.log(
    'PASS: bounded streaming, background retries, shared four-attempt budget, Retry-After, permanent errors, timeouts, oversized/truncated bodies and teardown/failure ownership'
  );
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
