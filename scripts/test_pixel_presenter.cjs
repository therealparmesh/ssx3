const fs = require('node:fs'),
  path = require('node:path'),
  os = require('node:os'),
  vm = require('node:vm'),
  assert = require('node:assert/strict'),
  { execFileSync } = require('node:child_process');
const { create, VERSION } = require('../web/pixel-producer.js');
const root = path.join(__dirname, '..'),
  temp = fs.mkdtempSync(path.join(os.tmpdir(), 'ssx3-clock-'));
execFileSync('python3', [
  path.join(root, 'scripts/export_frame_clock.py'),
  path.join(root, 'web/frame-presentation.js'),
  temp + '/frame-clock.js',
]);
class Worker {
  constructor() {
    Worker.last = this;
    this.messages = [];
    this.listeners = new Map();
    this.terminated = 0;
  }
  addEventListener(type, fn) {
    this.listeners.set(type, fn);
  }
  removeEventListener(type, fn) {
    if (this.listeners.get(type) === fn) this.listeners.delete(type);
  }
  postMessage(value) {
    this.messages.push(structuredClone(value));
  }
  emit(value) {
    this.listeners.get('message')?.({ data: value });
  }
  terminate() {
    ++this.terminated;
  }
}
async function exercise(usePort) {
  let nextRaf,
    lose,
    armed = true,
    protectedWrite = true,
    producer,
    state,
    worker,
    stamp = 0,
    publishDuringScan = null;
  const uploads = [],
    viewports = [],
    failures = [];
  let destroyed = 0,
    unconfigured = 0,
    bufferDestroyed = 0,
    bufferCopies = 0,
    lastPass;
  const order = [];
  const device = {
    destroy() {
      ++destroyed;
    },
    lost: new Promise((resolve) => {
      lose = resolve;
    }),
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
    createBuffer() {
      return {
        destroy() {
          ++bufferDestroyed;
        },
      };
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
        copyBufferToTexture(source, destination, size) {
          assert.equal(source.bytesPerRow, size.width * 4);
          assert.equal(source.rowsPerImage, size.height);
          assert.equal(size.depthOrArrayLayers, 1);
          assert(destination.texture);
          ++bufferCopies;
          order.push('copy');
        },
        beginRenderPass(descriptor) {
          assert(descriptor.colorAttachments[0].view);
          lastPass = descriptor;
          order.push('render');
          return {
            setViewport(...args) {
              viewports.push(args);
            },
            executeBundles() {},
            end() {},
          };
        },
        finish() {
          return {};
        },
      };
    },
    queue: {
      writeTexture(target, data) {
        const before = data[0];
        if (protectedWrite) {
          protectedWrite = false;
          producer.publish(new Uint8Array([11, 11, 11, 255]), 1, 1, false);
        }
        assert.equal(data[0], before, 'A pinned upload changed underneath the consumer');
        uploads.push({ first: data[0], bytes: data.byteLength });
      },
      writeBuffer(target, offset, data, dataOffset, size) {
        assert.equal(offset, 0);
        assert.equal(dataOffset, 0);
        uploads.push({ first: data[0], bytes: size });
        order.push('write');
      },
      submit() {
        order.push('submit');
      },
    },
  };
  const atomics = {
    load(array, index) {
      const value = Atomics.load(array, index);
      // After priming, the first scan acquires pixels directly. Publish after slot zero was sampled.
      if (publishDuringScan && index === 0) {
        const publish = publishDuringScan;
        publishDuringScan = null;
        publish();
      }
      return value;
    },
    store: Atomics.store,
    add: Atomics.add,
    compareExchange(array, index, expected, value) {
      if (armed && index === 2 * (state.length / 3) && expected === 1 && value === 2) {
        armed = false;
        producer.publish(new Uint8Array(8).fill(99), 2, 1, true);
      }
      return Atomics.compareExchange(array, index, expected, value);
    },
  };
  const gpuContext = {
    configure() {},
    unconfigure() {
      ++unconfigured;
    },
    getCurrentTexture() {
      return {
        createView() {
          return {};
        },
      };
    },
  };
  const dimensions = { width: 64, height: 32 },
    canvasWrites = [];
  const canvas = {
    get width() {
      return dimensions.width;
    },
    set width(value) {
      canvasWrites.push(['width', value]);
      dimensions.width = value;
    },
    get height() {
      return dimensions.height;
    },
    set height(value) {
      canvasWrites.push(['height', value]);
      dimensions.height = value;
    },
    getContext() {
      return gpuContext;
    },
  };
  const sandbox = {
    setTimeout,
    clearTimeout,
    Uint8Array,
    Int32Array,
    Uint32Array,
    SharedArrayBuffer,
    Atomics: atomics,
    navigator: {
      gpu: {
        requestAdapter: async () => ({ requestDevice: async () => device }),
        getPreferredCanvasFormat: () => 'bgra8unorm',
      },
    },
    GPUBufferUsage: { COPY_SRC: 4, COPY_DST: 8 },
    GPUTextureUsage: { COPY_DST: 1, TEXTURE_BINDING: 2 },
    requestAnimationFrame(fn) {
      nextRaf = fn;
      return 1;
    },
    addEventListener() {},
    postMessage(value) {
      worker.emit(structuredClone(value));
    },
  };
  class Port {
    start() {
      this.started = true;
    }
    close() {
      this.closed = true;
    }
    postMessage(message) {
      worker.emit(structuredClone(message));
    }
  }
  sandbox.MessagePort = Port;
  sandbox.self = sandbox;
  const context = vm.createContext(sandbox);
  sandbox.importScripts = () => vm.runInContext(fs.readFileSync(temp + '/frame-clock.js', 'utf8'), context);
  vm.runInContext(fs.readFileSync(path.join(root, 'web/pixel-presenter-worker.js'), 'utf8'), context);
  producer = create({
    Worker,
    url: 'presenter.js',
    canvas: {},
    slotBytes: 4,
    onFailure: (e) => failures.push(e.message),
  });
  worker = Worker.last;
  let receive = (event) => sandbox.onmessage(event),
    port;
  if (usePort) {
    port = new Port();
    await sandbox.onmessage({ data: { type: 'connect', port } });
    assert.equal(port.started, true);
    receive = (event) => port.onmessage(event);
  }
  const init = worker.messages.shift();
  init.canvas = canvas;
  state = new Int32Array(init.slotState);
  await receive({ data: init });
  await producer.ready;
  if (usePort === 'stop') {
    await receive({ data: { type: 'stop' } });
    assert.equal(port.closed, true);
    assert.equal(destroyed, 1);
    assert.equal(unconfigured, 1);
    assert.equal(sandbox.ps2PixelPresenter.running, false);
    assert.equal(sandbox.ps2PixelPresenter.failed, false);
    lose({ message: 'Intentional device destruction' });
    await Promise.resolve();
    assert.deepEqual(failures, []);
    producer.close();
    return;
  }
  const deliver = async () => {
    for (const message of worker.messages.splice(0)) await receive({ data: message });
  };
  const tick = () => {
    stamp += 1000 / 60;
    nextRaf(stamp);
  };
  if (usePort === 'borrowed') {
    armed = false;
    protectedWrite = false;
    const memory = new WebAssembly.Memory({ initial: 1, maximum: 2, shared: true });
    const send = (offset, value) => {
      const bytes = new Uint8Array(memory.buffer, offset, 4).fill(value);
      producer.publish(bytes, 1, 1, false, true);
      assert.equal(producer.frames.at(-1).bytes, bytes);
      assert(producer.retains(offset));
    };
    assert.throws(() => producer.publish(new Uint8Array(4), 1, 1, false, true), /shared/);
    assert.throws(() => send(1, 7), /shared/);
    send(16, 1);
    send(64, 2);
    send(128, 3);
    tick();
    assert.equal(uploads.length, 0, 'Wait for the matching memory generation');
    await deliver();
    tick();
    assert(!producer.retains(16));
    assert(producer.retains(64));
    send(256, 4);
    assert.equal(worker.messages.length, 0, 'An offset change needs no new buffer');
    tick();
    tick();
    tick();
    assert.deepEqual(
      uploads.map((x) => x.first),
      [1, 2, 3, 4]
    );
    memory.grow(1);
    send(65536, 5);
    tick();
    assert.equal(uploads.length, 4);
    await deliver();
    tick();
    assert.equal(uploads.at(-1).first, 5);
    producer.publish(new Uint8Array(4).fill(6), 1, 1, false);
    await deliver();
    tick();
    assert.equal(uploads.at(-1).first, 6);
    assert.equal(new Uint8Array(memory.buffer)[65536], 5, 'Owned copies must never mutate Wasm storage');
    assert.deepEqual(failures, []);
    producer.close();
    return;
  }
  if (usePort === 'metadata') {
    armed = false;
    protectedWrite = false;
    assert.equal(init.version, 3);
    assert.equal(state.length, 27);
    const publish = (value, width = 1, wide = false) =>
      producer.publish(new Uint8Array(width * 4).fill(value), width, 1, wide);
    publish(1);
    publish(2);
    publish(3);
    assert.equal(worker.messages.length, 0, 'Shared slots need no per-frame wake for refresh-driven uploads');
    tick();
    tick();
    tick();
    assert.deepEqual(
      uploads.map((x) => x.first),
      [1, 2, 3],
      'Shared pixels must be presentable without notifications'
    );
    await receive({
      data: { type: 'frame', id: 0, sequence: 1, width: 1, height: 1, wide: false, bufferVersion: 0 },
    });
    tick();
    assert.equal(uploads.length, 3, 'Late notifications must not replay consumed generations');
    publish(4, 2, true);
    publish(5);
    publish(6);
    assert.equal(worker.messages.length, 1, 'Only resized storage requires a message');
    const resized = worker.messages.shift();
    tick();
    assert.equal(
      uploads.length,
      3,
      'Unknown resized storage must block newer frames rather than use stale pixels or reorder them'
    );
    await receive({ data: resized });
    tick();
    assert.equal(uploads.at(-1).first, 4);
    assert.equal(uploads.at(-1).bytes, 8);
    assert(
      Math.abs(viewports.at(-1)[2] / viewports.at(-1)[3] - 16 / 9) < 1e-10,
      'Aspect must come from the current shared generation'
    );
    tick();
    tick();
    assert.deepEqual(
      uploads.slice(-3).map((x) => x.first),
      [4, 5, 6]
    );
    await deliver();
    tick();
    assert.equal(uploads.length, 6);
    const index = producer.free.findIndex((frame) => frame.id === resized.id);
    producer.free.push(producer.free.splice(index, 1)[0]);
    publish(7, 4);
    const grown = worker.messages.shift();
    assert(grown.bufferVersion > resized.bufferVersion);
    await receive({ data: grown });
    await receive({ data: resized });
    tick();
    assert.equal(uploads.at(-1).first, 7);
    assert.equal(uploads.at(-1).bytes, 16, 'An older resize notification must not replace newer storage');
    const free = producer.free.at(-1);
    Atomics.store(state, free.id * 9 + 1, -1);
    publish(8);
    tick();
    assert.equal(
      uploads.at(-1).first,
      8,
      'Generation zero after uint32 wrap remains consumable without a notification'
    );
    await deliver();
    for (const [value, high, low] of [
      [9, 0, 0xfffffffe],
      [10, 0, 0xffffffff],
      [11, 1, 0],
    ]) {
      publish(value);
      const frame = producer.frames.at(-1);
      state[frame.id * 9 + 6] = low;
      state[frame.id * 9 + 7] = high;
    }
    tick();
    tick();
    tick();
    assert.deepEqual(
      uploads.slice(-3).map((x) => x.first),
      [9, 10, 11],
      'Global FIFO order must survive the 32-bit order boundary'
    );
    await deliver();
    tick();
    assert.equal(uploads.length, 11);
    assert.equal(producer.free.length, 3);
    assert.deepEqual(failures, []);
    producer.free.sort((a, b) => b.id - a.id);
    publishDuringScan = () => {
      publish(12);
      publish(13);
    };
    tick();
    assert.equal(uploads.at(-1).first, 12, 'The first acquisition must recheck earlier slots');
    tick();
    assert.deepEqual(
      uploads.slice(-2).map((x) => x.first),
      [12, 13],
      'Publishing into already scanned slots must preserve FIFO order'
    );
    await deliver();
    assert.equal(producer.free.length, 3);
    assert.deepEqual(failures, []);
    producer.close();
    return;
  }
  producer.publish(new Uint8Array([1, 1, 1, 255]), 1, 1, false);
  producer.publish(new Uint8Array([7, 7, 7, 255]), 1, 1, false);
  producer.publish(new Uint8Array([3, 3, 3, 255]), 1, 1, false);
  await deliver();
  tick();
  assert.equal(uploads[0]?.first, 7, 'The old generation must be rejected after acquiring a replaced slot');
  assert.equal(uploads[0].bytes, 4);
  assert.equal(producer.replacements, 2);
  assert.equal(new Uint8Array(init.buffers[1])[0], 7);
  await deliver();
  tick();
  tick();
  assert.deepEqual(
    uploads.map((x) => x.first),
    [7, 99, 11]
  );
  assert.equal(uploads[1].bytes, 8);
  assert.equal(producer.free.length, 3);
  const publish = async (value, sequence) => {
    const slot = producer.free.at(-1);
    Atomics.store(state, slot.id * (state.length / 3) + 1, sequence);
    producer.publish(new Uint8Array([value, value, value, 255]), 1, 1, false);
    await deliver();
    tick();
    assert.equal(uploads.at(-1).first, value);
  };
  await publish(21, -1);
  await publish(22, 0x7fffffff);
  for (const [width, height, value] of [
    [64, 1, 41],
    [64, 1, 42],
    [128, 2, 43],
  ]) {
    const bytes = new Uint8Array(width * height * 4).fill(value);
    producer.publish(bytes, width, height, false);
    await deliver();
    tick();
    assert.equal(uploads.at(-1).first, value);
    assert.equal(uploads.at(-1).bytes, bytes.byteLength);
    const encoded = order.slice(-4);
    assert.equal(new Set(encoded).size, 4);
    assert(
      encoded.indexOf('write') < encoded.indexOf('submit'),
      'Pixels must be uploaded before queue submission'
    );
    assert(encoded.indexOf('copy') < encoded.indexOf('render'), 'The texture copy must precede rendering');
    assert(encoded.indexOf('render') < encoded.indexOf('submit'));
    assert.equal(
      lastPass.colorAttachments[0].view,
      null,
      'The cached descriptor must not retain its last texture view'
    );
  }
  assert.equal(bufferCopies, 3);
  assert.equal(bufferDestroyed, 1, 'A resized upload buffer must be destroyed');
  if (usePort === 'stop-active') {
    await receive({ data: { type: 'stop' } });
    assert.equal(port.closed, true);
    assert.equal(bufferDestroyed, 2);
    assert.equal(destroyed, 1);
    assert.equal(unconfigured, 1);
    const count = uploads.length;
    tick();
    assert.equal(uploads.length, count);
    assert.equal(sandbox.ps2PixelPresenter.running, false);
    assert.equal(sandbox.ps2PixelPresenter.failed, false);
    lose({ message: 'Intentional device destruction' });
    await Promise.resolve();
    assert.deepEqual(failures, []);
    producer.close();
    return;
  }
  producer.pause(true);
  await deliver();
  producer.publish(new Uint8Array([23, 23, 23, 255]), 1, 1, false);
  await deliver();
  const count = uploads.length;
  tick();
  tick();
  assert.equal(uploads.length, count, 'Pause must freeze presentation');
  producer.resize(80, 60);
  producer.pause(false);
  await deliver();
  tick();
  assert.equal(uploads.at(-1).first, 23);
  assert.deepEqual(viewports.at(-1).slice(0, 4), [0, 0, 80, 60]);
  assert.equal(bufferDestroyed, 2, 'Returning to an unaligned width must destroy the old upload buffer');
  const beforeWrites = canvasWrites.length;
  producer.resize(80, 60);
  await deliver();
  assert.equal(canvasWrites.length, beforeWrites, 'Duplicate resize must not reset the canvas');
  producer.resize(80, 61);
  await deliver();
  assert.deepEqual(
    canvasWrites.slice(beforeWrites),
    [['height', 61]],
    'Height-only resize must not reset width'
  );
  producer.resize(81, 61);
  await deliver();
  assert.deepEqual(
    canvasWrites.slice(beforeWrites + 1),
    [['width', 81]],
    'Width-only resize must not reset height'
  );
  sandbox.navigator.gpu.requestAdapter = async () => null;
  lose({ message: 'QA device loss' });
  await new Promise(setImmediate);
  assert.equal(failures.length, 1);
  assert.match(failures[0], /No graphics adapter/);
  const before = uploads.length;
  tick();
  assert.equal(uploads.length, before);
  producer.close();
  assert.equal(worker.terminated, 1);
}
async function exerciseInitializationStop(phase) {
  let adapterResolve,
    deviceResolve,
    deviceCalls = 0,
    destroyed = 0,
    configured = 0,
    rafs = 0,
    closed = 0;
  const messages = [];
  const device = {
    destroy() {
      ++destroyed;
    },
    lost: new Promise(() => {}),
    addEventListener() {},
  };
  const devicePromise = new Promise((r) => (deviceResolve = r)),
    adapterPromise = new Promise((r) => (adapterResolve = r));
  const adapter = {
    requestDevice() {
      ++deviceCalls;
      return phase === 'device' ? devicePromise : Promise.resolve(device);
    },
  };
  class Port {
    start() {}
    close() {
      ++closed;
    }
    postMessage(m) {
      messages.push(m);
    }
  }
  const scope = {
    SharedArrayBuffer,
    Uint8Array,
    Int32Array,
    MessagePort: Port,
    navigator: {
      gpu: { requestAdapter: () => adapterPromise, getPreferredCanvasFormat: () => 'bgra8unorm' },
    },
    requestAnimationFrame() {
      ++rafs;
    },
    postMessage(m) {
      messages.push(m);
    },
    addEventListener() {},
    importScripts() {
      scope.ps2webFrameClock = () => ({ reset() {} });
    },
  };
  scope.self = scope;
  const context = vm.createContext(scope);
  vm.runInContext(fs.readFileSync(path.join(root, 'web/pixel-presenter-worker.js'), 'utf8'), context);
  const port = new Port();
  await scope.onmessage({ data: { type: 'connect', port } });
  const initializing = port.onmessage({
    data: {
      type: 'init',
      version: VERSION,
      canvas: {
        getContext() {
          return {
            configure() {
              ++configured;
              throw Error('Initialization continued after stop');
            },
          };
        },
      },
      buffers: Array.from({ length: 3 }, () => new SharedArrayBuffer(4)),
      slotState: new SharedArrayBuffer(3 * 9 * 4),
    },
  });
  if (phase === 'device') {
    adapterResolve(adapter);
    await new Promise(setImmediate);
    assert.equal(deviceCalls, 1);
  }
  await port.onmessage({ data: { type: 'stop' } });
  if (phase === 'adapter') adapterResolve(adapter);
  else deviceResolve(device);
  await initializing;
  assert.equal(deviceCalls, phase === 'device' ? 1 : 0, 'Cancelled adapter request must not create a device');
  assert.equal(destroyed, phase === 'device' ? 1 : 0, 'Device returned after stop must be destroyed');
  assert.equal(configured, 0);
  assert.equal(rafs, 0);
  assert.equal(closed, 1);
  assert.deepEqual(messages, []);
  assert.equal(scope.ps2PixelPresenter.running, false);
  assert.equal(scope.ps2PixelPresenter.failed, false);
}
(async () => {
  for (const phase of ['adapter', 'device']) await exerciseInitializationStop(phase);
  for (const mode of [false, true, 'stop', 'stop-active', 'metadata', 'borrowed']) await exercise(mode);
  console.log(
    'PASS: worker/port transport, pixel ownership, upload order, resource cleanup, initialization cancellation, pause, resize and device loss'
  );
})()
  .catch((error) => {
    console.error(error);
    process.exitCode = 1;
  })
  .finally(() => fs.rmSync(temp, { recursive: true, force: true }));
