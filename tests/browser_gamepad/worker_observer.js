const qaImport = self.importScripts.bind(self);
self.importScripts = (...urls) => qaImport(...urls.map((file) => new URL(file, QA_BASE).href));
const resumes = [];
let observe = false;
function readInput() {
  const input = new Int32Array(wasmMemory.buffer, Module._ps2web_pad_input(), 14);
  const pads = {},
    connected = {},
    pressure = {};
  for (let port = 0; port < 2; ++port) {
    const at = port * 7;
    const version = Atomics.load(input, at);
    const buttons = Atomics.load(input, at + 1);
    const axes = Atomics.load(input, at + 2);
    pads[port] = [buttons & 65535, (axes >>> 16) & 255, axes >>> 24, axes & 255, (axes >>> 8) & 255];
    connected[port] = [(buttons >>> 16) & 1];
    pressure[port] = Array.from({ length: 4 }, (_, i) => Atomics.load(input, at + 3 + i));
    if (version & 1 || Atomics.load(input, at) !== version)
      throw new Error('Controller changed during observation');
  }
  return { pads, connected, pressure };
}
self.addEventListener('message', (e) => {
  const m = e.data;
  if (!m?.qaInput) return;
  try {
    if (!observe) {
      observe = true;
      const pause = Module._ps2web_pause;
      Module._ps2web_pause = function (value) {
        if (!value) resumes.push(readInput());
        return pause.call(this, value);
      };
    }
    self.postMessage({
      qaInputReply: m.id,
      result: {
        ...readInput(),
        resumes,
        frame: Module._ps2web_frames(),
        discFetchStats: Module.discFetchStats,
        paused: Module.paused,
        failed: Module.failed,
      },
    });
  } catch (error) {
    self.postMessage({ qaInputReply: m.id, error: error.message });
  }
});
importScripts('./game-runtime-worker.js');
