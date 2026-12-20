addToLibrary({
  $ps2webUploadBuffers: function (device, bufferedSurface) {
    var records = [],
      buckets = [[], [], [], [], [], []],
      allocated = 0,
      reclaimable = 0,
      closed = false;
    // A direct canvas can use writeBuffer for small submissions. Pay the
    // extra copy and remap only for large geometry uploads on that path.
    var minimum = bufferedSurface ? 256 * 1024 : 1;
    var budget = 16 * 1024 * 1024,
      maximum = 2 * 1024 * 1024;
    var stats = {
      staged: 0,
      bytes: 0,
      fallback: 0,
      maps: 0,
      failures: 0,
      allocatedBytes: 0,
      buffers: 0,
      retired: 0,
    };
    var dispose = function () {
      if (closed) return;
      closed = true;
      for (var c = 0; c < 6; ++c) buckets[c].length = 0;
      reclaimable = 0;
      for (var record of records) if (record) record.buffer.destroy();
    };
    var fail = function () {
      if (!closed) {
        ++stats.failures;
        dispose();
      }
    };
    device.lost.then(dispose, dispose);
    return {
      stats: stats,
      dispose: dispose,
      stage: function (encoder, dataTarget, paramsTarget, heap, data, dataBytes, params, paramsBytes) {
        var total = dataBytes + paramsBytes;
        if (closed || total < minimum || total > maximum) {
          ++stats.fallback;
          return 0;
        }
        var cls = total <= 65536 ? 0 : 16 - Math.clz32(total - 1);
        var record = null;
        for (var c = cls; c < 6; ++c) {
          if (buckets[c].length) {
            record = buckets[c].pop();
            reclaimable -= record.capacity;
            break;
          }
        }
        if (!record) {
          var capacity = 65536 << cls;
          if (allocated + capacity > budget) {
            // Cold boot can fill the budget with small uploads. Reclaim only
            // completed, mapped buffers so later size classes can still fit.
            if (allocated + capacity - reclaimable > budget) {
              ++stats.fallback;
              return 0;
            }
            for (var r = 5; r >= 0 && allocated + capacity > budget; --r) {
              var list = buckets[r];
              while (list.length && allocated + capacity > budget) {
                var retired = list.pop();
                retired.buffer.destroy();
                records[retired.token - 1] = null;
                allocated -= retired.capacity;
                reclaimable -= retired.capacity;
                --stats.buffers;
                ++stats.retired;
              }
            }
            stats.allocatedBytes = allocated;
          }
          var slot = 0;
          while (slot < records.length && records[slot]) ++slot;
          device.pushErrorScope('out-of-memory');
          try {
            var buffer = device.createBuffer({
              size: capacity,
              usage: GPUBufferUsage.MAP_WRITE | GPUBufferUsage.COPY_SRC,
              mappedAtCreation: true,
            });
            record = { buffer: buffer, capacity: capacity, cls: cls, token: slot + 1, onMapped: null };
            record.onMapped = function () {
              if (closed) return;
              ++stats.maps;
              buckets[record.cls].push(record);
              reclaimable += record.capacity;
            };
          } catch (_) {
            if (buffer) buffer.destroy();
            fail();
            ++stats.fallback;
            return 0;
          } finally {
            device.popErrorScope().then(function (error) {
              if (error) fail();
            }, fail);
          }
          records[slot] = record;
          allocated += capacity;
          stats.allocatedBytes = allocated;
          ++stats.buffers;
        }
        // Reused size classes can be much larger than this upload. Expose only
        // its bytes, without creating mapped ArrayBuffers while a slot is idle.
        try {
          var view = new Uint8Array(record.buffer.getMappedRange(0, total));
          if (dataBytes) view.set(heap.subarray(data, data + dataBytes), 0);
          if (paramsBytes) view.set(heap.subarray(params, params + paramsBytes), dataBytes);
          record.buffer.unmap();
        } catch (_) {
          fail();
          ++stats.fallback;
          return 0;
        }
        record.queued = true;
        if (dataBytes) encoder.copyBufferToBuffer(record.buffer, 0, dataTarget, 0, dataBytes);
        if (paramsBytes) encoder.copyBufferToBuffer(record.buffer, dataBytes, paramsTarget, 0, paramsBytes);
        ++stats.staged;
        stats.bytes += total;
        return record.token;
      },
      submitted: function (token) {
        var record = records[token - 1];
        if (closed || !record || !record.queued) return;
        record.queued = false;
        // Mapping starts after queue.submit: pending mappings cannot be used
        // by a command buffer. Reuse only after the GPU has finished its copy.
        try {
          record.buffer.mapAsync(GPUMapMode.WRITE).then(record.onMapped, fail);
        } catch (_) {
          fail();
        }
      },
    };
  },
});
