// Exercise the actual submission helper's argument lifetime and exception paths.
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const library = {},
  Module = {};
vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../web/frame-presentation.js'), 'utf8'), {
  Module,
  addToLibrary: (entries) => Object.assign(library, entries),
});
const submit = library.$ps2webSubmitCommand;
const lists = new Set(),
  received = [],
  command = {};
const queue = {
  submit(commands) {
    assert.equal(commands.length, 1);
    lists.add(commands);
    received.push(commands[0]);
    assert.equal(Module.singleCommandSubmission, null, 'The active argument array cannot be borrowed again');
  },
};
for (let i = 0; i < 10000; ++i) submit(queue, command);
assert.equal(lists.size, 1, 'Sequential submissions must reuse one argument array');
assert.equal(received.length, 10000);
assert(received.every((value) => value === command));
assert.equal(Module.singleCommandSubmission[0], null, 'Idle storage must not retain GPU command buffers');

const before = Module.singleCommandSubmission,
  failure = new Error('Queue submission failed');
assert.throws(
  () =>
    submit(
      {
        submit(commands) {
          assert.equal(commands[0], command);
          throw failure;
        },
      },
      command
    ),
  (error) => error === failure
);
assert.equal(Module.singleCommandSubmission, before, 'A throwing submit must return its borrowed array');
assert.equal(before[0], null);

const outer = {},
  inner = {},
  order = [];
let outerList, innerList;
submit(
  {
    submit(commands) {
      outerList = commands;
      submit(
        {
          submit(nested) {
            innerList = nested;
            order.push(nested[0]);
          },
        },
        inner
      );
      assert.equal(commands[0], outer, 'A reentrant call must not overwrite the outer argument');
      order.push(commands[0]);
    },
  },
  outer
);
assert.notEqual(innerList, outerList);
assert.deepEqual(order, [inner, outer]);
assert.equal(outerList[0], null);
assert.equal(innerList[0], null);
assert.equal(Module.singleCommandSubmission, innerList, 'Only one idle array is retained after reentrancy');

assert.throws(
  () =>
    submit(
      {
        submit(commands) {
          submit(
            {
              submit() {
                throw failure;
              },
            },
            inner
          );
        },
      },
      outer
    ),
  (error) => error === failure
);
assert.equal(Module.singleCommandSubmission[0], null, 'Nested exceptions must release command references');
submit(queue, command);
assert.equal(Module.singleCommandSubmission[0], null);
console.log(
  'GPU submission: one-array reuse, exact ordering, cleared references, exceptions and reentrant calls passed'
);

// Replay the production Wasm command layout with non-sequential parameter
// indices. A new pass must bind its first pipeline again after device recovery.
{
  const source = fs.readFileSync(path.join(__dirname, '../runtime/src/gs/gpu/gpu.cpp'), 'utf8');
  const start = source.indexOf('EM_JS(void, ps2_webgpu_encode_pass,');
  assert(start >= 0);
  const body = source.slice(source.indexOf('{', start), source.indexOf('\n});', start) + 2);
  const heap = new Uint32Array(new SharedArrayBuffer(1024));
  const calls = [];
  const pass = {
    setPipeline(pipeline) {
      calls.push(['pipeline', pipeline]);
    },
    setBindGroup(index, group, words, at, count) {
      assert.equal(index, 0);
      assert(group === 'binding' || group === 'ro-binding');
      assert.equal(count, 1);
      calls.push(['bind', group, words[at]]);
    },
    dispatchWorkgroups(x, y, z) {
      calls.push(['dispatch', x, y, z]);
    },
  };
  const objects = [null, pass, 'binding', 'ro-binding', 'upload', 'raster', 'replacement'];
  const encode = vm.runInNewContext(
    '(function(encoder,binding,ro_binding,ro_mask,pipelines,commands,count,stride,offset)' + body + ')',
    { HEAPU32: heap, WebGPU: { getJsObject: (handle) => objects[handle] } }
  );
  heap.set([4, 5], 4);
  heap.set([1, 2, 3, 7, 1, 5, 6, 0, 0, 0, 2, 1, 1, 4, 0, 2], 16);
  const before = heap.slice(0, 32);
  encode(1, 2, 3, 1, 16, 64, 0, 256, 200);
  encode(1, 2, 3, 1, 16, 64, 4, 256, 200);
  assert.deepEqual(heap.slice(0, 32), before);
  heap[5] = 6;
  encode(1, 2, 3, 1, 16, 64, 1, 256, 200);
  assert.deepEqual(calls, [
    ['pipeline', 'raster'],
    ['bind', 'binding', 1792],
    ['dispatch', 2, 3, 1],
    ['bind', 'binding', 0],
    ['dispatch', 5, 6, 1],
    ['pipeline', 'upload'],
    ['bind', 'ro-binding', 256],
    ['pipeline', 'raster'],
    ['bind', 'binding', 512],
    ['pipeline', 'replacement'],
    ['bind', 'binding', 1792],
    ['dispatch', 2, 3, 1],
  ]);
}
