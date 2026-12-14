// Web UDP transport, holyWisp v2 backend: knet datagrams (net_wt.c owns the knet session) over
// Wisp v2 (https://github.com/MercuryWorkshop/wisp-protocol) to holyWisp (/wisp/).
//
// Primary:  Wisp v2 over WebTransport (QUIC DATAGRAM, HW_STREAM_UDP = 0x02) -> ~30 B/packet
//           smaller than WebRTC DTLS+SCTP and 0-RTT stream open on lobby switches.
// Fallback: Wisp v2 over WebSocket (wss://.../wisp/) automatically used on macOS/iOS Safari
//           (where WebTransport is unavailable) or networks that block UDP/QUIC.
//
// Endpoint resolution (first match wins):
//   1. ?wisp=<url> query parameter
//   2. Module.krunkNativeWispUrl (or <meta name="kn-wisp" content="https://play.krunk.io/wisp/">)
// Disabled unless configured or explicitly requested via ?transport=wisp / ?wisp=<url>.
// ?wisp_local=1 or <meta name="kn-wisp-local" content="1"> rewrites the CONNECT host to 127.0.0.1
// so holyWisp's `krunk_udp 127.0.0.1:21015-21064;` short-route matches directly.
#ifdef __EMSCRIPTEN__
#include <client.h>
#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>

EM_JS(int, kn_wisp_wanted, (void), {
    try {
        const q = new URLSearchParams(location.search);
        const t = q.get('transport');
        if (t === 'ws' || t === 'rtc' || t === 'wt' || (q.get('ws') && t !== 'wisp')) return 0;
        let url = q.get('wisp') || "";
        if (!url && typeof Module !== 'undefined' && Module['krunkNativeWispUrl']) url = Module['krunkNativeWispUrl'];
        if (!url) {
            const m = document.querySelector('meta[name="kn-wisp"]');
            if (m) url = m.getAttribute('content') || "";
        }
        if (!url || url === 'off') return 0;
        return (typeof WebTransport !== 'undefined' || typeof WebSocket !== 'undefined') ? 1 : 0;
    } catch (e) { return 0; }
});

