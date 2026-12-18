// Compute-only GPU map completion can wait for the browser's device poll.
// Empty submissions progress only pending READ maps, once per
// owning queue. Buffers created before installation keep their native path.
(function (root) {
  'use strict';
  function install(scope = globalThis, onFailure = () => {}, firstPollMs = 1) {
    const device = scope.GPUDevice.prototype,
      buffer = scope.GPUBuffer.prototype;
    const createBuffer = device.createBuffer,
      mapAsync = buffer.mapAsync;
    const owners = new WeakMap(),
      queues = new WeakMap();
    const timers = new Set(),
      empty = Object.freeze([]),
      dynamicFirstPoll = typeof firstPollMs === 'function';
    let stopped = false;
    function create() {
      const result = createBuffer.apply(this, arguments);
      if (!stopped) owners.set(result, this.queue);
      return result;
    }
    function schedule(queue, state, delay) {
      if (stopped || !state.pending || state.timer !== null) return;
      const timer = scope.setTimeout(() => {
        timers.delete(timer);
        if (stopped || state.timer !== timer || !state.pending) return;
        state.timer = null;
        try {
          queue.submit(empty);
        } catch (error) {
          close();
          onFailure(error);
          return;
        }
        // A submit hook can reentrantly stop us or register another map.
        schedule(queue, state, 4);
      }, delay);
      state.timer = timer;
      timers.add(timer);
    }
    function map(mode) {
      const result = mapAsync.apply(this, arguments);
      // Upload mappings progress with later command submissions and the final
      // frame readback. Polling each upload adds timers and empty submissions
      // while compute work is already being queued. GPUMapMode.READ is 1.
      if (stopped || !(mode & 1)) return result;
      const queue = owners.get(this);
      if (!queue) return result;
      let state = queues.get(queue);
      if (!state) {
        state = { pending: 0, timer: null, onDone: null };
        state.onDone = () => {
          if (stopped || !state.pending) return;
          if (--state.pending) return;
          if (state.timer !== null) {
            scope.clearTimeout(state.timer);
            timers.delete(state.timer);
            state.timer = null;
          }
        };
        queues.set(queue, state);
      }
      ++state.pending;
      // Give larger command batches time to complete before the first
      // progress submission. Outstanding reads share the original deadline.
      if (state.timer === null)
        schedule(queue, state, dynamicFirstPoll ? firstPollMs() : firstPollMs);
      return result.finally(state.onDone);
    }
    function close() {
      if (stopped) return;
      stopped = true;
      for (const timer of timers) scope.clearTimeout(timer);
      timers.clear();
      if (device.createBuffer === create) device.createBuffer = createBuffer;
      if (buffer.mapAsync === map) buffer.mapAsync = mapAsync;
    }
    device.createBuffer = create;
    buffer.mapAsync = map;
    return {
      close,
      get pendingTimers() {
        return timers.size;
      },
    };
  }
  const api = { install };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.ps2ReadbackProgress = api;
})(globalThis);
