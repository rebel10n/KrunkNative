// Web UDP transport, holyWisp 0-byte raw UDP (/knet/) backend: knet datagrams (net_wt.c owns
// the knet session) ride directly with 0 bytes of relay/Wisp framing over holyWisp's
// `krunk_raw_udp /knet/ 127.0.0.1:21015-21064;` endpoint (hw_knet_raw_session).
//
// Primary:  WebTransport (`https://play.krunk.io/knet/?port=<port>`) -> raw knet UDP packets in
//           QUIC DATAGRAMs (0 bytes of framing, 0 extra JS copy).
//           Lobby switches reuse the open WebTransport session by sending a 2-byte [port u16 LE]
//           control message on the bidi control stream (hw_knet_raw_on_control) for 0-RTT rebind.
// Fallback: WebSocket (`wss://play.krunk.io/knet/?port=<port>`) automatically used on macOS/iOS
//           Safari (where WebTransport is unavailable) or networks that block UDP/QUIC; every
//           binary WebSocket message is a raw knet UDP packet with 0 bytes of framing.
//
// Endpoint resolution (first match wins):
//   1. ?knet=<url> or ?wisp=<url> query parameter
//   2. Module.krunkNativeKnetUrl / Module.krunkNativeWispUrl
//   3. <meta name="kn-knet"> / <meta name="kn-wisp">
//   4. Default: https://play.krunk.io/knet/
#ifdef __EMSCRIPTEN__
#include <client.h>
#include <knwp2.h>
#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>

EM_JS(int, kn_wisp_wanted, (void), {
    try {
        const q = new URLSearchParams(location.search);
        const t = q.get('transport');
        if (t === 'ws' || (q.get('ws') && t !== 'knet' && t !== 'wisp')) return 0;
        let url = q.get('knet') || q.get('wisp') || "";
        if (!url && typeof Module !== 'undefined') url = Module['krunkNativeKnetUrl'] || Module['krunkNativeWispUrl'] || "";
        if (!url) {
            const m = document.querySelector('meta[name="kn-knet"]') || document.querySelector('meta[name="kn-wisp"]');
            if (m) url = m.getAttribute('content') || "";
        }
        if (url === 'off') return 0;
        return (typeof WebTransport !== 'undefined' || typeof WebSocket !== 'undefined') ? 1 : 0;
    } catch (e) { return 0; }
});