EM_JS(void, kn_wisp_open, (const char *target_c, int gen), {
    const target = UTF8ToString(target_c);
    if (!Module.knWispPagehide) {
        Module.knWispPagehide = true;
        addEventListener('pagehide', () => {
            const s = Module.knWisp;
            if (!s || s.done) return;
            try { _kn_dg_bye(); } catch (e) {}
            try { if (s.close) s.close(); } catch (e) {}
        });
    }

    const q = (() => { try { return new URLSearchParams(location.search); } catch (e) { return new URLSearchParams(); } })();
    let url = q.get('wisp') || "";
    if (!url && Module['krunkNativeWispUrl']) url = Module['krunkNativeWispUrl'];
    if (!url) {
        const m = document.querySelector('meta[name="kn-wisp"]');
        if (m) url = m.getAttribute('content') || "";
    }
    if (!url || url === 'off') {
        const p = stringToNewUTF8('no holyWisp endpoint configured');
        _kn_dg_on_fail(gen, p);
        _free(p);
        return;
    }

    const forceWs = q.get('wisp_ws') === '1';
    const localFlag = q.get('wisp_local') === '1' ||
        !!Module['krunkNativeWispLocal'] ||
        !!(document.querySelector('meta[name="kn-wisp-local"]')?.getAttribute('content') === '1');

    // Parse target "host:port" (supports IPv6 "[::1]:port" and IPv4/hostname "host:port") without backslash escapes in EM_JS.
    let host = '127.0.0.1';
    let port = 21015;
    if (target) {
        if (target.charCodeAt(0) === 91) {
            const rb = target.indexOf(']:');
            if (rb > 1) {
                host = target.slice(1, rb);
                port = parseInt(target.slice(rb + 2), 10) || 21015;
            }
        } else {
            const idx = target.lastIndexOf(':');
            if (idx > 0) {
                host = target.slice(0, idx);
                port = parseInt(target.slice(idx + 1), 10) || 21015;
            }
        }
    }
    if (localFlag) host = '127.0.0.1';

    const STREAM_ID = 1;
    const makeConnect = () => {
        const hb = new TextEncoder().encode(host);
        const out = new Uint8Array(8 + hb.length);
        out[0] = 0x01; // HW_WISP_CONNECT
        out[1] = STREAM_ID & 0xff;
        out[2] = (STREAM_ID >> 8) & 0xff;
        out[3] = (STREAM_ID >> 16) & 0xff;
        out[4] = (STREAM_ID >> 24) & 0xff;
        out[5] = 0x02; // HW_STREAM_UDP
        out[6] = port & 0xff;
        out[7] = (port >> 8) & 0xff;
        out.set(hb, 8);
        return out;
    };
    const makeInfo = () => new Uint8Array([0x05, 0, 0, 0, 0, 2, 1]); // HW_WISP_INFO v2.1
    const makeClose = () => new Uint8Array([0x04, STREAM_ID & 0xff, (STREAM_ID >> 8) & 0xff, (STREAM_ID >> 16) & 0xff, (STREAM_ID >> 24) & 0xff, 0x02]);
    // WebTransport bidi Wisp stream frames each packet with a u32 LE length prefix (holyWisp docs/webtransport.md).
    const frameWt = (pkt) => {
        const out = new Uint8Array(4 + pkt.length);
        out[0] = pkt.length & 0xff;
        out[1] = (pkt.length >> 8) & 0xff;
        out[2] = (pkt.length >> 16) & 0xff;
        out[3] = (pkt.length >> 24) & 0xff;
        out.set(pkt, 4);
        return out;
    };

    const s = Module.knWisp = {
        gen: gen,
        mode: "",
        url: url,
        target: host + ':' + port,
        done: false,
        wt: null,
        wtWriter: null,
        wtCtrlWriter: null,
        ws: null,
        close: () => {
            s.done = true;
            try { if (s.wtCtrlWriter) { s.wtCtrlWriter.write(frameWt(makeClose())).catch(() => {}); s.wtCtrlWriter.close().catch(() => {}); } } catch (e) {}
            try { if (s.wtWriter) s.wtWriter.close().catch(() => {}); } catch (e) {}
            try { if (s.wt) s.wt.close(); } catch (e) {}
            try { if (s.ws && s.ws.readyState === 1) s.ws.send(makeClose()); } catch (e) {}
            try { if (s.ws) s.ws.close(); } catch (e) {}
            s.wt = s.wtWriter = s.wtCtrlWriter = s.ws = null;
        },
    };

    const deliverWisp = (pkt) => {
        if (s.done || Module.knWisp !== s || !pkt || pkt.length < 5) return;
        const type = pkt[0];
        const sid = (pkt[1] | (pkt[2] << 8) | (pkt[3] << 16) | (pkt[4] << 24)) >>> 0;
        if (type === 0x02 && sid === STREAM_ID) {
            const n = pkt.length - 5;
            if (n <= 0) return;
            const p = _malloc(n);
            HEAPU8.set(pkt.subarray(5), p);
            _kn_dg_on_datagram(gen, p, n);
            _free(p);
        } else if (type === 0x04 && sid === STREAM_ID) {
            s.done = true;
            _kn_dg_on_close(gen);
        }
    };

    const fail = (why) => {
        if (s.done || Module.knWisp !== s) return;
        s.done = true;
        const p = stringToNewUTF8(String(why || 'holyWisp connection failed'));
        _kn_dg_on_fail(gen, p);
        _free(p);
        _kn_dg_on_close(gen);
    };

    const openWs = () => {
        if (s.done || Module.knWisp !== s) return;
        const wsUrl = url.replace(/^https:/i, 'wss:').replace(/^http:/i, 'ws:');
        s.mode = 'wisp-ws';
        try {
            const ws = s.ws = new WebSocket(wsUrl, ['wisp-v2']);
            ws.binaryType = 'arraybuffer';
            ws.onopen = () => {
                if (s.done || Module.knWisp !== s) { ws.close(); return; }
                try {
                    if (ws.protocol === 'wisp-v2') ws.send(makeInfo());
                    ws.send(makeConnect());
                } catch (e) { fail('wisp-ws CONNECT failed: ' + e); return; }
                _kn_dg_on_open(gen);
            };
            ws.onmessage = (ev) => {
                if (ev.data instanceof ArrayBuffer) deliverWisp(new Uint8Array(ev.data));
            };
            ws.onerror = () => { if (!s.done) fail('wisp-ws error (' + wsUrl + ')'); };
            ws.onclose = () => {
                if (s.done || Module.knWisp !== s) return;
                s.done = true;
                _kn_dg_on_close(gen);
            };
        } catch (e) {
            fail('wisp-ws open failed: ' + e);
        }
    };

    if (forceWs || typeof WebTransport === 'undefined' || /^wss?:/i.test(url)) {
        openWs();
        return;
    }

    (async () => {
        try {
            const wtUrl = url.replace(/^wss:/i, 'https:').replace(/^ws:/i, 'http:');
            s.mode = 'wisp-wt';
            const wt = s.wt = new WebTransport(wtUrl, {protocols: ['wisp-v2']});
            wt.closed.then(() => {
                if (s.done || Module.knWisp !== s) return;
                s.done = true;
                _kn_dg_on_close(gen);
            }, () => {
                if (s.done || Module.knWisp !== s) return;
                s.done = true;
                _kn_dg_on_close(gen);
            });
            await wt.ready;
            if (s.done || Module.knWisp !== s) { wt.close(); return; }
            const bidi = await wt.createBidirectionalStream();
            if (s.done || Module.knWisp !== s) { wt.close(); return; }
            const ctrlWriter = s.wtCtrlWriter = bidi.writable.getWriter();
            // Send Wisp v2 INFO + CONNECT for HW_STREAM_UDP framed with u32 LE length on the bidi Wisp stream.
            await ctrlWriter.write(frameWt(makeInfo()));
            await ctrlWriter.write(frameWt(makeConnect()));
            s.wtWriter = wt.datagrams.writable.getWriter();
            _kn_dg_on_open(gen);

            // Read QUIC DATAGRAMs (primary UDP path, whole Wisp packets with no length prefix).
            (async () => {
                try {
                    const reader = wt.datagrams.readable.getReader();
                    for (;;) {
                        const {value, done} = await reader.read();
                        if (done || s.done || Module.knWisp !== s) break;
                        deliverWisp(value);
                    }
                } catch (e) {}
            })();

            // Read length-delimited control stream frames (server INFO / CLOSE / fallback DATA).
            (async () => {
                try {
                    const reader = bidi.readable.getReader();
                    let buf = new Uint8Array(0);
                    for (;;) {
                        const {value, done} = await reader.read();
                        if (done || s.done || Module.knWisp !== s) break;
                        if (!value || !value.length) continue;
                        const merged = new Uint8Array(buf.length + value.length);
                        merged.set(buf, 0);
                        merged.set(value, buf.length);
                        buf = merged;
                        while (buf.length >= 4) {
                            const flen = (buf[0] | (buf[1] << 8) | (buf[2] << 16) | (buf[3] << 24)) >>> 0;
                            if (buf.length < 4 + flen) break;
                            deliverWisp(buf.subarray(4, 4 + flen));
                            buf = buf.subarray(4 + flen);
                        }
                    }
                } catch (e) {}
            })();
        } catch (e) {
            // QUIC/WebTransport blocked or unavailable: automatically fall back to Wisp v2 over WebSocket.
            if (s.done || Module.knWisp !== s) return;
            try { if (s.wt) s.wt.close(); } catch (err) {}
            s.wt = s.wtWriter = s.wtCtrlWriter = null;
            console.info('[wisp] WebTransport unavailable (' + (e && e.message || e) + '), falling back to Wisp-over-WS');
            openWs();
        }
    })();
});

