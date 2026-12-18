// Three owned pixel slots bridge the Wasm readback producer and the lightweight
// presenter. A slot remains pinned until the upload call has copied its contents.
(function (root) {
  'use strict';
  const VERSION = 3,
    FREE = 0,
    READY = 1,
    READING = 2,
    WRITING = 3,
    COUNT = 3,
    WORDS = 9;
  function create(options) {
    const primeFrames = options.primeFrames === undefined ? 2 : options.primeFrames;
    if (!Number.isInteger(primeFrames) || primeFrames < 2 || primeFrames > COUNT)
      throw new Error('Invalid presenter priming depth.');
    const worker = options.port || new (options.Worker || Worker)(options.url, { name: 'ssx3-presenter' });
    // State, generation, dimensions, aspect, buffer version and 64-bit order.
    // READY publishes the pixels and all metadata in one release operation.
    const state = new Int32Array(new SharedArrayBuffer(COUNT * WORDS * 4));
    const slots = Array.from({ length: COUNT }, (_, id) => ({
      id,
      bytes: new Uint8Array(new SharedArrayBuffer(options.slotBytes || 1024 * 1024)),
      sequence: 0,
      bufferVersion: 0,
    }));
    const frames = [],
      free = slots.slice(),
      frameMessage = {
        type: 'frame',
        id: 0,
        sequence: 0,
        width: 0,
        height: 0,
        wide: false,
        bufferVersion: 0,
        buffer: undefined,
      };
    let closed = false,
      failed = false,
      initialized = false,
      lastShown = 0,
      refresh = 1000 / 60,
      resolveReady,
      rejectReady;
    let replacements = 0,
      publicationOrder = 0,
      notifyFrames = true,
      wakeOnEmpty = false;
    const ready = new Promise((resolve, reject) => {
      resolveReady = resolve;
      rejectReady = reject;
    });
    ready.catch(() => {});
    function failure(error) {
      if (closed || failed) return;
      failed = true;
      rejectReady(error);
      options.onFailure?.(error);
    }
    function onError(event) {
      event.preventDefault?.();
      failure(new Error(event.message || 'The presenter stopped.'));
    }
    function onMessageError() {
      failure(new Error('Could not receive a presenter message.'));
    }
    function onMessage({ data: message }) {
      if (closed || failed || !message) return;
      if (message.type === 'ready') {
        if (message.version !== VERSION) {
          failure(new Error('Presenter version mismatch.'));
          return;
        }
        if (initialized) return;
        notifyFrames = message.notifyFrames !== false;
        wakeOnEmpty = message.wakeOnEmpty === true;
        initialized = true;
        resolveReady();
      } else if (message.type === 'failure') {
        failure(new Error(message.error || 'The presenter could not continue.'));
      } else if (message.type === 'release') {
        if (
          !Number.isInteger(message.id) ||
          message.id < 0 ||
          message.id >= COUNT ||
          !Number.isInteger(message.sequence) ||
          message.sequence < 0 ||
          message.sequence > 0xffffffff ||
          !Number.isSafeInteger(message.shown) ||
          message.shown < 1
        ) {
          failure(new Error('Invalid presenter slot release.'));
          return;
        }
        if (message.shown <= lastShown) return;
        lastShown = message.shown;
        if (Number.isFinite(message.refresh) && message.refresh > 0) refresh = message.refresh;
        options.onPresent?.();
        let index = -1;
        for (let i = 0; i < frames.length; ++i) {
          if (frames[i].id === message.id && frames[i].sequence === message.sequence) {
            index = i;
            break;
          }
        }
        // A consumed slot can be reused before its release event is delivered.
        // Its old event must not free the newer generation a second time.
        if (index < 0) return;
        const released = frames[index];
        for (let i = index; i < frames.length - 1; ++i) frames[i] = frames[i + 1];
        frames.pop();
        free.push(released);
        options.onCapacity?.();
      }
    }
    worker.addEventListener('message', onMessage);
    worker.addEventListener('error', onError);
    worker.addEventListener('messageerror', onMessageError);
    worker.start?.();
    worker.postMessage(
      {
        type: 'init',
        version: VERSION,
        canvas: options.canvas,
        buffers: slots.map((slot) => slot.bytes.buffer),
        slotState: state.buffer,
        primeFrames,
        lowPower: !!options.lowPower,
        prepareTexture: !!options.prepareTexture,
      },
      [options.canvas]
    );
    return {
      ready,
      frames,
      free,
      clock: { refreshInterval: () => refresh },
      retains(pointer) {
        for (let i = 0; i < frames.length; ++i) {
          const frame = frames[i];
          if (frame.borrowed && frame.bytes.byteOffset === pointer) return true;
        }
        return false;
      },
      get replacements() {
        return replacements;
      },
      publish(bytes, width, height, wide, borrow = false) {
        if (closed || failed) return;
        const size = width * height * 4;
        if (
          !Number.isInteger(width) ||
          !Number.isInteger(height) ||
          width < 1 ||
          height < 1 ||
          width > 4096 ||
          height > 4096 ||
          size > 64 * 1024 * 1024 ||
          !(bytes instanceof Uint8Array) ||
          bytes.byteLength !== size
        )
          throw new Error('Invalid game frame dimensions.');
        if (borrow && (!(bytes.buffer instanceof SharedArrayBuffer) || bytes.byteOffset % 4))
          throw new Error('Invalid shared game frame.');
        if (!Number.isSafeInteger(publicationOrder + 1)) throw new Error('Presenter frame order overflow.');
        let frame = free.pop();
        if (frame) {
          if (Atomics.compareExchange(state, frame.id * WORDS, FREE, WRITING) !== FREE)
            throw new Error('Presenter slot was not free.');
        } else {
          let index = -1;
          for (let i = 0; i < frames.length; ++i) {
            const candidate = frames[i];
            const value = Atomics.load(state, candidate.id * WORDS);
            if (value !== FREE && value !== READY) continue;
            if (Atomics.compareExchange(state, candidate.id * WORDS, value, WRITING) !== value) continue;
            if (value === READY) ++replacements;
            index = i;
            break;
          }
          if (index < 0) throw new Error('No writable presenter slot.');
          frame = frames[index];
          for (let i = index; i < frames.length - 1; ++i) frames[i] = frames[i + 1];
          frames.pop();
        }
        const offset = frame.id * WORDS;
        frame.sequence = (Atomics.add(state, offset + 1, 1) + 1) >>> 0;
        let buffer;
        if (borrow) {
          if (bytes.buffer !== frame.bytes.buffer) buffer = bytes.buffer;
          frame.bytes = bytes;
        } else {
          // Switching back to owned pixels must never overwrite a Wasm view.
          if (frame.borrowed || size > frame.bytes.byteLength) {
            buffer = new SharedArrayBuffer(2 ** Math.ceil(Math.log2(size)));
            frame.bytes = new Uint8Array(buffer);
          }
          frame.bytes.set(bytes);
        }
        frame.borrowed = borrow;
        if (buffer) ++frame.bufferVersion;
        state[offset + 8] = frame.bytes.byteOffset;
        frames.push(frame);
        const order = ++publicationOrder;
        state[offset + 2] = width;
        state[offset + 3] = height;
        state[offset + 4] = wide ? 1 : 0;
        state[offset + 5] = frame.bufferVersion;
        state[offset + 6] = order >>> 0;
        state[offset + 7] = Math.floor(order / 0x100000000);
        Atomics.store(state, offset, READY);
        // The presenter reads READY slots at refresh. Only early uploads
        // need a wake for every frame. Older workers keep their notifications.
        if (!buffer && !notifyFrames) return;
        // The presenter prepares the next upload after every draw. Once a
        // slot is published, any older queued or pinned slot guarantees
        // another scan. Check after READY so the last release cannot race
        // past us and leave an empty presenter asleep.
        if (!buffer && wakeOnEmpty) {
          for (let i = 0; i < COUNT; ++i) {
            if (i === frame.id) continue;
            const status = Atomics.load(state, i * WORDS);
            if (status === READY || status === READING) return;
          }
        }
        // A larger backing store travels with its generation. The consumer
        // cannot pin that generation before receiving the matching metadata.
        frameMessage.id = frame.id;
        frameMessage.sequence = frame.sequence;
        frameMessage.width = width;
        frameMessage.height = height;
        frameMessage.wide = !!wide;
        frameMessage.bufferVersion = frame.bufferVersion;
        frameMessage.buffer = buffer;
        try {
          worker.postMessage(frameMessage);
        } finally {
          frameMessage.buffer = undefined;
        }
      },
      pause(value) {
        if (!closed) worker.postMessage({ type: 'pause', value: !!value });
      },
      resize(width, height) {
        if (!closed) worker.postMessage({ type: 'resize', width, height });
      },
      close() {
        if (closed) return;
        closed = true;
        const error = new Error('Presenter stopped.');
        error.name = 'AbortError';
        rejectReady(error);
        worker.removeEventListener('message', onMessage);
        worker.removeEventListener('error', onError);
        worker.removeEventListener('messageerror', onMessageError);
        if (options.port) {
          worker.postMessage({ type: 'stop' });
          worker.close();
        } else worker.terminate();
        frames.length = free.length = slots.length = 0;
      },
    };
  }
  const api = { VERSION, create };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.ps2PixelProducer = api;
})(globalThis);
