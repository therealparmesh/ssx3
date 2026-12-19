// Executes the asset-free C++ fixture against the actual GS renderer and shaders.
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const puppeteer = require(process.env.PUPPETEER_MODULE || 'puppeteer-core');
const kind = process.env.SSX3_TEST_BROWSER || 'firefox';
assert(['chrome', 'firefox'].includes(kind));
const base = new URL(process.env.SSX3_TEST_URL || 'http://127.0.0.1:8722/gpu_copy_readback.html');
const output = process.env.SSX3_TEST_OUTPUT || 'build/gpu-copy-readback';
// Compare the hot raster address calculation with the transfer path for
// every GS format, including page crossings, sub-word shifts and VRAM wrap.
async function checkFormats(page) {
  const shader = fs.readFileSync(path.join(__dirname, '../runtime/src/gs/gpu/gs.wgsl'), 'utf8');
  const mismatches = await page.evaluate(async (source) => {
    const device = qaDevice;
    device.pushErrorScope('validation');
    const module = device.createShaderModule({
      code:
        source +
        `
@compute @workgroup_size(64)
fn check_formats(@builtin(global_invocation_id) id: vec3u) {
    let psm = id.x;
    let bw = id.y;
    let bp = 16383u - id.z;
    let f = fmt_of(psm, bp, bw);
    for (var i = 0u; i < 64u; i++) {
        let x = i * 17u + id.z;
        let y = id.z * 31u + i;
        let a = locate(psm, bp, bw, x, y);
        let b = addr(f, x, y);
        if (a.word != b.word || a.shift != b.shift || a.mask != b.mask) {
            atomicAdd(&vram[psm], 1u);
        }
    }
}`,
    });
    const pipeline = await device.createComputePipelineAsync({
      layout: 'auto',
      compute: { module, entryPoint: 'check_formats' },
    });
    const usage = GPUBufferUsage;
    // Distinct synthetic offsets make a wrong table selection observable.
    const values = Uint32Array.from({ length: 28672 + 128 * 128 }, (_, i) => i * 13);
    const tables = device.createBuffer({ size: values.byteLength, usage: usage.STORAGE | usage.COPY_DST });
    const counts = device.createBuffer({ size: 256, usage: usage.STORAGE | usage.COPY_SRC });
    const result = device.createBuffer({ size: 256, usage: usage.MAP_READ | usage.COPY_DST });
    device.queue.writeBuffer(tables, 0, values);
    const encoder = device.createCommandEncoder();
    const pass = encoder.beginComputePass();
    pass.setPipeline(pipeline);
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: pipeline.getBindGroupLayout(0),
        entries: [counts, tables].map((buffer, binding) => ({ binding, resource: { buffer } })),
      })
    );
    pass.dispatchWorkgroups(1, 64, 16);
    pass.end();
    encoder.copyBufferToBuffer(counts, 0, result, 0, 256);
    device.queue.submit([encoder.finish()]);
    const error = await device.popErrorScope();
    if (error) throw Error(error.message);
    await result.mapAsync(GPUMapMode.READ);
    const failures = Array.from(new Uint32Array(result.getMappedRange()));
    for (const buffer of [tables, counts, result]) buffer.destroy();
    return failures;
  }, shader);
  assert.deepEqual(mismatches, Array(64).fill(0), 'Mismatch by GS pixel format');
}

