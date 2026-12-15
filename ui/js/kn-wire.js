// KNW1: lightweight, zero-JSON, LZ4-block-compressed binary wire protocol for
// Web Workers, Service Workers, MessagePort (worker-to-worker), BroadcastChannel,
// and iframe postMessage communication. Byte-for-byte compatible with shared/src/kn_wire.c.
(function (root) {
  'use strict';

  var MAGIC0 = 0x4b; // 'K'
  var MAGIC1 = 0x57; // 'W'
  var VERSION = 1;
  var FLAG_VER_MASK = 0x03;
  var FLAG_LZ = 0x04;
  var FLAG_HAS_ID = 0x08;
  var MAX_RAW_LEN = 32 * 1024 * 1024;
  var LZ_THRESHOLD = 64;

  var OP = {
    PING: 0x01,
    PONG: 0x02,
    CHANNEL_MSG: 0x03,
    PUSH_REQ_VAPID: 0x10,
    PUSH_VAPID_RESP: 0x11,
    PUSH_SUB_CHANGED: 0x12,
    PUSH_SUB_LOST: 0x13,
    VIEWER_CAPTURE_REQ: 0x20,
    VIEWER_CAPTURE_RESP: 0x21,
    ASSET_FETCH_REQ: 0x30,
    ASSET_FETCH_RESP: 0x31
  };

  var VAL = {
    NULL: 0x00,
    FALSE: 0x01,
    TRUE: 0x02,
    VARINT: 0x03,
    F64: 0x04,
    F32: 0x05,
    BYTES: 0x06,
    STRING: 0x07,
    ARRAY: 0x08,
    MAP: 0x09,
    IMAP: 0x0a
  };

  var te = typeof TextEncoder !== 'undefined' ? new TextEncoder() : null;
  var td = typeof TextDecoder !== 'undefined' ? new TextDecoder() : null;
  var f64Buf = new ArrayBuffer(8);
  var f64View = new DataView(f64Buf);
  var f64U8 = new Uint8Array(f64Buf);

  function utf8Encode(s) {
    if (te) return te.encode(s);
    var out = [];
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      if (c < 0x80) out.push(c);
      else if (c < 0x800) out.push(0xc0 | (c >> 6), 0x80 | (c & 0x3f));
      else out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
    }
    return new Uint8Array(out);
  }

  function utf8Decode(u8, start, end) {
    var sub = (start === 0 && end === u8.length) ? u8 : u8.subarray(start, end);
    if (td) return td.decode(sub);
    var out = '';
    for (var i = 0; i < sub.length; i++) out += String.fromCharCode(sub[i]);
    return out;
  }

  // ---- Growable binary writer
  function Writer(cap) {
    this.buf = new Uint8Array(cap || 64);
    this.len = 0;
  }
  Writer.prototype.grow = function (extra) {
    var need = this.len + extra;
    if (need <= this.buf.length) return;
    var cap = this.buf.length * 2;
    while (cap < need) cap *= 2;
    var next = new Uint8Array(cap);
    next.set(this.buf.subarray(0, this.len));
    this.buf = next;
  };
  Writer.prototype.u8 = function (v) { this.grow(1); this.buf[this.len++] = v & 0xff; };
  Writer.prototype.u16 = function (v) { this.grow(2); this.buf[this.len++] = v & 0xff; this.buf[this.len++] = (v >>> 8) & 0xff; };
  Writer.prototype.u32 = function (v) {
    this.grow(4);
    this.buf[this.len++] = v & 0xff;
    this.buf[this.len++] = (v >>> 8) & 0xff;
    this.buf[this.len++] = (v >>> 16) & 0xff;
    this.buf[this.len++] = (v >>> 24) & 0xff;
  };
  Writer.prototype.varuint = function (v) {
    this.grow(10);
    // Support up to 53-bit safe integers
    var n = v < 0 ? 0 : Math.floor(v);
    while (n >= 0x80) {
      this.buf[this.len++] = (n & 0x7f) | 0x80;
      n = Math.floor(n / 128);
    }
    this.buf[this.len++] = n & 0x7f;
  };
  Writer.prototype.varint = function (v) {
    // Zigzag encoding for signed integers up to +-2^51
    var zz = v >= 0 ? v * 2 : (-v * 2) - 1;
    this.varuint(zz);
  };
  Writer.prototype.f64 = function (v) {
    f64View.setFloat64(0, v, true);
    this.bytes(f64U8);
  };
  Writer.prototype.f32 = function (v) {
    f64View.setFloat32(0, v, true);
    this.grow(4);
    this.buf[this.len++] = f64U8[0];
    this.buf[this.len++] = f64U8[1];
    this.buf[this.len++] = f64U8[2];
    this.buf[this.len++] = f64U8[3];
  };
  Writer.prototype.bytes = function (u8) {
    if (!u8 || !u8.length) return;
    this.grow(u8.length);
    this.buf.set(u8, this.len);
    this.len += u8.length;
  };
  Writer.prototype.value = function (v) {
    if (v === null || v === undefined) { this.u8(VAL.NULL); return; }
    var t = typeof v;
    if (t === 'boolean') { this.u8(v ? VAL.TRUE : VAL.FALSE); return; }
    if (t === 'number') {
      if (Number.isInteger(v) && v >= -2251799813685248 && v <= 2251799813685247) {
        this.u8(VAL.VARINT);
        this.varint(v);
      } else {
        this.u8(VAL.F64);
        this.f64(v);
      }
      return;
    }
    if (t === 'string') {
      var b = utf8Encode(v);
      this.u8(VAL.STRING);
      this.varuint(b.length);
      this.bytes(b);
      return;
    }
    if (v instanceof Uint8Array) {
      this.u8(VAL.BYTES);
      this.varuint(v.length);
      this.bytes(v);
      return;
    }
    if (v instanceof ArrayBuffer) {
      var view = new Uint8Array(v);
      this.u8(VAL.BYTES);
      this.varuint(view.length);
      this.bytes(view);
      return;
    }
    if (Array.isArray(v)) {
      this.u8(VAL.ARRAY);
      this.varuint(v.length);
      for (var i = 0; i < v.length; i++) this.value(v[i]);
      return;
    }
    if (t === 'object') {
      var keys = Object.keys(v);
      this.u8(VAL.MAP);
      this.varuint(keys.length);
      for (var k = 0; k < keys.length; k++) {
        var kb = utf8Encode(keys[k]);
        this.varuint(kb.length);
        this.bytes(kb);
        this.value(v[keys[k]]);
      }
      return;
    }
    this.u8(VAL.NULL);
  };
  Writer.prototype.finish = function () {
    return this.buf.subarray(0, this.len);
  };

  // ---- Bounds-checked binary reader
  function Reader(u8) {
    this.buf = u8;
    this.pos = 0;
  }
  Reader.prototype.u8 = function () {
    if (this.pos + 1 > this.buf.length) throw new RangeError('knw eof');
    return this.buf[this.pos++];
  };
  Reader.prototype.u16 = function () {
    if (this.pos + 2 > this.buf.length) throw new RangeError('knw eof');
    var v = this.buf[this.pos] | (this.buf[this.pos + 1] << 8);
    this.pos += 2;
    return v;
  };
  Reader.prototype.u32 = function () {
    if (this.pos + 4 > this.buf.length) throw new RangeError('knw eof');
    var v = (this.buf[this.pos] |
            (this.buf[this.pos + 1] << 8) |
            (this.buf[this.pos + 2] << 16) |
            (this.buf[this.pos + 3] << 24)) >>> 0;
    this.pos += 4;
    return v;
  };
  Reader.prototype.varuint = function () {
    var v = 0, mult = 1;
    for (var i = 0; i < 8; i++) {
      var b = this.u8();
      v += (b & 0x7f) * mult;
      if ((b & 0x80) === 0) return v;
      mult *= 128;
    }
    throw new RangeError('knw varuint overflow');
  };
  Reader.prototype.varint = function () {
    var zz = this.varuint();
    return (zz % 2 === 0) ? (zz / 2) : -((zz + 1) / 2);
  };
  Reader.prototype.f32 = function () {
    if (this.pos + 4 > this.buf.length) throw new RangeError('knw eof');
    f64U8[0] = this.buf[this.pos++];
    f64U8[1] = this.buf[this.pos++];
    f64U8[2] = this.buf[this.pos++];
    f64U8[3] = this.buf[this.pos++];
    return f64View.getFloat32(0, true);
  };
  Reader.prototype.f64 = function () {
    if (this.pos + 8 > this.buf.length) throw new RangeError('knw eof');
    for (var i = 0; i < 8; i++) f64U8[i] = this.buf[this.pos++];
    return f64View.getFloat64(0, true);
  };
  Reader.prototype.bytes = function (len) {
    if (this.pos + len > this.buf.length) throw new RangeError('knw eof');
    var out = this.buf.subarray(this.pos, this.pos + len);
    this.pos += len;
    return out;
  };
  Reader.prototype.value = function () {
    var tag = this.u8();
    switch (tag) {
      case VAL.NULL: return null;
      case VAL.FALSE: return false;
      case VAL.TRUE: return true;
      case VAL.VARINT: return this.varint();
      case VAL.F64: return this.f64();
      case VAL.F32: return this.f32();
      case VAL.BYTES: return this.bytes(this.varuint());
      case VAL.STRING: {
        var slen = this.varuint();
        if (this.pos + slen > this.buf.length) throw new RangeError('knw eof');
        var s = utf8Decode(this.buf, this.pos, this.pos + slen);
        this.pos += slen;
        return s;
      }
      case VAL.ARRAY: {
        var alen = this.varuint();
        var arr = new Array(alen);
        for (var i = 0; i < alen; i++) arr[i] = this.value();
        return arr;
      }
      case VAL.MAP: {
        var mlen = this.varuint();
        var obj = {};
        for (var m = 0; m < mlen; m++) {
          var klen = this.varuint();
          if (this.pos + klen > this.buf.length) throw new RangeError('knw eof');
          var key = utf8Decode(this.buf, this.pos, this.pos + klen);
          this.pos += klen;
          obj[key] = this.value();
        }
        return obj;
      }
      case VAL.IMAP: {
        var ilen = this.varuint();
        var iobj = {};
        for (var j = 0; j < ilen; j++) {
          var kid = this.varuint();
          iobj[kid] = this.value();
        }
        return iobj;
      }
      default:
        throw new Error('knw unknown tag ' + tag);
    }
  };

  // ---- Synchronous LZ4-style block codec (reusable 4096-entry hash table)
  var HASH_SIZE = 4096;
  var hashTable = new Int32Array(HASH_SIZE);

  function lzCompress(src, dstCap) {
    var srcLen = src.length;
    if (srcLen < 12 || dstCap <= 0) return null;
    hashTable.fill(-1);
    var dst = new Uint8Array(dstCap);
    var ip = 0, anchor = 0, op = 0;
    var mflimit = srcLen - 12;
    var matchlimit = srcLen - 5;

    while (ip <= mflimit) {
      var v = (src[ip] | (src[ip + 1] << 8) | (src[ip + 2] << 16) | (src[ip + 3] << 24)) >>> 0;
      var h = (Math.imul(v, 2654435761) >>> 20) & 0xfff;
      var ref = hashTable[h];
      hashTable[h] = ip;

      if (ref < 0 || ip - ref === 0 || ip - ref > 65535 ||
          src[ref] !== src[ip] || src[ref + 1] !== src[ip + 1] ||
          src[ref + 2] !== src[ip + 2] || src[ref + 3] !== src[ip + 3]) {
        ip++;
        continue;
      }

      var litLen = ip - anchor;
      var matchLen = 4;
      while (ip + matchLen < matchlimit && src[ref + matchLen] === src[ip + matchLen]) matchLen++;

      var mlCode = matchLen - 4;
      var litExtra = litLen >= 15 ? Math.floor((litLen - 15) / 255) + 1 : 0;
      var mlExtra = mlCode >= 15 ? Math.floor((mlCode - 15) / 255) + 1 : 0;
      if (op + 1 + litExtra + litLen + 2 + mlExtra > dstCap) return null;

      dst[op++] = ((litLen >= 15 ? 15 : litLen) << 4) | (mlCode >= 15 ? 15 : mlCode);
      if (litLen >= 15) {
        var rem = litLen - 15;
        while (rem >= 255) { dst[op++] = 255; rem -= 255; }
        dst[op++] = rem;
      }
      if (litLen) {
        dst.set(src.subarray(anchor, ip), op);
        op += litLen;
      }
      var dist = ip - ref;
      dst[op++] = dist & 0xff;
      dst[op++] = (dist >>> 8) & 0xff;
      if (mlCode >= 15) {
        var mrem = mlCode - 15;
        while (mrem >= 255) { dst[op++] = 255; mrem -= 255; }
        dst[op++] = mrem;
      }

      ip += matchLen;
      anchor = ip;
      if (ip <= mflimit) {
        var p2 = ip - 2;
        var v2 = (src[p2] | (src[p2 + 1] << 8) | (src[p2 + 2] << 16) | (src[p2 + 3] << 24)) >>> 0;
        hashTable[(Math.imul(v2, 2654435761) >>> 20) & 0xfff] = p2;
      }
    }

    var lastLit = srcLen - anchor;
    var lastExtra = lastLit >= 15 ? Math.floor((lastLit - 15) / 255) + 1 : 0;
    if (op + 1 + lastExtra + lastLit > dstCap) return null;
    dst[op++] = (lastLit >= 15 ? 15 : lastLit) << 4;
    if (lastLit >= 15) {
      var lrem = lastLit - 15;
      while (lrem >= 255) { dst[op++] = 255; lrem -= 255; }
      dst[op++] = lrem;
    }
    if (lastLit) {
      dst.set(src.subarray(anchor, srcLen), op);
      op += lastLit;
    }
    return dst.subarray(0, op);
  }

  function lzDecompress(src, dstLen) {
    var srcLen = src.length;
    if (srcLen === 0 || dstLen <= 0 || dstLen > MAX_RAW_LEN) return null;
    var dst = new Uint8Array(dstLen);
    var ip = 0, op = 0;
    while (ip < srcLen) {
      var token = src[ip++];
      var litLen = token >>> 4;
      if (litLen === 15) {
        var b;
        do {
          if (ip >= srcLen) return null;
          b = src[ip++];
          litLen += b;
          if (litLen > dstLen - op) return null;
        } while (b === 255);
      }
      if (litLen > srcLen - ip || litLen > dstLen - op) return null;
      if (litLen) {
        dst.set(src.subarray(ip, ip + litLen), op);
        ip += litLen;
        op += litLen;
      }
      if (ip >= srcLen) break;

      if (ip + 2 > srcLen) return null;
      var dist = src[ip] | (src[ip + 1] << 8);
      ip += 2;
      if (dist === 0 || dist > op) return null;

      var matchLen = (token & 0x0f) + 4;
      if ((token & 0x0f) === 15) {
        var mb;
        do {
          if (ip >= srcLen) return null;
          mb = src[ip++];
          matchLen += mb;
          if (matchLen > dstLen - op) return null;
        } while (mb === 255);
      }
      if (matchLen > dstLen - op) return null;
      var ref = op - dist;
      for (var i = 0; i < matchLen; i++) dst[op++] = dst[ref++];
    }
    return op === dstLen ? dst : null;
  }

  // ---- High-level frame encode / decode
  function encodeFrame(opcode, payload, opts) {
    var o = opts || {};
    var hasId = typeof o.reqId === 'number';
    var compress = o.compress !== false;
    var rawBytes;
    if (payload === null || payload === undefined) {
      rawBytes = new Uint8Array(0);
    } else if (o.raw && payload instanceof Uint8Array) {
      rawBytes = payload;
    } else if (o.raw && payload instanceof ArrayBuffer) {
      rawBytes = new Uint8Array(payload);
    } else {
      var vw = new Writer(64);
      vw.value(payload);
      rawBytes = vw.finish();
    }

    var flags = VERSION | (hasId ? FLAG_HAS_ID : 0);
    var body = rawBytes;
    if (compress && rawBytes.length >= LZ_THRESHOLD) {
      var comp = lzCompress(rawBytes, rawBytes.length - 4);
      if (comp && comp.length < rawBytes.length - 4) {
        flags |= FLAG_LZ;
        body = comp;
      }
    }

    var w = new Writer(16 + body.length);
    w.u8(MAGIC0);
    w.u8(MAGIC1);
    w.u8(flags);
    w.u8(opcode & 0xff);
    if (hasId) w.u32(o.reqId >>> 0);
    if (flags & FLAG_LZ) w.varuint(rawBytes.length);
    w.bytes(body);
    // Return an exact-sized Uint8Array whose .buffer can be transferred zero-copy.
    var out = new Uint8Array(w.len);
    out.set(w.buf.subarray(0, w.len));
    return out;
  }

  function isFrame(data) {
    var u8 = data instanceof ArrayBuffer ? new Uint8Array(data) : (data instanceof Uint8Array ? data : null);
    return !!(u8 && u8.length >= 4 && u8[0] === MAGIC0 && u8[1] === MAGIC1 && (u8[2] & FLAG_VER_MASK) === VERSION);
  }

  function decodeFrame(data, opts) {
    var u8 = data instanceof ArrayBuffer ? new Uint8Array(data) : (data instanceof Uint8Array ? data : null);
    if (!u8 || u8.length < 4 || u8[0] !== MAGIC0 || u8[1] !== MAGIC1) return null;
    try {
      var r = new Reader(u8.subarray(2));
      var flags = r.u8();
      if ((flags & FLAG_VER_MASK) !== VERSION) return null;
      var opcode = r.u8();
      var reqId = (flags & FLAG_HAS_ID) ? r.u32() : 0;
      var payload;
      if (flags & FLAG_LZ) {
        var rawLen = r.varuint();
        payload = lzDecompress(r.buf.subarray(r.pos), rawLen);
        if (!payload) return null;
      } else {
        payload = r.buf.subarray(r.pos);
      }
      var res = { opcode: opcode, flags: flags, hasId: !!(flags & FLAG_HAS_ID), reqId: reqId, payload: payload, value: undefined };
      if ((!opts || !opts.raw) && payload.length > 0) {
        res.value = new Reader(payload).value();
      }
      return res;
    } catch (e) {
      return null;
    }
  }

  // Zero-copy postMessage helper for Worker, MessagePort, ServiceWorker Client, Window, BroadcastChannel
  function post(target, opcode, payload, opts) {
    if (!target || typeof target.postMessage !== 'function') return false;
    var frame = encodeFrame(opcode, payload, opts);
    var buf = frame.buffer;
    var isBC = typeof BroadcastChannel !== 'undefined' && target instanceof BroadcastChannel;
    if (isBC) {
      target.postMessage(frame);
    } else if (opts && typeof opts.targetOrigin === 'string') {
      target.postMessage(buf, opts.targetOrigin, [buf]);
    } else {
      target.postMessage(buf, [buf]);
    }
    return true;
  }

  // Lightweight worker-to-worker / main-to-worker RPC peer over Worker or MessagePort
  function createPeer(port, handlers) {
    var nextId = 1;
    var pending = {};
    var onMessage = function (ev) {
      var f = decodeFrame(ev && ev.data);
      if (!f) return;
      if (f.hasId && pending[f.reqId]) {
        var resolve = pending[f.reqId];
        delete pending[f.reqId];
        resolve(f);
        return;
      }
      var fn = handlers && handlers[f.opcode];
      if (typeof fn === 'function') {
        var reply = fn(f.value, f);
        if (f.hasId && reply !== undefined) {
          Promise.resolve(reply).then(function (val) {
            post(port, f.opcode, val, { reqId: f.reqId });
          });
        }
      }
    };
    if (typeof port.addEventListener === 'function') {
      port.addEventListener('message', onMessage);
      if (typeof port.start === 'function') port.start();
    } else {
      port.onmessage = onMessage;
    }
    return {
      send: function (opcode, payload, opts) { return post(port, opcode, payload, opts); },
      call: function (opcode, payload, opts) {
        var id = nextId++;
        var o = opts ? Object.assign({}, opts, { reqId: id }) : { reqId: id };
        return new Promise(function (resolve) {
          pending[id] = resolve;
          post(port, opcode, payload, o);
        });
      },
      close: function () {
        if (typeof port.removeEventListener === 'function') port.removeEventListener('message', onMessage);
        if (typeof port.close === 'function') port.close();
      }
    };
  }

  var api = {
    MAGIC0: MAGIC0,
    MAGIC1: MAGIC1,
    VERSION: VERSION,
    FLAG_LZ: FLAG_LZ,
    FLAG_HAS_ID: FLAG_HAS_ID,
    OP: OP,
    VAL: VAL,
    Writer: Writer,
    Reader: Reader,
    lzCompress: lzCompress,
    lzDecompress: lzDecompress,
    encodeFrame: encodeFrame,
    decodeFrame: decodeFrame,
    isFrame: isFrame,
    post: post,
    createPeer: createPeer
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else if (root) root.KNWire = api;
})(typeof self !== 'undefined' ? self : (typeof window !== 'undefined' ? window : globalThis));
