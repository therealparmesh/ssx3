// Exercise the renderer and one-shot storage worker without a disc or a browser.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, '../web/game-runtime-worker.js'), 'utf8');
const filename = '/memcard/Mcd001.ps2';

async function snapshot() {
  const contents = new Uint8Array(8650752);
  contents[42] = 71;
  const entry = { mode: 33206, timestamp: new Date(), contents };
  const files = ['.', '..', 'Mcd001.ps2'];
  let initialize,
    host,
    syncs = 0;
  const scope = {
    Uint8Array,
    Int8Array,
    importScripts() {},
    addEventListener(name, callback) {
      if (name === 'message') initialize = callback;
    },
    ps2WorkerRuntime: {
      fields: [],
      makeStatus() {},
      installHost(worker, session, methods) {
        host = methods;
      },
      transferResult(value, transfer) {
        return structuredClone(value, { transfer });
      },
    },
    FS: {
      readdir(name) {
        assert.equal(name, '/memcard');
        return files;
      },
      syncfs(populate, done) {
        assert.equal(populate, false);
        ++syncs;
        done();
      },
    },
    IDBFS: {
      DB_STORE_NAME: 'fixture-store',
      loadLocalEntry(file, done) {
        assert.equal(file, filename);
        done(null, entry);
      },
    },
  };
  scope.self = scope;
  vm.runInNewContext(source, scope);
  const config = { cardStorageOwned: false };
  await initialize({ data: { type: 'init', config } });
  scope.Module.callMain = () => {};
  host.start();
  await assert.rejects(host.syncCard(true), /not owned/);
  config.cardStorageOwned = true;
  config.noCard = true;
  await assert.rejects(host.syncCard(true), /not owned/);
  config.noCard = false;
  await host.syncCard(false);
  scope.Module.paused = true;
  await host.syncCard(true);
  scope.Module.paused = false;
  files.push('Mcd001.ps2.tmp');
  await host.syncCard(true);
  files.pop();
  assert.equal(syncs, 3);
  const data = await host.syncCard(true);
  assert.equal(syncs, 3);
  assert.equal(data.path, filename);
  assert.equal(data.entry.mode, entry.mode);
  assert.equal(data.entry.timestamp.getTime(), entry.timestamp.getTime());
  assert.equal(contents.byteLength, 8650752, 'Export must still own the live file');
  contents[42] = 88;
  assert.equal(data.entry.contents[42], 71, 'Later game writes cannot change a pending transaction');
  // Native writes use HEAP8. A single large write can leave a signed
  // subarray in MEMFS even though FS.readFile returns unsigned bytes.
  const signed = new Int8Array(contents.length + 16);
  signed[8] = -1;
  signed[signed.length - 9] = -128;
  entry.contents = signed.subarray(8, -8);
  const native = await host.syncCard(true);
  assert.equal(native.entry.contents[0], 255);
  assert.equal(native.entry.contents.at(-1), 128);
  assert.equal(native.entry.contents.buffer.byteLength, contents.length);
  assert.equal(signed[8], -1);
  entry.contents = new Uint16Array(contents.buffer);
  await assert.rejects(host.syncCard(true), /Incomplete/);
  entry.contents = contents.subarray(1);
  await assert.rejects(host.syncCard(true), /Incomplete/);
  return data;
}

function commit(data, outcome) {
  const replies = [];
  let closed = false;
  const transaction = {
    objectStore(store) {
      assert.equal(store, 'fixture-store');
      return {
        put(entry, key) {
          assert.equal(entry, data.entry);
          assert.equal(key, filename);
          if (outcome === 'put') throw new Error('Serialization failed');
        },
      };
    },
  };
  const open = {
    result: {
      transaction(store, mode) {
        assert.equal(store, 'fixture-store');
        assert.equal(mode, 'readwrite');
        return transaction;
      },
      close() {
        closed = true;
      },
    },
  };
  const scope = {
    name: 'ssx3-card',
    indexedDB: {
      open(name) {
        assert.equal(name, '/memcard');
        return open;
      },
    },
    postMessage(value) {
      replies.push(value);
    },
  };
  scope.self = scope;
  vm.runInNewContext(source, scope);
  scope.onmessage({ data });
  if (outcome === 'missing') {
    let aborted = false;
    open.transaction = {
      abort() {
        aborted = true;
      },
    };
    open.onupgradeneeded();
    assert(aborted);
    open.onerror();
    assert.match(replies[0], /open/);
    return;
  }
  open.onsuccess();
  assert(closed);
  if (outcome === 'put') return assert.deepEqual(replies, ['Serialization failed']);
  assert.deepEqual(replies, [], 'put alone cannot acknowledge a save');
  if (outcome === 'abort') {
    transaction.error = new Error('Quota exceeded');
    transaction.onabort();
    assert.deepEqual(replies, ['Quota exceeded']);
  } else {
    transaction.oncomplete();
    assert.deepEqual(replies, [null]);
  }
}

snapshot().then((data) => {
  for (const outcome of ['commit', 'abort', 'put', 'missing']) commit(data, outcome);
  console.log(
    'PASS: live card snapshot ownership, full sync fallback and durable transaction acknowledgement'
  );
});