EM_JS(void, kn_wisp_open, (const char *target_c, int gen), {
    const target = UTF8ToString(target_c);
    if (!Module.knKnetPagehide) {
        Module.knKnetPagehide = true;
        addEventListener('pagehide', () => {
            const s = Module.knKnet;
            if (!s) return;
            try { _kn_dg_bye(); } catch (e) {}
            try { if (s.destroy) s.destroy(); } catch (e) {}
        });
    }

    const q = (() => { try { return new URLSearchParams(location.search); } catch (e) { return new URLSearchParams(); } })();
    let baseUrl = q.get('knet') || q.get('wisp') || "";
    if (!baseUrl && Module['krunkNativeKnetUrl']) baseUrl = Module['krunkNativeKnetUrl'];
    if (!baseUrl && Module['krunkNativeWispUrl']) baseUrl = Module['krunkNativeWispUrl'];
    if (!baseUrl) {
        const m = document.querySelector('meta[name="kn-knet"]') || document.querySelector('meta[name="kn-wisp"]');
        if (m) baseUrl = m.getAttribute('content') || "";
    }
    if (!baseUrl) baseUrl = 'https://play.krunk.io/knet/';
    if (baseUrl === 'off') {
        const p = stringToNewUTF8('holyWisp /knet/ disabled');
        // _kn_dg_on_fail takes ownership of p and frees it (net_wt.c).
        _kn_dg_on_fail(gen, p);
        return;
    }

    const forceWs = q.get('knet_ws') === '1' || q.get('wisp_ws') === '1';

    // Parse host and port from target "host:port" (IPv4, hostname, or "[::1]:port") without backslash escapes in EM_JS.
    let targetHost = "";
    let port = 21015;
    if (target) {
        if (target.charCodeAt(0) === 91) {
            const rb = target.indexOf(']:');
            if (rb > 1) {
                targetHost = target.slice(1, rb);
                port = parseInt(target.slice(rb + 2), 10) || 21015;
            }
        } else {
            const idx = target.lastIndexOf(':');
            if (idx > 0) {
                targetHost = target.slice(0, idx);
                port = parseInt(target.slice(idx + 1), 10) || 21015;
            } else {
                const n = parseInt(target, 10);
                if (n > 0 && n <= 65535) port = n;
            }
        }
    }
    // Support per-edge hostname templates (e.g. "https://{host}/knet/") when holyWisp runs on each game edge.
    if (baseUrl.indexOf('{host}') >= 0) {
        const resolvedHost = (targetHost && targetHost !== '127.0.0.1' && targetHost !== 'localhost' && targetHost !== '::1')
            ? targetHost : 'play.krunk.io';
        baseUrl = baseUrl.replace('{host}', resolvedHost);
    }

    // 0-RTT lobby switch: reuse an already-open WebTransport /knet/ session to the same baseUrl
    // by sending the 2-byte [port u16 LE] control message on the bidi stream (hw_knet_raw_on_control).
    const prev = Module.knKnet;
    if (!forceWs && prev && prev.mode === 'knet-wt' && prev.baseUrl === baseUrl && prev.wt && prev.wtWriter && prev.wtCtrlWriter && prev.opened && prev.hadRx && !prev.closed) {
        if (prev.idleTimer) { clearTimeout(prev.idleTimer); prev.idleTimer = 0; }
        prev.gen = gen;
        prev.port = port;
        prev.paused = false;
        prev.hadRx = false;
        const rebind = new Uint8Array([port & 0xff, (port >> 8) & 0xff]);
        prev.wtCtrlWriter.write(rebind).then(() => {
            if (Module.knKnet === prev && prev.gen === gen && !prev.closed) _kn_dg_on_open(gen);
        }).catch(() => {
            if (prev.destroy) prev.destroy();
            if (Module.knKnet === prev) Module.knKnet = null;
            _kn_dg_on_close(gen);
        });
        return;
    }
    if (prev) {
        Module.knKnet = null;
        if (prev.destroy) prev.destroy();
    }

    const withPort = (u) => u + (u.indexOf('?') >= 0 ? '&' : '?') + 'port=' + port;

    const s = Module.knKnet = {
        gen: gen,
        mode: "",
        baseUrl: baseUrl,
        port: port,
        closed: false,
        opened: false,
        hadRx: false,
        paused: false,
        idleTimer: 0,
        wt: null,
        wtWriter: null,
        wtCtrlWriter: null,
        ws: null,
        destroy: () => {
            s.closed = true;
            if (s.idleTimer) { clearTimeout(s.idleTimer); s.idleTimer = 0; }
            try { if (s.wtCtrlWriter) s.wtCtrlWriter.close().catch(() => {}); } catch (e) {}
            try { if (s.wtWriter) s.wtWriter.close().catch(() => {}); } catch (e) {}
            try { if (s.wt) s.wt.close(); } catch (e) {}
            try { if (s.ws) s.ws.close(); } catch (e) {}
            s.wt = s.wtWriter = s.wtCtrlWriter = s.ws = null;
        },
    };

    const deliverRaw = (pkt) => {
        if (s.closed || s.paused || Module.knKnet !== s || !pkt || !pkt.length) return;
        s.hadRx = true;
        const RX_SCRATCH_CAP = 2048;
        let p = 0;
        let owned = false;
        if (pkt.length <= RX_SCRATCH_CAP) {
            if (!Module.knKnetRxBuf) Module.knKnetRxBuf = _malloc(RX_SCRATCH_CAP);
            p = Module.knKnetRxBuf;
        }
        if (!p) {
            p = _malloc(pkt.length);
            owned = true;
        }
        if (!p) return;
        HEAPU8.set(pkt, p);
        _kn_dg_on_datagram(s.gen, p, pkt.length);
        if (owned) _free(p);
    };

    const fail = (why) => {
        if (s.closed || Module.knKnet !== s) return;
        const g = s.gen;
        s.destroy();
        Module.knKnet = null;
        const p = stringToNewUTF8(String(why || 'holyWisp /knet/ failed'));
        // _kn_dg_on_fail frees p and triggers teardown via wt_finish().
        _kn_dg_on_fail(g, p);
    };

    const openWs = () => {
        if (s.closed || Module.knKnet !== s) return;
        const wsUrl = withPort(baseUrl.replace(/^https:/i, 'wss:').replace(/^http:/i, 'ws:'));
        s.mode = 'knet-ws';
        try {
            const ws = s.ws = new WebSocket(wsUrl);
            ws.binaryType = 'arraybuffer';
            ws.onopen = () => {
                if (s.closed || Module.knKnet !== s) { ws.close(); return; }
                s.opened = true;
                _kn_dg_on_open(s.gen);
            };
            ws.onmessage = (ev) => {
                if (ev.data instanceof ArrayBuffer) deliverRaw(new Uint8Array(ev.data));
            };
            ws.onerror = () => {
                if (!s.closed && !s.opened) fail('knet-ws error (' + wsUrl + ')');
            };
            ws.onclose = (ev) => {
                if (s.closed || Module.knKnet !== s) return;
                if (ev && (ev.code === 1012 || ev.code === 1001)) {
                    console.info('[knet] WebSocket closed by edge restart (' + ev.code + '), reconnecting');
                }
                const g = s.gen;
                s.destroy();
                Module.knKnet = null;
                _kn_dg_on_close(g);
            };
        } catch (e) {
            fail('knet-ws open failed: ' + e);
        }
    };

    if (forceWs || typeof WebTransport === 'undefined' || /^wss?:/i.test(baseUrl)) {
        openWs();
        return;
    }

    (async () => {
        const onWtClosed = (info) => {
            if (s.closed || Module.knKnet !== s) return;
            if (s.opened) {
                const r = info && info.reason ? ' (' + info.reason + ')' : '';
                console.info('[knet] WebTransport closed' + r + ', reconnecting');
            }
            const g = s.gen;
            s.destroy();
            Module.knKnet = null;
            _kn_dg_on_close(g);
        };
        try {
            const wtUrl = withPort(baseUrl.replace(/^wss:/i, 'https:').replace(/^ws:/i, 'http:'));
            s.mode = 'knet-wt';
            const wt = s.wt = new WebTransport(wtUrl);
            // Swallow unhandled rejection on wt.closed while wt.ready is pending; only wire teardown
            // after wt.ready succeeds so a failed WebTransport open falls through to catch -> openWs().
            wt.closed.catch(() => {});
            let readyTimer = 0;
            try {
                await Promise.race([
                    wt.ready,
                    new Promise((_, rej) => {
                        readyTimer = setTimeout(() => rej(new Error('WebTransport open timed out after 3000 ms')), 3000);
                    }),
                ]);
            } finally {
                if (readyTimer) clearTimeout(readyTimer);
            }
            if (s.closed || Module.knKnet !== s) { wt.close(); return; }
            wt.closed.then(onWtClosed, onWtClosed);
            // Open the bidi control stream so subsequent lobby switches can send 2-byte [port u16 LE] at 0-RTT.
            try {
                const bidi = await wt.createBidirectionalStream();
                if (!s.closed && Module.knKnet === s) s.wtCtrlWriter = bidi.writable.getWriter();
            } catch (e) {}
            if (s.closed || Module.knKnet !== s) { wt.close(); return; }
            s.wtWriter = wt.datagrams.writable.getWriter();
            s.opened = true;
            _kn_dg_on_open(s.gen);
        } catch (e) {
            // QUIC/WebTransport blocked or unavailable before open (e.g. Safari/firewall or edge restarting): fall back to /knet/ WebSocket.
            if (s.closed || Module.knKnet !== s) return;
            try { if (s.wt) s.wt.close(); } catch (err) {}
            s.wt = s.wtWriter = s.wtCtrlWriter = null;
            console.info('[knet] WebTransport unavailable (' + (e && e.message || e) + '), falling back to /knet/ WebSocket');
            openWs();
            return;
        }
        try {
            const reader = s.wt.datagrams.readable.getReader();
            for (;;) {
                const {value, done} = await reader.read();
                if (done || s.closed || Module.knKnet !== s) break;
                deliverRaw(value);
            }
        } catch (e) {}
        onWtClosed(null);
    })();
});

