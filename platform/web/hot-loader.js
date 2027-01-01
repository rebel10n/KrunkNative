// The web hot loader (doc/web-hot-loader.md): the first script in <head> of the game page, inlined
// there by platform/web/hot_loader.py when the web build is assembled (the native client never
// sees it: ui/index.html stays as it is, and the HTML engine ignores <script> anyway).
//
// Before the client (client.js / .wasm / .data) has even started downloading it
//   1. hints the browser at what comes next (preload of the client files, preconnect to the
//      matchmaker and the WebRTC gateway);
//   2. seeks: one GET /mm/hot-seek with the player's saved Quickplay preferences (the knSettings
//      keys the C client persists: seek_modes, seek_maps, defaultRegion; pingRegion7), the whole
//      find done by kn_brain;
//   3. opens the game transport to the answer's server: the WebRTC DataChannel to the gateway
//      (signaling, ICE, DTLS, SCTP: the slow part of a connect). The game server sees nothing
//      until the client's knet handshake, so no join deadline runs while the wasm downloads.
// window.__knHot holds the answer and the open channel. The client adopts both when it runs:
// servers_ui.c's startup seek takes the answer instead of seeking (net_hot.c), net_rtc.c takes
// the channel instead of opening one. Anything unusual (an offline game, a pinned server, no
// gateway, a refused seek) leaves __knHot without an answer or a channel, and the client does
// what it always did. Network glue only: no UI here (AGENTS.md).
(function () {
  var L = window.location;
  if (L.protocol !== 'http:' && L.protocol !== 'https:') return;
  var now = function () { return window.performance && performance.now ? performance.now() : Date.now(); };
  var q;
  try { q = new URLSearchParams(L.search); } catch (e) { return; }
  var meta = function (n) {
    var t = document.querySelector('meta[name="' + n + '"]');
    return t ? t.getAttribute('content') || '' : '';
  };
  var origin = function (u) { try { return new URL(u, L.href).origin; } catch (e) { return ''; } };
  var hint = function (rel, href, as) {
    if (!href) return;
    var l = document.createElement('link');
    l.rel = rel;
    l.href = href;
    if (as) l.as = as;
    if (as === 'fetch' || rel === 'preconnect') l.crossOrigin = 'anonymous';
    document.head.appendChild(l);
  };

  // 1. Always preload the client files at parse time, even for ?krunker= / ?offline=1 / ?map=
  var build = meta('kn-build'), root = meta('kn-root');
  var file = function (ext) { return root + (build ? 'client.' + build + '.' + ext : 'client.' + ext); };
  hint('preload', file('js'), 'script');
  hint('preload', file('wasm'), 'fetch');
  hint('preload', file('data'), 'fetch');
  var assetBase = meta('kn-asset-base') || '';
  if (assetBase && origin(assetBase) !== L.origin) hint('preconnect', origin(assetBase));
  var krunkerMM = q.get('krunkerMM') || '';
  if (krunkerMM && origin(krunkerMM) !== L.origin) hint('preconnect', origin(krunkerMM));

  // not a seek into a Box Office lobby: offline / sandbox / test maps, a pinned server or transport,
  // a map to play, a demo, the editor, official/POV ?krunker= (each of these is the client's own flow);
  // ?nohot: off (measurements)
  var skip = ['nohot', 'offline', 'sandbox', 'test', 'map', 'testMap', 'play', 'ws', 'transport', 'demo', 'editor', 'viewer', 'host', 'krunker'];
  for (var i = 0; i < skip.length; i++) if (q.has(skip[i])) return;
  if (q.get('mode') === 'offline') return;
  if (meta('kn-flavor')) return; // Krunker Strike seeks through its director
  var H = window.__knHot = {t0: now(), times: {}, status: 0, body: '', game: q.get('game') || '', used: false, rtc: null, map: null};
  var mark = function (k) { H.times[k] = Math.round(now() - H.t0); };
  var brain = (meta('kn-brain') || L.origin).replace(/\/+$/, '');
  var knetUrl = q.get('knet') || q.get('wisp') || meta('kn-knet') || meta('kn-wisp') || 'https://play.krunk.io/knet/';
  if (origin(brain) !== L.origin) hint('preconnect', origin(brain));
  if (knetUrl && knetUrl !== 'off' && origin(knetUrl) !== L.origin) hint('preconnect', origin(knetUrl));

  // 2. the seek: the saved preferences, as the C client reads them (ui_settings.c knSettings,
  //    seek_prefs.c, servers_ui.c's region choice)
  var settings = {};
  var ls = function (k) { try { return window.localStorage.getItem(k) || ''; } catch (e) { return ''; } };
  try { settings = JSON.parse(ls('knSettings') || '{}') || {}; } catch (e) { settings = {}; }
  var list = function (v) { return Array.isArray(v) ? v.join(',') : typeof v === 'string' || typeof v === 'number' ? String(v) : ''; };
  var region = typeof settings.defaultRegion === 'string' ? settings.defaultRegion : '';
  var cached = ls('pingRegion7');
  if (!region && cached && cached === ls('knPingRegionPinged')) region = cached; // a ping race's winner only
  var p = {hostname: 'krunknative', proto: '@KN_PROTOCOL@', ruleset: 'v10', region: region,
           seek_modes: list(settings.seek_modes), seek_maps: list(settings.seek_maps), game: H.game,
           autoChangeGame: H.game ? 'false' : ''}; // a ?game= that is gone: refused (the client shows why), never another lobby
  var qs = [];
  for (var k in p) if (p[k]) qs.push(k + '=' + encodeURIComponent(p[k]));
  if (typeof fetch !== 'function') return;
  H.seek = fetch(brain + '/mm/hot-seek?' + qs.join('&'), {credentials: 'omit', cache: 'no-store'})
    .then(function (r) {
      return r.text().then(function (t) { H.status = r.status; H.body = t; mark('answer'); });
    })
    .catch(function (e) { H.status = -1; H.body = String(e && e.message || e); mark('answer'); })
    .then(function () {
      var a = null;
      try { a = H.status === 200 ? JSON.parse(H.body) : null; } catch (e) { a = null; }
      if (a && a.mapPath) preloadMap(a.mapPath);
      return H;
    });

  // 2b. hot map preload: fetch the lobby's map JSON while wasm downloads so ensure_asset_file()
  //     can adopt it from memory with zero network RTT once MAP_INFO arrives.
  function preloadMap(relPath) {
    if (typeof relPath !== 'string' || !relPath || relPath.indexOf('..') >= 0) return;
    var clean = relPath.replace(/^\/+/, '');
    if (clean.indexOf('assets/') !== 0) clean = 'assets/' + clean;
    var base = assetBase;
    if (base && base.charAt(base.length - 1) !== '/') base += '/';
    var url = base + clean;
    var m = H.map = {path: '/' + clean, url: url, buf: null, ready: false, failed: false, adopted: false, promise: null};
    m.promise = fetch(url, {credentials: 'omit'})
      .then(function (r) {
        if (!r.ok) throw new Error('HTTP ' + r.status);
        return r.arrayBuffer();
      })
      .then(function (ab) {
        m.buf = new Uint8Array(ab);
        m.ready = true;
        mark('mapReady');
      })
      .catch(function () { m.failed = true; });
  }
})();