EM_JS(void, kn_wisp_send, (const uint8_t *data, int length), {
    const s = Module.knWisp;
    if (!s || s.done || length <= 0) return;
    const out = new Uint8Array(5 + length);
    out[0] = 0x02; // HW_WISP_DATA
    out[1] = 1;    // stream_id = 1 (u32 LE)
    out[2] = 0;
    out[3] = 0;
    out[4] = 0;
    out.set(HEAPU8.subarray(data, data + length), 5);
    if (s.wtWriter) {
        try { s.wtWriter.write(out).catch(() => {}); } catch (e) {}
    } else if (s.ws && s.ws.readyState === 1) {
        try { s.ws.send(out); } catch (e) {}
    }
});

EM_JS(void, kn_wisp_close, (void), {
    const s = Module.knWisp;
    Module.knWisp = null;
    if (s && s.close) s.close();
});

EM_JS(void, kn_wisp_describe, (char *out, int size), {
    const s = Module.knWisp;
    const text = s ? ('wisp: ' + (s.mode || 'connecting') + ' ' + s.url + ' -> ' + s.target) : 'wisp: idle';
    stringToUTF8(text, out, size);
});

static int wisp_wanted(void) { return kn_wisp_wanted(); }
static void wisp_open(const char *target, const int gen) { kn_wisp_open(target ? target : "", gen); }
static void wisp_send(const uint8_t *data, const int length) { kn_wisp_send(data, length); }
static void wisp_close(void) { kn_wisp_close(); }
static void wisp_describe(char *out, const size_t size) { kn_wisp_describe(out, (int) size); }

const NetDgramBackend net_wisp_backend = {"wisp", wisp_wanted, wisp_open, wisp_send, wisp_close, wisp_describe};
#endif