EM_JS(void, kn_wisp_abort, (void), {
    const s = Module.knKnet;
    if (!s) return;
    Module.knKnet = null;
    if (s.destroy) s.destroy();
});

EM_JS(void, kn_wisp_send, (const uint8_t *data, int length), {
    const s = Module.knKnet;
    if (!s || s.closed || s.paused || length <= 0) return;
    // 0-byte framing: copy directly from WASM heap without any Wisp header wrapper.
    const view = HEAPU8.slice(data, data + length);
    if (s.wtWriter) {
        try { s.wtWriter.write(view).catch(() => {}); } catch (e) {}
    } else if (s.ws && s.ws.readyState === 1) {
        try { s.ws.send(view); } catch (e) {}
    }
});

EM_JS(void, kn_wisp_close, (void), {
    const s = Module.knKnet;
    if (!s) return;
    // Keep a verified-healthy WebTransport session (hadRx) warm for 5 s so an immediate lobby switch
    // can 0-RTT rebind via [port u16 LE]; tear down WebSocket or blackholed/timed-out sessions immediately.
    if (s.mode === 'knet-wt' && s.wt && s.wtCtrlWriter && s.hadRx && !s.closed) {
        s.paused = true;
        if (s.idleTimer) clearTimeout(s.idleTimer);
        s.idleTimer = setTimeout(() => {
            if (Module.knKnet === s && s.paused) {
                s.destroy();
                Module.knKnet = null;
            }
        }, 5000);
        return;
    }
    Module.knKnet = null;
    if (s.destroy) s.destroy();
});

