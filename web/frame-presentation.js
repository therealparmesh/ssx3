addToLibrary({
  $ps2webSubmitCommand: function (queue, command) {
    // Web IDL consumes the sequence during submit(). Borrow its array only
    // for that call; a reentrant submission receives a separate array.
    var commands = Module.singleCommandSubmission || [null];
    Module.singleCommandSubmission = null;
    try {
      commands[0] = command;
      queue.submit(commands);
    } finally {
      // An idle argument array must not retain a submitted GPU command buffer.
      commands[0] = null;
      if (!Module.singleCommandSubmission) Module.singleCommandSubmission = commands;
    }
  },
  // A queued GPU field can survive a late animation callback. After seeing
  // a steady 60 Hz display, give that field one more chance to reach the
  // canvas. A timer can cover only one refresh. Only a real callback can arm it.
  $ps2webSurfacePresenter: function (frames, clock, draw) {
    var period = 1000 / 60;
    var timer,
      previous,
      expected,
      covered = false,
      primed = false,
      steady = 0;
    function active() {
      return !Module.paused && !Module.failed && !Module.stoppedForReload;
    }
    function release() {
      var ack = Module.surfaceAck;
      Module.surfaceAck = undefined;
      if (ack) ack();
      var wake = Module.surfaceYield;
      Module.surfaceYield = undefined;
      if (wake) wake();
    }
    // Rendering and uploads use the same worker as the canvas. Check at a
    // safe boundary as well, in case the next slice would delay both wakes.
    function submitIfDue() {
      if (timer === undefined || Module.surfaceFrames !== frames || !frames.length || !active()) return;
      var now = performance.now();
      if (now < expected || now - Module.surfacePresentedAt < period - 0.4 || !draw()) return;
      covered = true;
      clearTimeout(timer);
      timer = undefined;
      release();
    }
    function backup() {
      submitIfDue();
      timer = undefined;
    }
    Module.presentIfDue = submitIfDue;
    function present(stamp) {
      if (Module.surfaceFrames !== frames) return;
      if (timer !== undefined) {
        clearTimeout(timer);
        timer = undefined;
      }
      if (!active()) {
        clock.reset();
        previous = undefined;
        steady = 0;
        covered = false;
      } else {
        if (frames.length >= 2) primed = true;
        if (primed && clock.due(stamp)) {
          // A delayed callback may still name the refresh that the timer
          // served. If the browser skipped it, the next stamp is a full tick later.
          var skip =
            covered &&
            (stamp < expected + period / 2 || performance.now() - Module.surfacePresentedAt < period * 0.6);
          var sent = !skip && draw();
          if (covered || sent) clock.presented(stamp);
          // The clock defaults to 60 before calibration. Also check real
          // intervals so slow / high-refresh displays never get speculative draws.
          if (
            (sent || covered) &&
            Math.abs(stamp - previous - period) < 2 &&
            Math.abs(clock.refreshInterval() - period) <= 0.25
          ) {
            if (++steady >= 8) {
              expected = stamp + period;
              var deadline = Math.max(expected + 1.55, Module.surfacePresentedAt + period);
              timer = setTimeout(backup, Math.max(1, Math.ceil(deadline - performance.now())));
            }
          } else steady = 0;
          covered = false;
        }
        previous = stamp;
      }
      requestAnimationFrame(present);
      release();
    }
    requestAnimationFrame(present);
  },
  // BEGIN SHARED FRAME CLOCK
  $ps2webFrameClock: function () {
    var period = 1000 / 60;
    var next = 0,
      lastRefresh = null,
      refreshPeriod = 0;
    var sampleTime = 0,
      sampleTicks = 0,
      sampleCount = 0,
      minSampleTicks = 999,
      ticksSincePresented = 0,
      followDisplay = false;
    var haveAverage = false;
    return {
      refreshInterval: function () {
        return refreshPeriod || period;
      },
      due: function (now) {
        var elapsed = lastRefresh === null ? 0 : now - lastRefresh;
        lastRefresh = now;
        var ticks = 1;
        if (elapsed > 0 && elapsed < period * 2) {
          if (!refreshPeriod) {
            // Seed the estimate without counting this potentially partial
            // interval as evidence for the display rate.
            refreshPeriod = elapsed;
          } else {
            ticks = Math.max(1, Math.round(elapsed / refreshPeriod));
            sampleTime += elapsed;
            sampleTicks += ticks;
            ++sampleCount;
            if (ticks < minSampleTicks) minSampleTicks = ticks;
            // A tiny seed can predict many ticks per callback. Require
            // enough real observations to detect that submultiple.
            if (sampleTicks >= 16 && sampleCount >= 6) {
              // Firefox timestamps can vary by ~1 ms at a steady refresh rate.
              // Average several refreshes before selecting a display multiple.
              // If every callback in the window was >= 2x the old estimate (e.g.
              // an adaptive 120 Hz display stepping down to 60 Hz), re-anchor to
              // the actual callback period instead of locking onto the submultiple.
              var measured = minSampleTicks >= 2 ? sampleTime / sampleCount : sampleTime / sampleTicks;
              // A short burst of late/early timestamps must not repeatedly
              // switch a steady 120 Hz display into fractional pacing.
              // Adopt a real display-rate change promptly, while damping
              // smaller timestamp fluctuations within the same display mode.
              refreshPeriod =
                !haveAverage || Math.abs(measured - refreshPeriod) > refreshPeriod * 0.1
                  ? measured
                  : refreshPeriod * 0.75 + measured * 0.25;
              haveAverage = true;
              sampleTime = sampleTicks = sampleCount = 0;
              minSampleTicks = 999;
            }
          }
        } else {
          sampleTime = sampleTicks = sampleCount = 0;
          minSampleTicks = 999;
          if (elapsed >= period * 2) {
            // Keep a calibrated 60 Hz estimate across one short stall.
            // Otherwise a following 33.33 ms gap can be mistaken for a
            // 30 Hz display and disable the presenter's spacing guard.
            if (!haveAverage || Math.abs(refreshPeriod - period) > 0.3 || elapsed > 3 * period + 1)
              refreshPeriod = 0;
            next = 0;
            haveAverage = false;
          }
        }
        ticksSincePresented += ticks;
        var multiple = Math.max(1, Math.round(period / refreshPeriod));
        followDisplay =
          refreshPeriod > 0 &&
          (refreshPeriod >= period - 0.25 || Math.abs(multiple * refreshPeriod - period) < 0.25);
        // Count refreshes near 60/120/180/240 Hz. Absolute 60 Hz deadlines
        // would periodically add a refresh on a nominal 120.005 Hz display.
        return followDisplay ? ticksSincePresented >= multiple : now + 0.5 >= next;
      },
      presented: function (now) {
        // Preserve fractional deadlines at rates such as 90/144 Hz. Rounding
        // every deadline up to a refresh would turn 60 fps into 48 at 144 Hz.
        // Restart after a pause/stall rather than draining images in a burst.
        next = followDisplay || !next || now - next >= period ? now + period : next + period;
        ticksSincePresented = 0;
      },
      reset: function () {
        lastRefresh = null;
        next = refreshPeriod = sampleTime = sampleTicks = sampleCount = ticksSincePresented = 0;
        minSampleTicks = 999;
        haveAverage = false;
      },
    };
  },
  // END SHARED FRAME CLOCK
});
