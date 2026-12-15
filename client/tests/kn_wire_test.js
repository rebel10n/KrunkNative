'use strict';

const assert = require('node:assert/strict');
const { MessageChannel } = require('node:worker_threads');
const KNWire = require('../../ui/js/kn-wire.js');

// 1. Typed values roundtrip (zero JSON)
{
  const sample = {
    str: 'frontier_tree_0_7',
    intPos: 123456789,
    intNeg: -987654321,
    flt: 3.141592653589793,
    ok: true,
    no: false,
    nil: null,
    bin: new Uint8Array([0, 1, 2, 255, 128, 42]),
    arr: [1, 'two', [3, 4], { nested: 'yes' }]
  };
  const frame = KNWire.encodeFrame(0x80, sample, { reqId: 77 });
  assert.equal(KNWire.isFrame(frame), true);
  const dec = KNWire.decodeFrame(frame);
  assert.ok(dec);
  assert.equal(dec.opcode, 0x80);
  assert.equal(dec.hasId, true);
  assert.equal(dec.reqId, 77);
  assert.deepEqual(dec.value, sample);
}

// 2. Raw zero-copy bytes (e.g. PNG capture without base64)
{
  const raw = new Uint8Array(256);
  for (let i = 0; i < raw.length; i++) raw[i] = (i * 73) & 0xff;
  const frame = KNWire.encodeFrame(KNWire.OP.VIEWER_CAPTURE_RESP, raw, { raw: true });
  assert.equal(frame.length, 4 + raw.length);
  const dec = KNWire.decodeFrame(frame.buffer, { raw: true });
  assert.equal(dec.opcode, KNWire.OP.VIEWER_CAPTURE_RESP);
  assert.deepEqual(dec.payload, raw);
}

// 3. Worker-to-worker MessageChannel RPC via KNWire.createPeer (zero JSON, transferable ArrayBuffer)
(async () => {
  const { port1, port2 } = new MessageChannel();
  const workerB = KNWire.createPeer(port2, {
    0x90: (val) => ({ sum: val.a + val.b, tag: 'pong:' + val.name })
  });
  const workerA = KNWire.createPeer(port1, {});

  const resp = await workerA.call(0x90, { a: 19, b: 23, name: 'krunk' });
  assert.equal(resp.opcode, 0x90);
  assert.deepEqual(resp.value, { sum: 42, tag: 'pong:krunk' });

  workerA.close();
  workerB.close();

  // 4. Reject corrupt frames cleanly
  assert.equal(KNWire.decodeFrame(new Uint8Array([0, 0, 1, 1])), null);
  assert.equal(KNWire.decodeFrame(new Uint8Array([0x4b, 0x57, 0x09, 0x01, 0x00])), null);

  console.log('kn_wire_test.js: all checks passed');
})();