let browser;
(async () => {
  fs.mkdirSync(output, { recursive: true });
  browser = await puppeteer.launch(
    kind === 'firefox'
      ? {
          browser: 'firefox',
          executablePath: process.env.FIREFOX_EXECUTABLE || '/usr/bin/firefox',
          headless: false,
          extraPrefsFirefox: { 'dom.webgpu.enabled': true },
        }
      : {
          browser: 'chrome',
          executablePath: process.env.CHROMIUM_EXECUTABLE || '/usr/bin/chromium',
          headless: false,
          args: ['--enable-unsafe-webgpu', '--enable-features=Vulkan'],
        }
  );
  const results = [],
    modes = [
      'normal',
      'compute-loss',
      'delayed-loss',
      'hw-loss',
      'staged',
      'scale2',
      'scale3',
      'negative-constant',
      'negative-varying',
      'negative-setup',
      'negative-coverage',
      'negative-decode',
      'negative-decoded-raster',
      'negative-decode-capacity',
      'read-failure',
    ];
  if (process.env.SSX3_GPU_TEST_PROFILE === '1') modes.push('profile');
  for (const mode of modes) {
    const page = await browser.newPage(),
      errors = [];
    page.on('pageerror', (error) => errors.push(error.message));
    await page.evaluateOnNewDocument((fault) => {
      // Firefox also installs init scripts in the initial, insecure blank tab.
      if (typeof GPUAdapter === 'undefined') return;
      window.qaTestDeviceLoss = fault === 'compute-loss' || fault === 'delayed-loss';
      window.qaTestHwDeviceLoss = fault === 'hw-loss';
      if (window.qaTestHwDeviceLoss) {
        window.qaHwLoss = Object.fromEntries(
          ['beforeLoss', 'recoveredDisplay', 'computeTransition'].map((phase) => [
            phase,
            { hw_vs: 0, hw_display: 0, rt_to_vram: 0 },
          ])
        );
        for (const [method, shaderStage, encoder] of [
          ['createRenderPipeline', 'vertex', GPURenderPassEncoder.prototype],
          ['createComputePipeline', 'compute', GPUComputePassEncoder.prototype],
        ]) {
          const pipelines = new WeakMap();
          const createPipeline = GPUDevice.prototype[method];
          GPUDevice.prototype[method] = function (descriptor) {
            const pipeline = createPipeline.call(this, descriptor);
            const entry = descriptor[shaderStage].entryPoint;
            if (entry === 'hw_vs' || entry === 'hw_display' || entry === 'rt_to_vram')
              pipelines.set(pipeline, entry);
            return pipeline;
          };
          const setPipeline = encoder.setPipeline;
          encoder.setPipeline = function (pipeline) {
            const phase = window.qaHwLossPhase;
            const entry = pipelines.get(pipeline);
            if (phase && entry) ++qaHwLoss[phase][entry];
            return setPipeline.call(this, pipeline);
          };
        }
      }
      window.qaDelayedLoss = fault === 'delayed-loss';
      window.qaDevices = 0;
      window.qaBuffers = [];
      window.qaCheckpointReadFailures = 0;
      const buffers = new WeakMap(),
        createBuffer = GPUDevice.prototype.createBuffer;
      const destroyBuffer = GPUBuffer.prototype.destroy,
        mapBuffer = GPUBuffer.prototype.mapAsync;
      GPUDevice.prototype.createBuffer = function (descriptor) {
        if (
          fault === 'negative-decode-capacity' &&
          descriptor.usage === GPUBufferUsage.STORAGE &&
          descriptor.size === 16 * 1024 * 1024
        ) {
          descriptor = { ...descriptor, size: 4 * 1024 * 1024 };
          ++qaConstantFaults;
        }
        const buffer = createBuffer.call(this, descriptor);
        const record = {
          size: descriptor.size,
          usage: descriptor.usage,
          maxRead: 0,
          minRead: 0,
          destroyed: false,
        };
        qaBuffers.push(record);
        buffers.set(buffer, record);
        return buffer;
      };
      GPUBuffer.prototype.destroy = function () {
        const record = buffers.get(this);
        if (record) record.destroyed = true;
        return destroyBuffer.call(this);
      };
      GPUBuffer.prototype.mapAsync = function (mode, offset = 0, size = this.size - offset) {
        const record = buffers.get(this);
        if (record && mode & GPUMapMode.READ) {
          record.maxRead = Math.max(record.maxRead, size);
          record.minRead = Math.min(record.minRead || size, size);
        }
        return mapBuffer.call(this, mode, offset, size);
      };
      window.qaConstantFaults = 0;
      window.qaTestReadFailures = fault === 'read-failure';
      const getRange = GPUBuffer.prototype.getMappedRange;
      window.qaExpectedReadFailures = 0;
      GPUBuffer.prototype.getMappedRange = function (...args) {
        if (window.qaProbe?.failNextRead) {
          qaProbe.failNextRead = false;
          ++qaExpectedReadFailures;
          throw new Error('Controlled mapped read failure');
        }
        const fullCheckpoint = 4194304 + 2048;
        if (
          fault === 'delayed-loss' &&
          !qaCheckpointReadFailures &&
          buffers.get(this)?.maxRead === fullCheckpoint &&
          args[1] < fullCheckpoint
        ) {
          ++qaCheckpointReadFailures;
          throw new Error('Controlled partial checkpoint read failure');
        }
        return getRange.apply(this, args);
      };
      if (fault?.startsWith('negative-') && fault !== 'negative-decode-capacity') {
        const createShaderModule = GPUDevice.prototype.createShaderModule;
        GPUDevice.prototype.createShaderModule = function (descriptor) {
          const fixed =
            fault === 'negative-decoded-raster'
              ? 'if (DECODED_ONLY || s.dec != 0xFFFFFFFFu) {'
              : fault === 'negative-coverage'
                ? 'return select(w > 0.0, w >= 0.0, inclusive != 0u);'
                : fault === 'negative-setup'
                  ? 'let s = load_setup(setups + (packed & 65535u) * SETUP_WORDS);'
                  : fault === 'negative-decode'
                    ? 'decoded[data[rec + 1u] + local_i] = convert(s, load_at(addr(s.tf, x, y), 0u));'
                    : 'return select(value, a, (a == b) & (a == c));';
          const broken =
            fault === 'negative-decoded-raster'
              ? 'if (DECODED_ONLY) { return 0u; } if (s.dec != 0xFFFFFFFFu) {'
              : fault === 'negative-coverage'
                ? 'return w > 0.0;'
                : fault === 'negative-setup'
                  ? 'let s = load_setup(setups + (packed & 65535u) * SETUP_WORDS); if (s.fbmsk == 0x00ff00ffu) { continue; }'
                  : fault === 'negative-decode'
                    ? 'decoded[data[rec + 1u] + local_i] = 0u;'
                    : fault === 'negative-varying'
                      ? 'return a;'
                      : 'return value;';
          if (descriptor.code.includes(fixed)) {
            descriptor = { ...descriptor, code: descriptor.code.replace(fixed, broken) };
            ++qaConstantFaults;
          }
          return createShaderModule.call(this, descriptor);
        };
      }
      window.qaGpu = { encoders: 0, commandBuffers: 0, submissions: 0, computePasses: 0, copies: 0 };
      const request = GPUAdapter.prototype.requestDevice;
      GPUAdapter.prototype.requestDevice = async function () {
        const device = await request.apply(this, arguments);
        ++qaDevices;
        window.qaDevice = device;
        if (window.qaDelayedLoss && qaDevices === 1) {
          // Reject real maps immediately but deliver the notification later.
          const lost = device.lost.then(
            (info) => new Promise((resolve) => setTimeout(() => resolve(info), 80))
          );
          Object.defineProperty(device, 'lost', { value: lost });
        }
        device.pushErrorScope('validation');
        return device;
      };
      for (const [prototype, key, field] of [
        [GPUDevice.prototype, 'createCommandEncoder', 'encoders'],
        [GPUCommandEncoder.prototype, 'finish', 'commandBuffers'],
        [GPUQueue.prototype, 'submit', 'submissions'],
        [GPUCommandEncoder.prototype, 'beginComputePass', 'computePasses'],
        [GPUCommandEncoder.prototype, 'copyBufferToBuffer', 'copies'],
      ]) {
        const original = prototype[key];
        prototype[key] = function () {
          ++qaGpu[field];
          return original.apply(this, arguments);
        };
      }
    }, mode);
    const url = new URL(base);
    const scale = mode === 'scale3' ? 3 : mode === 'scale2' ? 2 : 1;
    url.search =
      mode === 'staged' ? '?staged' : scale > 1 ? '?scale=' + scale : mode === 'profile' ? '?profile' : '';
    await page.goto(url.href, { waitUntil: 'domcontentloaded', timeout: 30000 });
    await page.waitForFunction(() => qaProbe.result || qaProbe.errors.length, { timeout: 60000 });
    const result = await page.evaluate(async () => ({
      devices: qaDevices,
      native: qaProbe.result,
      errors: qaProbe.errors,
      messages: qaProbe.messages,
      gpu: qaGpu,
      hwLoss: window.qaHwLoss,
      constantFaults: qaConstantFaults,
      expectedReadFailures: qaExpectedReadFailures,
      checkpointReadFailures: qaCheckpointReadFailures,
      validation: await qaDevice.popErrorScope(),
      uploads: Module.uploadBuffers?.stats,
      buffers: qaBuffers,
      profileBytes: FS.analyzePath('/profile.txt').exists ? FS.readFile('/profile.txt').length : 0,
      futures: Object.keys(WebGPU.Internals.futures).length,
    }));
    result.browser = kind;
    result.mode = mode;
    result.pageErrors = errors;
    results.push(result);
    fs.writeFileSync(path.join(output, 'results.json'), JSON.stringify(results, null, 2));
    assert.equal(result.validation, null);
    if (mode.startsWith('negative-')) {
      assert.equal(result.constantFaults, 1, 'Inject the selected fault into the real shader');
      assert.equal(result.native, null);
      assert(
        result.errors.some((text) =>
          text.includes(
            mode === 'negative-coverage'
              ? 'PROBE_FAIL: Exact triangle coverage and untouched pixels'
              : mode === 'negative-setup'
                ? 'PROBE_FAIL: Disjoint triangle setups and untouched pixels remain exact'
                : mode === 'negative-varying'
                  ? 'PROBE_FAIL: Varying red and constant green/blue remain exact'
                  : mode === 'negative-decode' || mode === 'negative-decoded-raster'
                    ? 'PROBE_FAIL: Decoded texture pixels remain exact'
                    : mode === 'negative-decode-capacity'
                      ? 'PROBE_FAIL: Decoded capacity and fallback pixels remain exact'
                      : 'PROBE_FAIL: GS fade and modulation pixels'
          )
        ),
        'Detect wrong color pixels with valid GPU operations'
      );
      await page.evaluate(() => {
        Module.onHalt = () => {};
        Module.uploadBuffers?.dispose();
        qaDevice.destroy();
      });
      await page.close();
      console.log('PASS', mode, 'incorrect shader behavior rejected');
      continue;
    }
    assert.deepEqual(result.errors, []);
    assert.deepEqual(errors, []);
    assert.equal(result.native?.passed, true);
    const recovery = mode === 'compute-loss' || mode === 'delayed-loss' || mode === 'hw-loss';
    assert.equal(result.devices, recovery ? 2 : 1);
    if (mode === 'hw-loss') {
      const { beforeLoss, recoveredDisplay, computeTransition } = result.hwLoss;
      assert(beforeLoss.hw_vs > 0, 'Draw into hardware render targets before losing the device');
      assert(beforeLoss.hw_display > 0, 'Read directly from the dirty hardware color target before loss');
      assert.equal(beforeLoss.rt_to_vram, 0, 'Leave the hardware targets dirty at device loss');
      assert(
        recoveredDisplay.hw_vs > 0,
        'Draw hardware triangles during recovery and pending command replay'
      );
      assert(recoveredDisplay.hw_display > 0, 'Read directly from the recovered hardware color target');
      assert(computeTransition.rt_to_vram > 0, 'Export hardware targets during the compute transition');
    }
    if (mode === 'compute-loss' || mode === 'delayed-loss')
      assert(
        result.buffers.some((b) => b.maxRead === 4194304 + 2048 && b.minRead < b.maxRead),
        'Exercise full and partial VRAM checkpoints on the same buffer'
      );
    assert.equal(result.checkpointReadFailures, mode === 'delayed-loss' ? 1 : 0);
    assert.equal(result.native.frames, 64);
    assert.equal(result.native.scale, scale);
    assert.equal(result.native.synchronous, true);
    assert.equal(result.native.modulationCases, 4);
    assert.equal(result.native.fadeCases, 3);
    assert.equal(result.native.constantAlphaCases, 1);
    assert.equal(result.native.varyingColorCases, 3);
    assert.equal(result.native.varyingLineCases, 3);
    assert.equal(result.native.disjointSetupSamples, 6);
    assert.equal(result.native.coveragePixels, 6 * 32 * 16 * scale * scale);
    assert.equal(result.native.combinedFadeTint, true);
    assert.equal(result.native.decodedTextureCases, 5);
    assert.equal(result.native.failedReadbackCases, mode === 'read-failure' ? 2 : 0);
    assert.equal(result.expectedReadFailures, mode === 'read-failure' ? 2 : 0);
    assert(result.native.nonzeroSourceOffset >= 8192);
    const readers = result.buffers.filter((buffer) => buffer.usage === 9 && buffer.maxRead);
    const largestRead = Math.max(...readers.map((buffer) => buffer.maxRead));
    assert(
      readers.every((buffer) => buffer.size <= largestRead * 2),
      'Readback storage must follow actual read sizes instead of reserving maximum VRAM'
    );
    assert(
      readers.some((buffer) => buffer.destroyed),
      'Retired asynchronous readback buffers must be explicitly destroyed'
    );
    if (mode === 'staged') assert(result.uploads.staged > 0, 'Exercise actual mapped staging');
    if (mode === 'profile')
      assert(result.profileBytes > 0, 'Profiling test requires GPU timestamp-query support');
    if (mode === 'normal') await checkFormats(page);
    console.log(
      'PASS',
      mode,
      JSON.stringify({ native: result.native, gpu: result.gpu, hwLoss: result.hwLoss })
    );
    // Destroy only the device created by this fixture, after collecting errors.
    await page.evaluate(() => {
      Module.onHalt = () => {};
      Module.uploadBuffers?.dispose();
      qaDevice.destroy();
    });
    await page.close();
  }
  await browser.close();
  browser = null;
})()
  .catch((error) => {
    console.error(error);
    process.exitCode = 1;
  })
  .finally(async () => {
    if (browser) await browser.close();
  });
