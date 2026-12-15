// KNW1: lightweight, zero-JSON binary wire protocol for Web Workers, Service Workers,
// MessagePort (worker-to-worker), BroadcastChannel, and iframe postMessage communication.
// Byte-for-byte compatible with shared/src/kn_wire.c.
(function (root) {
  'use strict';

  var MAGIC0 = 0x4b; // 'K'
  var MAGIC1 = 0x57; // 'W'
  var VERSION = 1;
  var FLAG_VER_MASK = 0x03;
  var FLAG_HAS_ID = 0x08;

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

  // ---- High-level frame encode / decode
  function encodeFrame(opcode, payload, opts) {
    var o = opts || {};
    var hasId = typeof o.reqId === 'number';
    var body;
    if (payload === null || payload === undefined) {
      body = new Uint8Array(0);
    } else if (o.raw && payload instanceof Uint8Array) {
      body = payload;
    } else if (o.raw && payload instanceof ArrayBuffer) {
      body = new Uint8Array(payload);
    } else {
      var vw = new Writer(64);
      vw.value(payload);
      body = vw.finish();
    }

    var flags = VERSION | (hasId ? FLAG_HAS_ID : 0);
    var hdrLen = hasId ? 8 : 4;
    var out = new Uint8Array(hdrLen + body.length);
    out[0] = MAGIC0;
    out[1] = MAGIC1;
    out[2] = flags;
    out[3] = opcode & 0xff;
    if (hasId) {
      var id = o.reqId >>> 0;
      out[4] = id & 0xff;
      out[5] = (id >>> 8) & 0xff;
      out[6] = (id >>> 16) & 0xff;
      out[7] = (id >>> 24) & 0xff;
    }
    if (body.length) out.set(body, hdrLen);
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
      var payload = r.buf.subarray(r.pos);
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
    FLAG_HAS_ID: FLAG_HAS_ID,
    OP: OP,
    VAL: VAL,
    Writer: Writer,
    Reader: Reader,
    encodeFrame: encodeFrame,
    decodeFrame: decodeFrame,
    isFrame: isFrame,
    post: post,
    createPeer: createPeer
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else if (root) root.KNWire = api;
})(typeof self !== 'undefined' ? self : (typeof window !== 'undefined' ? window : globalThis));
