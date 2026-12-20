// Dedicated owner of the Wasm renderer, emulation threads and memory-card FS.
// DOM/audio gestures stay in the page. GPU failure preserves card-recovery RPC.
'use strict';
// A one-shot sibling writes a snapshot of the mounted IDBFS file. A successful
// put is still provisional until the readwrite transaction has committed.
function writeCardSnapshot({ data: { database, store, path, entry } }) {
  const done = (error) => self.postMessage(error ? String(error.message || error) : null);
  const open = indexedDB.open(database);
  // The owner already mounted this database. Never recreate a missing store.
  open.onupgradeneeded = () => open.transaction.abort();
  open.onerror = () => done(open.error || 'Could not open memory-card storage');
  open.onsuccess = () => {
    const db = open.result;
    try {
      const transaction = db.transaction(store, 'readwrite');
      transaction.objectStore(store).put(entry, path);
      transaction.onabort = () => done(transaction.error || 'Memory-card transaction aborted');
      transaction.oncomplete = () => done();
    } catch (error) {
      done(error);
    } finally {
      db.close();
    }
  };
}
// The Firefox client owns the Wasm threads. Transfer their messages
// directly over ports so no gameplay traffic runs on the window's event loop.
if (self.name === 'ssx3-card') self.onmessage = writeCardSnapshot;
else if (self.name === 'em-pthread') {
  self.onmessage = ({ data: { port, runtimeUrl } }) => {
    self.postMessage = port.postMessage.bind(port);
    importScripts(runtimeUrl);
    // Emscripten swaps the message handler during initialization.
    port.onmessage = (event) => self.onmessage(event);
  };
} else importScripts('./worker-runtime-bridge.js');
let initialized = false;
if (self.name !== 'em-pthread' && self.name !== 'ssx3-card')
  self.addEventListener('message', async function initialize(event) {
    const message = event.data;
    if (message?.type !== 'init' || initialized) return;
    initialized = true;
    const core = ps2WorkerRuntime,
      config = message.config;
    const assetUrl = (file) => new URL(config.assetUrls?.[file] || file, config.assetBase).href;
    self.Module = {};
    let producer, readbackProgress;
    const status = core.makeStatus(),
      values = new Float64Array(core.fields.length);
    let ready = false,
      started = false,
      shown = 0,
      pauseSequence = 0,
      statusTimer;
    const database = '/memcard',
      card = database + '/Mcd001.ps2',
      cardBytes = 8650752;
    let clearPadsOnPause = false,
      publishedSincePoll = false,
      cachedStatusBuffer = null,
      cachedStatusPtr = 0,
      cachedStatusView = null;
    function publish() {
      if (!ready) return;
      if (typeof Module._ps2web_sample_status === 'function') {
        const ptr = Module._ps2web_sample_status();
        const buffer = wasmMemory.buffer;
        if (cachedStatusBuffer !== buffer || cachedStatusPtr !== ptr) {
          cachedStatusBuffer = buffer;
          cachedStatusPtr = ptr;
          cachedStatusView = new Float64Array(buffer, ptr, 12);
        }
        const s = cachedStatusView;
        values[0] = s[0];
        values[1] = s[1];
        values[2] = s[2];
        values[3] = s[3];
        values[4] = s[4];
        values[5] = s[5];
        values[6] = s[6];
        values[7] = s[7];
        values[8] = s[8];
        values[9] = s[9];
        values[10] = s[10];
        values[12] = s[11];
      } else {
        values[0] = Module._ps2web_frames();
        values[1] = Module._ps2web_primitives();
        values[2] = Module._ps2web_gpu_ms();
        values[3] = Module._ps2web_idle_ms(0);
        values[4] = Module._ps2web_idle_ms(1);
        values[5] = Module._ps2web_idle_ms(2);
        values[6] = Module._ps2web_vu_interpreted();
        values[7] = Module._ps2web_pause_ready();
        values[8] = Module._ps2web_card_pending();
        values[9] = Module._ps2web_rumble(0);
        values[10] = Module._ps2web_rumble(1);
        values[12] = Module._ps2web_audio_queued_ms();
      }
      // The page may stop polling when hidden. Clear both pads only after
      // the guest stops, before publishing the acknowledgement. Do it once
      // so a held controller restored just before resume stays held.
      if (clearPadsOnPause && values[7]) {
        Module._ps2web_neutral_pads();
        clearPadsOnPause = false;
      }
      values[11] = shown;
      values[13] = pauseSequence;
      core.publishStatus(status, values);
    }
    function safeCard() {
      if (started && !Module._ps2web_pause_ready()) throw new Error('The game has not finished pausing.');
      if (Module._ps2web_card_pending()) throw new Error('The game still has unsaved memory-card changes.');
    }
    function failure(error) {
      if (Module.failed || Module.stoppedForReload) return;
      Module.failed = true;
      Module.paused = true;
      producer?.pause(true);
      readbackProgress?.close();
      if (ready && started) Module._ps2web_pause(1);
      if (ready) {
        publish();
        host.event('runtime-failed', String(error?.message || error));
      } else host.fatal(error instanceof Error ? error : new Error(String(error)));
    }
    const host = core.installHost(
      self,
      message.session,
      {
        start() {
          if (started) throw new Error('Game already started');
          started = true;
          Module.running = true;
          const result = Module.callMain(Module.arguments);
          if (result?.catch) result.catch(failure);
          return { started: true };
        },
        pause(value, sequence) {
          Module.paused = !!value;
          producer?.pause(value);
          Module._ps2web_pause(value ? 1 : 0);
          clearPadsOnPause = !!value;
          pauseSequence = sequence;
          publish();
        },
        presentationFailed(message) {
          failure(new Error(String(message)));
        },
        resize(width, height) {
          if (
            !Number.isInteger(width) ||
            !Number.isInteger(height) ||
            width < 1 ||
            height < 1 ||
            width > 16384 ||
            height > 16384
          )
            throw new Error('Invalid display size');
          if (producer) producer.resize(width, height);
          else if (started) Module._ps2web_resize(width, height);
          else {
            if (Module.canvas.width !== width) Module.canvas.width = width;
            if (Module.canvas.height !== height) Module.canvas.height = height;
          }
        },
        cardExists() {
          return FS.analyzePath(card).exists;
        },
        readCard() {
          safeCard();
          const bytes = FS.readFile(card);
          return core.transferResult(bytes, [bytes.buffer]);
        },
        writeCard(bytes) {
          safeCard();
          if (!(bytes instanceof Uint8Array) || bytes.length !== cardBytes)
            throw new Error('Invalid memory card');
          FS.writeFile(card, bytes, { canOwn: true });
        },
        removeCard() {
          safeCard();
          if (FS.analyzePath(card).exists) FS.unlink(card);
        },
        async syncCard(offload) {
          if (!config.cardStorageOwned || config.noCard) throw new Error('Memory-card storage is not owned');
          // Running saves atomically rename one complete file into place. Keep
          // imports, rollbacks, removals and other mount layouts on full IDBFS.
          if (offload && started && !Module.paused && IDBFS.loadLocalEntry && IDBFS.DB_STORE_NAME) {
            const files = FS.readdir(database).filter((name) => name !== '.' && name !== '..');
            if (files.length === 1 && database + '/' + files[0] === card) {
              const entry = await new Promise((resolve, reject) =>
                IDBFS.loadLocalEntry(card, (error, value) => (error ? reject(error) : resolve(value)))
              );
              // A single native write can retain an Int8Array from HEAP8.
              // Imported files and expanded MEMFS storage use Uint8Array.
              const { contents } = entry;
              if (
                !(contents instanceof Int8Array || contents instanceof Uint8Array) ||
                contents.length !== cardBytes
              )
                throw new Error('Incomplete memory-card snapshot');
              // Transfer only the snapshot. Export and recovery still own
              // the mounted bytes, even if the writer crashes or aborts.
              const copy = { ...entry, contents: new Uint8Array(contents) };
              return core.transferResult({ database, store: IDBFS.DB_STORE_NAME, path: card, entry: copy }, [
                copy.contents.buffer,
              ]);
            }
          }
          return new Promise((resolve, reject) =>
            FS.syncfs(false, (error) => (error ? reject(error) : resolve()))
          );
        },
        stop() {
          Module.stoppedForReload = true;
          Module.paused = true;
          Module.running = false;
          clearInterval(statusTimer);
          readbackProgress?.close();
          producer?.close();
          PThread.terminateAllThreads();
        },
      },
      { onNotifyError: failure }
    );
    self.addEventListener('unhandledrejection', (event) => {
      event.preventDefault();
      failure(event.reason);
    });
    const agent = self.navigator?.userAgent || '';
    const chromium = /(?:Chrom(?:e|ium)|Edg)\//.test(agent);
    const firefoxPresenter = (config.splitPresenter || config.lowLatency) && /Firefox\//.test(agent);
    // WebKit uses the same compute path across form factors and browser brands.
    const webkit = !chromium && /AppleWebKit\//.test(agent);
    const shareDisplay = config.splitPresenter && (chromium || webkit);
    if (config.splitPresenter) {
      try {
        importScripts('./pixel-producer.js', './readback-progress.js');
        // Progress readbacks promptly under audio pressure. With two images
        // in hand, give the browser time to finish the map without polling.
        const firstPoll = () => {
          if (!ready || Module.paused) return 3;
          if (producer.frames.length >= 2) return shareDisplay && Module.audioQueuedMs() >= 40 ? 12 : 3;
          return Module.audioQueuedMs() < 40 ? 1 : 3;
        };
        readbackProgress = ps2ReadbackProgress.install(
          self,
          failure,
          firefoxPresenter || shareDisplay ? firstPoll : 1
        );
        producer = ps2PixelProducer.create({
          canvas: config.canvas,
          port: config.presenterPort,
          primeFrames: config.lowLatency ? 2 : 3,
          slotBytes: 4,
          prepareTexture: shareDisplay,
          url: assetUrl('pixel-presenter-worker.js'),
          lowPower: config.lowPower,
          onFailure: failure,
          onPresent: () => Module.onPresent(),
          onCapacity: () => {
            const wake = Module.surfaceYield;
            Module.surfaceYield = undefined;
            if (wake) wake();
          },
        });
      } catch (error) {
        failure(error);
        return;
      }
    }
    self.Module = {
      canvas: producer ? new OffscreenCanvas(1, 1) : config.canvas,
      noInitialRun: true,
      mainScriptUrlOrBlob: config.runtimeUrl,
      deferPthreads: !!config.threadPorts,
      inlineVU: !!producer || !!config.lowLatency,
      // Firefox's two-frame pre-refresh draw needs one extra slot in the pool
      // so a spare frame stays ready when the early wake settles.
      surfaceLimit: config.lowLatency && !(producer && firefoxPresenter) ? 2 : 3,
      recoverSurface: !producer && !!config.lowLatency,
      shareDisplay,
      locateFile: assetUrl,
      arguments: config.arguments,
      discUrl: config.discUrl,
      discSize: config.discSize,
      discCacheSlots: 128,
      stateUrl: config.stateUrl,
      fastBoot: config.fastBoot,
      fullEffects: config.fullEffects,
      noCard: config.noCard,
      noSurface: false,
      presentCopy: !!producer,
      bufferedSurface: !producer,
      prepareCopyFrames: !!producer,
      // Coalesce graphics packet wakes. Present, download and other
      // synchronization commands still wake the consumer immediately.
      batchRenderWakes: shareDisplay || (!producer && !!config.lowLatency),
      yieldForBufferedFrames: true,
      stagedUploads: config.stagedUploads,
      print: (text) => host.event('log', text),
      printErr: (text) => host.event('log', text),
      setStatus: (text) => host.event('status', text),
      onAbort: failure,
      onHalt: failure,
      audioQueuedMs: () => Module._ps2web_audio_queued_ms(),
      ps2CardSaved() {
        const generation = core.markCardSaved(status);
        publish();
        host.event('card-saved', { generation });
      },
      ps2CardSaveFailed() {
        publish();
        host.event('card-save-failed');
      },
      // The page samples telemetry on its existing animation callback. Avoid
      // scheduling two DOM messages for every frame rendered in this worker.
      onPresent() {
        ++shown;
        // Sample after the direct submission or split presenter release.
        // The watchdog below covers startup, pauses and stalled displays.
        publish();
        publishedSincePoll = true;
      },
      preRun: [
        () => {
          // Keep WebKit on WebGPU compute to avoid color/depth transfers
          // when mixed batches alternate between render and compute passes.
          if (webkit) ENV.PS2_GPU_HW_RASTER = '0';
          // Amortize GPU process traffic across more commands.
          // The display copy still flushes the last partial batch each frame.
          if (webkit) ENV.PS2_GPU_SUBMIT_COMMANDS = '256';
          else if (firefoxPresenter) ENV.PS2_GPU_SUBMIT_COMMANDS = '64';
          // Match the pool supplied by the client. A single helper owns both
          // EE and VU1, avoiding a second DMA stream and a separate 16 MiB ring.
          if (Module.inlineVU) ENV.PS2_NO_VU_THREAD = '1';
          ENV.PS2_SCALE = config.scale;
          ENV.PS2_GPU_TIMESTAMPS = config.debug ? '1' : '0';
          if (config.lowPower) ENV.PS2_GPU_LOW_POWER = '1';
          if (!config.noCard) {
            Module.addRunDependency('card');
            try {
              if (!config.cardStorageOwned) throw new Error('Memory-card storage is not owned');
              FS.mkdir(database);
              FS.mount(IDBFS, {}, database);
              FS.syncfs(true, (error) => {
                if (error) failure(new Error('Could not load your saved memory card.', { cause: error }));
                Module.removeRunDependency('card');
              });
            } catch (error) {
              failure(error);
              Module.removeRunDependency('card');
            }
          }
        },
      ],
      async onRuntimeInitialized() {
        // Completed preload hooks can retain the downloaded package buffer.
        delete Module.preRun;
        if (Module.failed) return;
        if (producer) await producer.ready;
        else GL.offscreenCanvases.canvas = Module.canvas;
        if (Module.failed) return;
        ready = true;
        publish();
        host.ready({
          memory: wasmMemory,
          status,
          audioRing: Module._ps2web_audio_ring(),
          padInput: Module._ps2web_pad_input(),
          cardPendingAddress: Module._ps2web_card_pending_address(),
          cardExists: FS.analyzePath(card).exists,
        });
        statusTimer = setInterval(() => {
          if (!publishedSincePoll || Module.paused) publish();
          publishedSincePoll = false;
        }, 50);
      },
    };
    if (producer) {
      Module.blitFrames = producer.frames;
      Module.blitFree = producer.free;
      Module.blitClock = producer.clock;
      Module.pixelProducer = producer;
      let cachedFrameView = null,
        cachedFrameBuffer = null,
        cachedFramePointer = -1,
        cachedFrameSize = -1,
        cachedBorrowedBuffer = null;
      const cachedBorrowedViews = new Map();
      Module.transferFrame = (pointer, width, height, wide) => {
        if (!Module.paused && !Module.failed && !Module.stoppedForReload) {
          const size = width * height * 4;
          const buffer = wasmMemory.buffer;
          let view;
          if (Module.borrowFrames) {
            if (cachedBorrowedBuffer !== buffer) {
              cachedBorrowedBuffer = buffer;
              cachedBorrowedViews.clear();
            }
            view = cachedBorrowedViews.get(pointer);
            if (!view || view.byteLength !== size) {
              if (cachedBorrowedViews.size >= 8) cachedBorrowedViews.clear();
              view = new Uint8Array(buffer, pointer, size);
              cachedBorrowedViews.set(pointer, view);
            }
          } else {
            if (cachedFrameBuffer !== buffer || cachedFramePointer !== pointer || cachedFrameSize !== size) {
              cachedFrameBuffer = buffer;
              cachedFramePointer = pointer;
              cachedFrameSize = size;
              cachedFrameView = new Uint8Array(buffer, pointer, size);
            }
            view = cachedFrameView;
          }
          producer.publish(view, width, height, wide, Module.borrowFrames);
        }
      };
    }
    if (chromium) {
      // A URL-backed stream lets Chromium repeatedly serialize the large
      // optimized module during play. Pass through the original byte stream
      // without the cache URL so download and compilation still overlap.
      Module.instantiateWasm = (imports, receive) => {
        (async () => {
          const response = await fetch(assetUrl('ps2web.wasm'), { credentials: 'same-origin' });
          if (!response.ok) throw new Error('Player download failed (' + response.status + ').');
          const type = response.headers.get('content-type')?.split(';')[0].trim().toLowerCase();
          const result =
            type === 'application/wasm' && typeof WebAssembly.instantiateStreaming === 'function'
              ? await WebAssembly.instantiateStreaming(
                  new Response(response.body, {
                    headers: { 'Content-Type': 'application/wasm' },
                  }),
                  imports
                )
              : await WebAssembly.instantiate(await response.arrayBuffer(), imports);
          receive(result.instance, result.module);
        })().catch(failure);
        return {};
      };
    }
    try {
      importScripts(config.runtimeUrl);
      // The deferred Emscripten pool must be populated before async preRun.
      if (config.threadPorts) {
        for (const port of config.threadPorts) {
          port.terminate = () => port.close();
          PThread.unusedWorkers.push(port);
        }
      }
    } catch (error) {
      failure(error);
    }
  });