EM_JS(void, kn_wisp_describe, (char *out, int size), {
    const s = Module.knKnet;
    const text = s ? ('knet: ' + (s.mode || 'connecting') + ' ' + s.baseUrl + ' port=' + s.port + ' (0-byte raw UDP)') : 'knet: idle';
    stringToUTF8(text, out, size);
});

static int wisp_wanted(void) { return kn_wisp_wanted(); }
/* Raw datagrams pass through with 0 bytes of relay framing; negotiated KNWP2 frames
 * (magic 0x4B, 0x32) are handled directly inside net_wt.c above this backend. */
int net_wisp_is_knwp2_datagram(const uint8_t *data, const size_t len) {
    return knwp2_wire_is_magic(data, len);
}
static void wisp_open(const char *target, const int gen) { kn_wisp_open(target ? target : "", gen); }
static void wisp_send(const uint8_t *data, const int length) { kn_wisp_send(data, length); }
static void wisp_close(void) { kn_wisp_close(); }
static void wisp_abort(void) { kn_wisp_abort(); }
static void wisp_describe(char *out, const size_t size) { kn_wisp_describe(out, (int) size); }

const NetDgramBackend net_wisp_backend = {"knet", wisp_wanted, wisp_open, wisp_send, wisp_close, wisp_abort, wisp_describe};
#endif
