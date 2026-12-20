const fs = require('fs'),
  path = require('path'),
  assert = require('assert/strict');
const p = require(process.env.PUPPETEER_MODULE || 'puppeteer-core');
const os = require('os');
const output = process.env.SSX3_TEST_OUTPUT || fs.mkdtempSync(path.join(os.tmpdir(), 'ssx3-layout-'));
fs.mkdirSync(output, { recursive: true });
const source = path.resolve(__dirname, '..');
const errors = [],
  warnings = [],
  checks = [];
let browser, page;
async function frames(n) {
  const from = await page.evaluate(() => Module._ps2web_frames());
  await page.waitForFunction(
    (target) => Module.failed || Module._ps2web_frames() >= target,
    { timeout: Math.max(30000, n * 50) },
    from + n
  );
  assert(!(await page.evaluate(() => !!Module.failed)));
}
async function query() {
  return page.evaluate(
    () =>
      new Promise((resolve, reject) => {
        const id = crypto.randomUUID(),
          w = qaRuntimeWorker,
          t = setTimeout(() => reject(Error('Observer timeout')), 10000);
        function reply({ data }) {
          if (data?.qaInputReply !== id) return;
          clearTimeout(t);
          w.removeEventListener('message', reply);
          data.error ? reject(Error(data.error)) : resolve(data.result);
        }
        w.addEventListener('message', reply);
        w.postMessage({ qaInput: true, id });
      })
  );
}
async function shot(name) {
  await page.screenshot({ path: path.join(output, name + '.png') });
}
async function geometry() {
  return page.evaluate(() => {
    const r = (id) => {
      const e = document.getElementById(id),
        b = e.getBoundingClientRect();
      return { x: b.x, y: b.y, w: b.width, h: b.height, scroll: e.scrollHeight, client: e.clientHeight };
    };
    return {
      width: innerWidth,
      height: innerHeight,
      overflow: document.documentElement.scrollWidth > innerWidth,
      bodyTouch: document.body.classList.contains('touch'),
      canvas: r('canvas'),
      stage: r('stage'),
      bar: r('bar'),
      panel: r('panel'),
      options: r('settings-menu'),
    };
  });
}
(async () => {
  browser = await p.launch({
    executablePath: process.env.CHROMIUM_EXECUTABLE || '/usr/bin/chromium',
    headless: false,
    args: ['--enable-unsafe-webgpu', '--enable-features=Vulkan'],
    defaultViewport: { width: 390, height: 844, hasTouch: true, isMobile: true, deviceScaleFactor: 1 },
  });
  page = await browser.newPage();
  page.on('pageerror', (e) => errors.push(e.message));
  page.on('console', (m) => {
    if (m.type() === 'error') errors.push(m.text());
    if (m.type() === 'warn') warnings.push(m.text());
  });
  const observer = fs.readFileSync(path.join(source, 'tests/browser_gamepad/worker_observer.js'), 'utf8');
  await page.evaluateOnNewDocument((code) => {
    const Native = Worker;
    window.Worker = class extends Native {
      constructor(url, options) {
        if (options?.name !== 'ssx3-runtime') {
          super(url, options);
          return;
        }
        let actual = url;
        if (String(url).includes('game-runtime-worker.js'))
          actual = URL.createObjectURL(
            new Blob(['const QA_BASE=' + JSON.stringify(new URL('.', url).href) + ';\n' + code], {
              type: 'application/javascript',
            })
          );
        super(actual, options);
        if (String(url).includes('game-runtime-worker.js')) window.qaRuntimeWorker = this;
      }
    };
  }, observer);
  const url = new URL(process.env.SSX3_TEST_URL || 'http://127.0.0.1:8730/');
  url.searchParams.set('nocard', '1');
  await page.bringToFront();
  await page.goto(url.href);
  assert.equal(await page.title(), 'SSX 3');
  await page.waitForFunction(() => Module.failed || !document.getElementById('start').disabled, {
    timeout: 120000,
  });
  assert(!(await page.evaluate(() => !!Module.failed)));
  assert((await geometry()).bodyTouch);
  await query();
  assert.equal(await page.evaluate(() => document.activeElement.id), 'start');
  await shot('portrait-ready');
  checks.push({ label: 'portrait-ready', geometry: await geometry() });
  await page.keyboard.press('Enter');
  await frames(180);
  await page.click('#pause');
  await page.waitForFunction(() => Module._ps2web_pause_ready());
  // Connection feedback works while paused; no polling DOM writes once unchanged.
  await page.evaluate(() => {
    window.qaPads = [{ index: 0, connected: true, buttons: [], axes: [0, 0, 0, 0] }];
    Object.defineProperty(navigator, 'getGamepads', { configurable: true, value: () => qaPads });
    dispatchEvent(new Event('gamepadconnected'));
  });
  assert.equal(await page.$eval('#controller-status', (e) => e.textContent), 'Controller connected');
  await page.evaluate(() => {
    qaPads.push({ index: 1, connected: true, buttons: [], axes: [0, 0, 0, 0] });
    dispatchEvent(new Event('gamepadconnected'));
  });
  assert.equal(await page.$eval('#controller-options', (e) => e.textContent), '2 controllers connected');
  await page.evaluate(() => {
    qaPads = [];
    dispatchEvent(new Event('gamepaddisconnected'));
  });
  assert.match(await page.$eval('#controller-status', (e) => e.textContent), /Connect a controller/);
  checks.push({ label: 'paused-controller-feedback', passed: true });
  for (const [name, width, height] of [
    ['small-portrait', 320, 568],
    ['portrait', 390, 844],
    ['iphone14-browser-portrait', 390, 658],
    ['short-landscape', 568, 320],
    ['landscape', 844, 390],
    ['tablet', 768, 1024],
  ]) {
    await page.setViewport({
      width,
      height,
      hasTouch: true,
      isMobile: true,
      deviceScaleFactor: name.startsWith('iphone14') ? 3 : 1,
    });
    await page.waitForFunction(
      () => Math.abs(canvas.clientWidth - document.getElementById('stage').clientWidth) <= 1
    );
    const controls = await page.evaluate(() =>
      Object.fromEntries(
        ['.stick', '.dpad', '.face'].map((selector) => {
          const r = document.querySelector(selector).getBoundingClientRect();
          return [selector, { x: r.x, y: r.y, w: r.width, h: r.height }];
        })
      )
    );
    const stick = controls['.stick'],
      dpad = controls['.dpad'],
      face = controls['.face'];
    assert(dpad.x >= stick.x + stick.w + 6, name + ' D-pad must be to the right of joystick');
    assert(
      Math.abs(stick.y + stick.h / 2 - (dpad.y + dpad.h / 2)) < 1,
      name + ' movement controls must share a row'
    );
    assert(stick.x >= 0 && dpad.x + dpad.w <= face.x, name + ' movement controls overlap action buttons');
    assert(dpad.y + dpad.h <= height && stick.y + stick.h <= height, name + ' movement controls clipped');
    if (height > width) {
      const compact = await page.evaluate(() => {
        const box = (s) => document.querySelector(s).getBoundingClientRect();
        const root = box('#touch'),
          mid = box('.cluster.mid'),
          movement = box('.movement'),
          face = box('.face');
        const left = box('.cluster.left'),
          right = box('.cluster.right');
        return {
          top: mid.top - root.top,
          bottom: root.bottom - Math.max(left.bottom, right.bottom),
          alignment: Math.abs(movement.top + movement.height / 2 - face.top - face.height / 2),
        };
      });
      assert(compact.top <= 12, name + ' excessive space above controller');
      assert(compact.bottom <= 12, name + ' excessive space below controller');
      assert(compact.alignment < 1, name + ' movement and face controls must align');
    }
    if (name.startsWith('iphone14')) {
      await page.waitForFunction(
        () =>
          Module.workerCanvasWidth === canvas.clientWidth &&
          Math.abs(Module.workerCanvasHeight - canvas.clientHeight) <= 1
      );
      checks.push({
        label: 'iphone14-dpr3-bounded-output',
        passed: true,
        output: await page.evaluate(() => ({
          dpr: devicePixelRatio,
          width: Module.workerCanvasWidth,
          height: Module.workerCanvasHeight,
        })),
      });
    }
    const g = await geometry();
    assert(!g.overflow, name + ' horizontal overflow');
    assert(g.bar.y + g.bar.h <= height + 1, name + ' toolbar clipped');
    assert(g.panel.x >= 0 && g.panel.x + g.panel.w <= width + 1);
    assert(g.panel.y >= 0 && g.panel.y + g.panel.h <= height + 1);
    await page.click('#overlay-options');
    await page.waitForFunction(() => document.getElementById('settings').open);
    const o = (await geometry()).options;
    assert(o.x >= 0 && o.x + o.w <= width + 1, name + ' options width');
    assert(o.y >= 0 && o.y + o.h <= height + 1, name + ' options height');
    if (name === 'short-landscape') {
      await page.$eval('#settings-menu', (e) => (e.scrollTop = 0));
      const scrollCdp = await page.createCDPSession(),
        x = o.x + o.w - 12,
        y = o.y + o.h - 24;
      await scrollCdp.send('Input.dispatchTouchEvent', {
        type: 'touchStart',
        touchPoints: [{ x, y, id: 91 }],
      });
      for (let n = 1; n <= 8; n++) {
        await scrollCdp.send('Input.dispatchTouchEvent', {
          type: 'touchMove',
          touchPoints: [{ x, y: y - n * 14, id: 91 }],
        });
        await new Promise((r) => setTimeout(r, 20));
      }
      await scrollCdp.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
      await page.waitForFunction(() => document.getElementById('settings-menu').scrollTop > 0, {
        timeout: 3000,
      });
      checks.push({ label: 'real-touch-options-scroll', passed: true });
      await scrollCdp.detach();
    }
    await page.$eval('#settings-menu', (e) => (e.scrollTop = e.scrollHeight));
    await shot(name + '-options');
    checks.push({ label: name, geometry: g, options: o });
    await page.evaluate(() => (document.getElementById('settings').open = false));
  }
  // Rapid real touch presses must reach the native worker and release cleanly.
  await page.setViewport({ width: 390, height: 844, hasTouch: true, isMobile: true, deviceScaleFactor: 1 });
  await page.click('#start');
  await frames(30);
  const stress = await page.createCDPSession();
  for (let i = 0; i < 80; ++i) {
    const pos = await page.$eval(i % 2 ? '.sq' : '.cr', (e) => {
      const r = e.getBoundingClientRect();
      return { x: r.x + r.width / 2, y: r.y + r.height / 2 };
    });
    await stress.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ ...pos, id: 77 }] });
    if (i % 10 === 0)
      assert((await query()).pads[0][0] & (i % 2 ? 0x8000 : 0x4000), 'Repeated touch press lost');
    await stress.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
  }
  await frames(15);
  assert.deepEqual((await query()).pads[0], [0, 128, 128, 128, 128]);
  assert.equal(await page.evaluate(() => fingers.size), 0);
  // A held face button and a moving thumb must not force layout for every sample.
  const points = await page.evaluate(() => {
    const center = (selector, id) => {
      const r = document.querySelector(selector).getBoundingClientRect();
      return { x: r.x + r.width / 2, y: r.y + r.height / 2, id };
    };
    const points = [center('.stick', 1), center('.cr', 2), center('.sq', 2)];
    const stick = document.querySelector('.stick');
    const rect = stick.getBoundingClientRect.bind(stick),
      hit = document.elementFromPoint.bind(document);
    window.qaReads = { rect: 0, hit: 0 };
    stick.getBoundingClientRect = () => {
      ++window.qaReads.rect;
      return rect();
    };
    document.elementFromPoint = (...args) => {
      ++window.qaReads.hit;
      return hit(...args);
    };
    return points;
  });
  const [thumb, held, slide] = points;
  const gesture = (type, touchPoints) => stress.send('Input.dispatchTouchEvent', { type, touchPoints });
  await gesture('touchStart', [thumb, held]);
  for (let i = 0; i < 40; ++i)
    await gesture('touchMove', [{ ...thumb, x: thumb.x + (i % 2 ? 27 : -27) }, held]);
  const steering = (await query()).pads[0];
  assert.equal(steering[0], 0x4000);
  assert(steering[1] > 128);
  const reads = await page.evaluate(() => {
    delete document.querySelector('.stick').getBoundingClientRect;
    delete document.elementFromPoint;
    return window.qaReads;
  });
  assert(reads.rect <= 2 && reads.hit <= 4, JSON.stringify(reads));
  await gesture('touchMove', [thumb, slide]);
  assert.equal((await query()).pads[0][0], 0x8000);
  await gesture('touchEnd', []);
  assert.deepEqual((await query()).pads[0], [0, 128, 128, 128, 128]);
  checks.push({ label: 'steer-with-held-button-and-slide', reads, passed: true });
  // TouchEvent.touches spans the document. A contact that began on
  // the canvas must never become a face button while another is held.
  const outside = await page.$eval('#canvas', (el) => {
    const { x, y, width, height } = el.getBoundingClientRect();
    return { x: x + width / 2, y: y + height / 2, id: 1 };
  });
  await gesture('touchStart', [outside]);
  await gesture('touchStart', [outside, slide]);
  await frames(2);
  assert.equal(await page.evaluate(() => fingers.size), 1);
  await gesture('touchMove', [
    { ...held, id: 1 },
    { ...slide, x: slide.x + 7 },
  ]);
  await frames(2);
  assert.equal((await query()).pads[0][0], 0x8000, 'Canvas contact pressed Cross');
  await gesture('touchEnd', []);
  await frames(2);
  assert.equal(await page.evaluate(() => fingers.size), 0);
  assert.equal((await query()).pads[0][0], 0);
  checks.push({ label: 'ignore-canvas-contacts-during-pad-gestures', passed: true });

  await stress.detach();
  await shot('portrait-playing');
  await page.click('#pause');
  await page.waitForFunction(() => Module._ps2web_pause_ready());
  checks.push({ label: '80-real-touch-presses-native-input-and-release', passed: true });
  // Use the real touch dispatcher and native input observer before rotating.
  await page.setViewport({ width: 390, height: 844, hasTouch: true, isMobile: true, deviceScaleFactor: 1 });
  await page.click('#start');
  await frames(90);
  const cdp = await page.createCDPSession();
  const cross = await page.$eval('.cr', (e) => {
    const r = e.getBoundingClientRect();
    return { x: r.x + r.width / 2, y: r.y + r.height / 2 };
  });
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ ...cross, id: 1 }] });
  await frames(15);
  let before = await query();
  assert(before.pads[0][0] & 0x4000, 'Touch Cross must reach native input');
  await page.setViewport({ width: 844, height: 390, hasTouch: true, isMobile: true, deviceScaleFactor: 1 });
  await page.waitForFunction(() => Module.paused && Module._ps2web_pause_ready());
  const paused = await query();
  const at = paused.frame;
  await new Promise((r) => setTimeout(r, 250));
  assert.equal((await query()).frame, at, 'Rotation must stop native execution before neutral input');
  assert.deepEqual((await query()).pads[0], [0, 128, 128, 128, 128]);
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
  await shot('rotated-paused');
  checks.push({ label: 'held-touch-rotation-pauses-and-neutralizes', frame: at, passed: true });
  await page.click('#start');
  await frames(60);
  assert.deepEqual((await query()).pads[0], [0, 128, 128, 128, 128]);
  // A browser-canceled touch also pauses instead of releasing a charged jump.
  const button = await page.$eval('.cr', (e) => {
    const r = e.getBoundingClientRect();
    return { x: r.x + r.width / 2, y: r.y + r.height / 2 };
  });
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ ...button, id: 2 }] });
  await frames(10);
  assert((await query()).pads[0][0] & 0x4000);
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchCancel', touchPoints: [] });
  await page.waitForFunction(() => Module.paused && Module._ps2web_pause_ready());
  assert.deepEqual((await query()).pads[0], [0, 128, 128, 128, 128]);
  checks.push({ label: 'touch-cancel-pauses-and-neutralizes', passed: true });
  await page.evaluate(() => {
    window.qaMutations = 0;
    const observer = new MutationObserver((records) => (qaMutations += records.length));
    for (const id of ['controller-status', 'controller-options'])
      observer.observe(document.getElementById(id), { subtree: true, childList: true, attributes: true });
  });
  await page.click('#start');
  await frames(120);
  assert.equal(
    await page.evaluate(() => qaMutations),
    0,
    'Unchanged controller status must not invalidate layout during play'
  );
  await page.click('#pause');
  await page.waitForFunction(() => Module._ps2web_pause_ready());
  checks.push({ label: 'no-steady-controller-dom-writes', passed: true });
  assert.deepEqual(errors, []);
  assert.deepEqual(warnings, []);
  fs.writeFileSync(
    path.join(output, 'result.json'),
    JSON.stringify(
      {
        passed: true,
        checks,
        errors,
        warnings,
        scope:
          'Headed Chromium, emulated touch/viewports; actual compiled game and worker input. No physical-device or performance qualification.',
      },
      null,
      2
    )
  );
  console.log('PASS', checks.length, 'responsive and native-touch checks');
})()
  .catch(async (e) => {
    console.error(e.message);
    if (page) await shot('failure').catch(() => {});
    fs.writeFileSync(
      path.join(output, 'failure.json'),
      JSON.stringify(
        {
          error: e.message,
          geometry: page ? await geometry().catch(() => null) : null,
          checks,
          errors,
          warnings,
        },
        null,
        2
      )
    );
    process.exitCode = 1;
  })
  .finally(async () => {
    if (browser) await browser.close();
  });
