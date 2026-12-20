// Zero-SW worker-backed shelf runtime for KrunkNative web pages.
// Renders slots inside a neutral fixed overlay layer on document.body backed by
// isolated VDOM Web Workers (vendor/rt/vd.js) over one shared off-main-thread
// transport worker (vendor/rt/tw.js) with HolyWisp TLS + WebTransport + 0xE5
// transparent HTTP/S. Uses inline-style visibility checks and neutral DOM
// attributes so third-party cosmetic stylesheets cannot collapse active slots.
(function () {
  'use strict';

  if (typeof window === 'undefined' || typeof document === 'undefined') return;
  if (location.protocol !== 'http:' && location.protocol !== 'https:') return;

  function meta(name) {
    var el = document.querySelector('meta[name="' + name + '"]');
    return el ? (el.getAttribute('content') || '').trim() : '';
  }

  function hasOffQuery() {
    try {
      var q = new URLSearchParams(location.search);
      return q.get('noads') === '1' || q.get('ads') === 'off';
    } catch (e) {
      return false;
    }
  }

  if (meta('kn-ads') === 'off' || hasOffQuery()) return;

  var CANONICAL_HOST = 'fracit.al';
  var FRAME_PATH = '/_/v';
  var DEFAULT_WISP_URL = 'wss://play.krunk.io/wisp/';
  var RETRY_TIMEOUT_MS = 26000;

  var TRANSPARENT_DOMAINS = [
    // RevIQ core, CMP, and fraud telemetry
    'rev.iq',
    '*.rev.iq',
    '*.r9x.in',
    'gvl.inth.app',
    'user.consent.rocks',
    '*.escalated.io',
    // Google Analytics 4 (gtag.js + /g/collect proxy fallback with X-Real-IP)
    'googletagmanager.com',
    '*.googletagmanager.com',
    'google-analytics.com',
    '*.google-analytics.com',
    'analytics.google.com',
    '*.analytics.google.com',
    // Google Ad Manager, GPT, IMA video, SafeFrame, SODAR active view
    '*.doubleclick.net',
    'googlesyndication.com',
    '*.googlesyndication.com',
    '*.googleadservices.com',
    '*.googletagservices.com',
    '*.adtrafficquality.google',
    'imasdk.googleapis.com',
    '*.2mdn.net',
    // RevIQ Prebid bidders and ID sync hosts
    '*.risecodes.com',
    '*.onlinemediasolutions.com',
    '*.pubx.ai',
    '*.pubmatic.com',
    '*.openx.net',
    '*.adnxs.com',
    '*.adnxs-simple.com',
    '*.3lift.com',
    '*.criteo.com',
    '*.criteo.net',
    '*.rlcdn.com',
    'id5-sync.com',
    '*.id5-sync.com',
    '*.adsrvr.org',
    '*.media.net',
    '*.gumgum.com',
    '*.inmobi.com',
    '*.missena.io',
    '*.sparteo.com',
    '*.smilewanted.com',
    '*.trustedstack.com',
    '*.richaudience.com',
    '*.nexx360.io',
    '*.omni-dex.io',
    '*.servenobids.com',
    '*.yellowblue.io',
    '*.dotomi.com',
    '*.cootlogix.com',
    '*.marphezis.com',
    '*.bbvms.com',
    'bids.ws',
    '*.bids.ws',
    '*.genieesspv.jp',
    '*.gssprt.jp',
    '*.iionads.com',
    '*.apester.com',
    // Major creative & SSP CDNs
    '*.amazon-adsystem.com',
    '*.rubiconproject.com',
    '*.casalemedia.com',
    '*.indexww.com',
    '*.flashtalking.com',
    '*.adform.net',
    '*.serving-sys.com',
    '*.sharethrough.com',
    '*.smartadserver.com',
    '*.yieldmo.com',
    '*.kargo.com',
    '*.adroll.com',
    '*.stackadapt.com'
  ];

  var IS_SOCIAL = /\/social\.html(?:$|[?#])/i.test(location.pathname);

  var SLOT_DEFS = IS_SOCIAL ? {
    'krunker-io_728x90': {
      revSlot: 'leaderboard-1', width: 728, height: 90,
      ancestors: ['aHolder'],
      fallback: { top: 72, centerX: true }
    },
    'krunker-io_300x600': {
      revSlot: 'left-rail-2', fallbackSlot: 'left-rail-1', width: 300, height: 600,
      ancestors: ['rightAHol'],
      fallback: { top: 170, right: 16 }
    },
    'krunker-io_728x90_2': {
      revSlot: 'leaderboard-swap-1', width: 728, height: 90,
      ancestors: ['innerBannerHide'],
      fallback: { bottom: 18, centerX: true }
    },
    'krunker-io_728x90_3': {
      revSlot: 'leaderboard-swap-2', width: 728, height: 90,
      ancestors: ['innerBannerHide'],
      fallback: { bottom: 120, centerX: true }
    },
    'krunker-io_728x90_4': {
      revSlot: 'leaderboard-swap-3', width: 728, height: 90,
      ancestors: ['innerBannerHide'],
      fallback: { bottom: 222, centerX: true }
    }
  } : {
    'krunker-io_728x90': {
      revSlot: 'leaderboard-1', width: 728, height: 90, menuOnly: true,
      boxId: 'aContainer', boxInset: 10,
      ancestors: ['aHider', 'aHolder'],
      fallback: { bottom: 30, centerX: true }
    },
    'krunker-io_300x250_5': {
      revSlot: 'left-rail-1', width: 300, height: 250, menuOnly: true,
      minViewportWidth: 1480,
      boxId: 'topRightAdHolder',
      ancestors: ['aHider', 'aHolder', 'topRightAdHolder'],
      fallback: { top: 80, right: 328 }
    },
    'krunker-io_300x250_3': {
      revSlot: 'right-rail-1', width: 300, height: 250, menuOnly: true,
      boxId: 'adCon',
      skipIfVisible: 'homeStoreAd',
      ancestors: ['aHider', 'aHolder', 'adCon'],
      fallback: { top: 80, right: 20 }
    },
    'krunker-io_300x600': {
      revSlot: 'left-rail-2', fallbackSlot: 'left-rail-1', width: 300, height: 600,
      flankTarget: 'endTabbedView', flankSide: 'left',
      ancestors: ['endMidHolder', 'endAHolderL'],
      fallback: { centerY: true, left: 16 }
    },
    'krunker-io_300x600_2': {
      revSlot: 'right-rail-2', fallbackSlot: 'right-rail-1', width: 300, height: 600,
      flankTarget: 'endTabbedView', flankSide: 'right',
      ancestors: ['endMidHolder', 'endAHolderR'],
      fallback: { centerY: true, right: 16 }
    }
  };

  var OBSERVED_CONTAINERS = [
    'uiBase',
    'aHider',
    'aHolder',
    'topRightAdHolder',
    'adCon',
    'homeStoreAd',
    'windowHolder',
    'popupHolder',
    'endMidHolder',
    'endAHolderL',
    'endAHolderR',
    'innerBannerHide',
    'rightAHol'
  ];

  var root = meta('kn-root');
  var vendorBase = new URL((root || '') + 'vendor/rt/', location.href).href;
  var wispUrl = meta('kn-wisp') || DEFAULT_WISP_URL;

  var PREFETCH_URLS = [
    'https://js.rev.iq/' + CANONICAL_HOST,
    'https://securepubads.g.doubleclick.net/tag/js/gpt.js'
  ];

  var state = {
    status: 'idle',
    error: null,
    transport: null,
    loader: null,
    bootPromise: null,
    overlay: null,
    slots: {},
    requestCount: 0,
    errorCount: 0
  };

  var slotSeq = 0;

  function ensureOverlay() {
    if (state.overlay && state.overlay.isConnected) return state.overlay;
    var layer = document.createElement('div');
    layer.setAttribute('data-kn-s', '1');
    layer.style.cssText = 'position:fixed;inset:0;pointer-events:none;z-index:15;overflow:hidden;margin:0;padding:0;background:transparent;';
    (document.body || document.documentElement).appendChild(layer);
    state.overlay = layer;
    return layer;
  }

  // Checks ONLY inline styles so cosmetic stylesheet rules (display:none !important)
  // injected by browser extensions cannot fool visibility detection.
  function inlineVisible(el) {
    if (!el || !el.isConnected) return false;
    var cur = el;
    while (cur && cur.nodeType === 1) {
      var st = cur.style;
      if (st) {
        if (st.display === 'none' || st.visibility === 'hidden' || st.opacity === '0') return false;
      }
      cur = cur.parentElement;
    }
    return true;
  }

  function isModalOpen() {
    var wh = document.getElementById('windowHolder');
    if (wh && (wh.style.display === 'block' || wh.style.display === 'flex')) return true;
    var ph = document.getElementById('popupHolder');
    if (ph && (ph.style.display === 'block' || ph.style.display === 'flex')) return true;
    return false;
  }

  function isSlotDesiredVisible(slotId) {
    var def = SLOT_DEFS[slotId];
    var el = document.getElementById(slotId);
    if (!def || !el) return false;
    if (def.minViewportWidth && window.innerWidth < def.minViewportWidth) return false;
    if (def.menuOnly && isModalOpen()) return false;
    if (def.skipIfVisible) {
      var skipEl = document.getElementById(def.skipIfVisible);
      if (skipEl && inlineVisible(skipEl)) return false;
    }
    if (!inlineVisible(el)) return false;
    var anc = def.ancestors || [];
    for (var i = 0; i < anc.length; i++) {
      var a = document.getElementById(anc[i]);
      if (a && !inlineVisible(a)) return false;
    }
    return true;
  }

  function getUiBaseMetrics() {
    var uiBase = document.getElementById('uiBase');
    var scale = 1;
    var rect = {
      left: 0,
      top: 0,
      right: window.innerWidth,
      bottom: window.innerHeight,
      width: window.innerWidth,
      height: window.innerHeight
    };
    if (uiBase && uiBase.isConnected) {
      var r = uiBase.getBoundingClientRect();
      if (r.width >= 20 && r.height >= 20) rect = r;
      if (uiBase.offsetWidth > 0 && r.width > 0) {
        var raw = r.width / uiBase.offsetWidth;
        if (isFinite(raw) && raw > 0) {
          scale = Math.max(0.3, Math.min(2.0, raw));
        }
      }
    }
    return { scale: scale, rect: rect };
  }

  function applyHostScale(host, def, sx, sy) {
    if (!host) return;
    host.style.width = def.width + 'px';
    host.style.height = def.height + 'px';
    host.style.transformOrigin = 'top left';
    host.style.transform = (Math.abs(sx - 1) > 0.002 || Math.abs(sy - 1) > 0.002)
      ? 'scale(' + sx.toFixed(4) + ',' + sy.toFixed(4) + ')'
      : '';
  }

  function positionWrapper(wrapper, host, el, def) {
    wrapper.style.position = 'fixed';
    wrapper.style.top = '';
    wrapper.style.right = '';
    wrapper.style.bottom = '';
    wrapper.style.left = '';
    wrapper.style.transform = '';
    wrapper.style.maxWidth = '';
    wrapper.style.maxHeight = '';

    var boxEl = (def.boxId && document.getElementById(def.boxId)) || el;
    if (boxEl && boxEl.isConnected) {
      var r = boxEl.getBoundingClientRect();
      if (r.width >= 20 && r.height >= 20) {
        var inset = 0;
        if (def.boxInset) {
          var bm = getUiBaseMetrics();
          inset = def.boxInset * bm.scale;
        }
        var bw = Math.max(20, r.width - inset * 2);
        var bh = Math.max(20, r.height - inset * 2);
        wrapper.style.left = Math.round(r.left + inset) + 'px';
        wrapper.style.top = Math.round(r.top + inset) + 'px';
        wrapper.style.width = Math.round(bw) + 'px';
        wrapper.style.height = Math.round(bh) + 'px';
        applyHostScale(host, def, bw / def.width, bh / def.height);
        return;
      }
    }

    var m = getUiBaseMetrics();
    var s = m.scale;
    var br = m.rect;
    var w = Math.round(def.width * s);
    var h = Math.round(def.height * s);
    wrapper.style.width = w + 'px';
    wrapper.style.height = h + 'px';
    applyHostScale(host, def, s, s);

    if (def.flankTarget) {
      var ft = document.getElementById(def.flankTarget);
      if (ft && ft.isConnected) {
        var fr = ft.getBoundingClientRect();
        if (fr.width >= 20 && fr.height >= 20) {
          wrapper.style.top = Math.max(8, Math.round(fr.top)) + 'px';
          if (def.flankSide === 'left') {
            wrapper.style.left = Math.max(8, Math.round(fr.left - (def.width + 18) * s)) + 'px';
          } else {
            wrapper.style.left = Math.min(Math.max(8, window.innerWidth - w - 8), Math.round(fr.right + 18 * s)) + 'px';
          }
          return;
        }
      }
    }

    var fb = def.fallback || {};
    if (fb.centerX) {
      wrapper.style.left = Math.round(br.left + (br.width - w) * 0.5) + 'px';
    } else if (typeof fb.left === 'number') {
      wrapper.style.left = Math.round(br.left + fb.left * s) + 'px';
    } else if (typeof fb.right === 'number') {
      wrapper.style.left = Math.round(br.right - w - fb.right * s) + 'px';
    }

    if (fb.centerY) {
      wrapper.style.top = Math.round(br.top + (br.height - h) * 0.5) + 'px';
    } else if (typeof fb.top === 'number') {
      wrapper.style.top = Math.round(br.top + fb.top * s) + 'px';
    } else if (typeof fb.bottom === 'number') {
      wrapper.style.top = Math.round(br.bottom - h - fb.bottom * s) + 'px';
    }
  }

  function renderFrameHtml(rawHost, opts) {
    var host = /^[a-z0-9.-]+$/i.test(rawHost || '') ? rawHost.toLowerCase() : CANONICAL_HOST;
    var slot = opts && opts.slot && /^[a-z0-9-]+$/i.test(opts.slot) ? opts.slot : 'video';
    var frameTag = opts && opts.frameTag && /^[a-z0-9_-]{1,32}$/i.test(opts.frameTag) ? opts.frameTag : '';
    var maxWidth = opts && typeof opts.maxWidth === 'number' && isFinite(opts.maxWidth) && opts.maxWidth > 0
      ? Math.min(1200, Math.round(opts.maxWidth))
      : 0;
    var rewardedOnly = slot === 'rewarded' || frameTag === 'rewarded';

    var bodySlot = rewardedOnly
      ? '<button data-av-rewarded="true" aria-hidden="true" tabindex="-1" style="position:fixed;top:0;left:0;width:1px;height:1px;opacity:0;pointer-events:none"></button>'
      : '<div data-ad="' + slot + '"></div>';

    var revScript = '<script src="https://js.rev.iq/' + host + '" async onerror="window.__knRevErr&&window.__knRevErr()"></script>';

    return '<!doctype html>' +
      '<html lang="en"><head>' +
      '<meta charset="utf-8" />' +
      '<meta name="viewport" content="width=device-width, initial-scale=1.0" />' +
      '<meta name="robots" content="noindex, nofollow" />' +
      '<base target="_blank" />' +
      '<link rel="preconnect" href="https://js.rev.iq" crossorigin />' +
      '<link rel="preconnect" href="https://securepubads.g.doubleclick.net" crossorigin />' +
      '<title></title>' +
      '<style>' +
      'html,body{margin:0;padding:0;width:100%;height:100%;overflow:hidden;background:transparent;color:#e5e5e5;font-family:system-ui,-apple-system,sans-serif}' +
      '#v-wrap{position:relative;width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden;border-radius:6px}' +
      '#v-wrap>div{width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden}' +
      '#v-wrap iframe,#v-wrap video,#v-wrap img,#v-wrap ins{width:100%;height:100%;max-width:100%;max-height:100%;object-fit:contain;border:0}' +
      '[data-dev-placeholder]{display:none!important}' +
      '</style>' +
      '<script>(function(){' +
      'window.__reviqRewardedGate=true;' +
      'window.__knSlotWatched=true;' +
      'var TAG=' + JSON.stringify(frameTag) + ';' +
      'var SLOT=' + JSON.stringify(slot) + ';' +
      'var MAX_W=' + maxWidth + ';' +
      'var REWARDED_ONLY=' + JSON.stringify(rewardedOnly) + ';' +
      'if(!REWARDED_ONLY){' +
      'var origAdd=EventTarget.prototype.addEventListener;' +
      'EventTarget.prototype.addEventListener=function(t,fn,o){if(t==="click"&&this&&this.hasAttribute&&this.hasAttribute("data-google-rewarded")&&this.getAttribute("data-av-rewarded")!=="true")return;return origAdd.call(this,t,fn,o);};' +
      '}' +
      'var emit=function(st,extra){' +
      'var p=Object.assign({__knSh:true,state:st,tag:TAG,slot:SLOT},extra||{});' +
      'try{if(typeof window.__knShelfBridge==="function"){window.__knShelfBridge(p);return;}}catch(e){}' +
      'try{var t=window.top&&window.top!==window?window.top:window.parent;if(t&&t!==window)t.postMessage(p,"*");}catch(e){}' +
      '};' +
      'var muteMedia=function(r){' +
      'if(REWARDED_ONLY)return;' +
      'try{var els=(r||document).querySelectorAll("video,audio");for(var i=0;i<els.length;i++){if(!els[i].dataset.knUserAudio){els[i].muted=true;els[i].setAttribute("muted","");}}}catch(e){}' +
      '};' +
      'var notified=false,retries=0;' +
      'var markPlaying=function(kind){if(notified)return;notified=true;emit("playing",{kind:kind||"display"});};' +
      'window.__knRevErr=function(){emit("empty",{reason:"rev-error"});};' +
      'var g=(window.googletag=window.googletag||{});g.cmd=g.cmd||[];' +
      'g.cmd.push(function(){' +
      'if(!REWARDED_ONLY&&typeof g.defineOutOfPageSlot==="function"){var origOOP=g.defineOutOfPageSlot;var fmt=g.enums&&g.enums.OutOfPageFormat||{};g.defineOutOfPageSlot=function(path,id){if(id===fmt.REWARDED||id===fmt.INTERSTITIAL||id===fmt.WEB_INTERSTITIAL||/rewarded|interstitial/i.test(String(id||"")))return null;return origOOP.apply(g,arguments);};}' +
      'var pa=g.pubads&&g.pubads();if(!pa||!pa.addEventListener)return;' +
      'if(!REWARDED_ONLY){pa.addEventListener("rewardedSlotReady",function(e){if(e&&typeof e.makeRewardedVisible==="function")e.makeRewardedVisible=function(){return true;};});}' +
      'pa.addEventListener("slotRenderEnded",function(e){' +
      'if(!e||!e.slot||REWARDED_ONLY)return;' +
      'var sw=document.getElementById("v-wrap");' +
      'var sid=typeof e.slot.getSlotElementId==="function"?e.slot.getSlotElementId():"";' +
      'var st=sid?document.getElementById(sid):null;' +
      'if(!sw||!st||!sw.contains(st))return;' +
      'var w=Array.isArray(e.size)?e.size[0]:0;' +
      'var tooWide=MAX_W>0&&w>MAX_W+40;' +
      'if(e.isEmpty||tooWide){' +
      'if(tooWide){emit("empty",{reason:"too-wide"});return;}' +
      'if(!notified&&++retries<=2){setTimeout(function(){try{if(!notified)pa.refresh([e.slot]);}catch(err){}},3500);}else if(!notified){emit("empty",{reason:"unfilled"});}return;' +
      '}' +
      'retries=0;markPlaying("gpt");muteMedia(document);' +
      '});' +
      '});' +
      'document.addEventListener("DOMContentLoaded",function(){muteMedia(document);});' +
      'var obs=new MutationObserver(function(){muteMedia(document);var f=document.querySelector("#v-wrap iframe,#v-wrap video");if(f&&(f.offsetWidth>=80||f.offsetHeight>=40))markPlaying("dom");});' +
      'try{obs.observe(document.documentElement,{childList:true,subtree:true});}catch(e){}' +
      '})();</script>' +
      revScript +
      '</head><body><div id="v-wrap">' + bodySlot + '</div></body></html>';
  }

  function buildFrameUrl(revSlot, maxWidth, tag) {
    var params = new URLSearchParams();
    if (revSlot) params.set('slot', revSlot);
    if (maxWidth) params.set('mw', String(maxWidth));
    if (tag) params.set('t', tag);
    return 'https://' + CANONICAL_HOST + FRAME_PATH + '?' + params.toString();
  }

  function openExternalUrl(url) {
    if (typeof url === 'string' && /^https?:\/\//i.test(url)) {
      window.open(url, '_blank', 'noopener,noreferrer');
    }
  }

  function findEntryByTag(tag) {
    var keys = Object.keys(state.slots);
    for (var i = 0; i < keys.length; i++) {
      var e = state.slots[keys[i]];
      if (e && e.tag === tag) return e;
    }
    return null;
  }

  function clearEntryTimer(entry) {
    if (entry && entry.timer) {
      clearTimeout(entry.timer);
      entry.timer = 0;
    }
  }

  function handleFrameMessage(data) {
    if (!data || typeof data !== 'object') return;
    var tag = typeof data.tag === 'string' ? data.tag : '';
    if (!tag) return;
    var entry = findEntryByTag(tag);
    if (!entry) return;

    if (data.state === 'playing') {
      entry.filled = true;
      entry.status = 'filled';
      entry.lastReason = data.kind || 'playing';
      if (entry.wrapper) {
        entry.wrapper.style.opacity = '1';
        entry.wrapper.style.pointerEvents = 'auto';
      }
      clearEntryTimer(entry);
    } else if (data.state === 'empty' || data.state === 'error') {
      if (entry.filled) return;
      entry.lastReason = data.reason || data.state;
      clearEntryTimer(entry);
      if (entry.def.fallbackSlot && !entry.usedFallback) {
        entry.usedFallback = true;
        entry.activeRevSlot = entry.def.fallbackSlot;
        remountSlot(entry.id);
      } else {
        entry.status = 'empty';
      }
    }
  }

  function boot() {
    if (state.bootPromise) return state.bootPromise;
    state.status = 'booting';
    state.error = null;

    state.bootPromise = Promise.all([
      import(vendorBase + 'api.mjs'),
      import(vendorBase + 'dr.mjs')
    ]).then(function (mods) {
      var apiMod = mods[0];
      var drMod = mods[1];
      if (!apiMod || typeof apiMod.createDirectTransport !== 'function') {
        throw new Error('kn-shelf: createDirectTransport missing');
      }
      if (!drMod || typeof drMod.createDirectLoader !== 'function') {
        throw new Error('kn-shelf: createDirectLoader missing');
      }

      return apiMod.createDirectTransport({
        worker: vendorBase + 'tw.js',
        transport: {
          module: vendorBase + 'hw.mjs',
          options: [{
            wisp: wispUrl,
            webTransport: false,
            wasmUrl: vendorBase + 'ht.wasm',
            wasmSimdUrl: vendorBase + 'hts.wasm'
          }],
          webTransport: false,
          transparentDomains: TRANSPARENT_DOMAINS
        }
      }).then(function (transport) {
        state.transport = transport;
        return drMod.createDirectLoader({
          transport: transport,
          wasm: vendorBase + 'rx.wasm',
          workerRewriter: true,
          obfuscateDom: true,
          useEdgeBundle: false,
          frameBridge: '__knShelfBridge',
          onOpen: openExternalUrl,
          onNavigate: function (url) {
            try {
              if (new URL(url).pathname === FRAME_PATH) return true;
            } catch (e) {}
            openExternalUrl(url);
            return false;
          },
          onFrameMessage: handleFrameMessage,
          onRequest: function () {
            state.requestCount++;
          },
          onError: function () {
            state.errorCount++;
          }
        });
      });
    }).then(function (loader) {
      state.loader = loader;
      state.status = 'ready';
      if (typeof loader.prefetch === 'function') {
        try {
          Promise.resolve(loader.prefetch(PREFETCH_URLS, 'raw')).catch(function () {});
        } catch (e) {}
      }
      return loader;
    }).catch(function (err) {
      state.bootPromise = null;
      state.status = 'failed';
      state.error = err && err.message ? err.message : String(err);
      if (typeof console !== 'undefined' && console.warn) {
        console.warn('[kn-shelf] boot failed:', state.error);
      }
      throw err;
    });

    return state.bootPromise;
  }

  function destroySlotEntry(entry) {
    if (!entry) return;
    clearEntryTimer(entry);
    if (entry.frame && typeof entry.frame.destroy === 'function') {
      try { entry.frame.destroy(); } catch (e) {}
    }
    entry.frame = null;
    if (entry.wrapper && entry.wrapper.parentNode) {
      entry.wrapper.parentNode.removeChild(entry.wrapper);
    }
    entry.wrapper = null;
    entry.host = null;
  }

  function remountSlot(slotId) {
    var entry = state.slots[slotId];
    if (!entry) return Promise.resolve(false);
    destroySlotEntry(entry);
    delete state.slots[slotId];
    return mountSlot(slotId, { revSlot: entry.activeRevSlot, usedFallback: entry.usedFallback });
  }

  function mountSlot(slotId, override) {
    var def = SLOT_DEFS[slotId];
    var el = document.getElementById(slotId);
    if (!def || !el) return Promise.resolve(false);
    if (!isSlotDesiredVisible(slotId)) return Promise.resolve(false);

    var existing = state.slots[slotId];
    if (existing) {
      if (existing.wrapper) {
        existing.wrapper.style.display = 'block';
        positionWrapper(existing.wrapper, existing.host, el, def);
      }
      if (existing.status === 'mounting' || existing.status === 'mounted' || existing.status === 'filled') {
        return Promise.resolve(true);
      }
    }

    var revSlot = (override && override.revSlot) || def.revSlot;
    var tag = 'kn' + (++slotSeq) + '-' + revSlot.replace(/[^a-z0-9]/gi, '').slice(0, 14);
    var layer = ensureOverlay();

    var wrapper = document.createElement('div');
    wrapper.setAttribute('data-kn-cell', '1');
    wrapper.style.pointerEvents = 'auto';
    wrapper.style.opacity = '1';
    wrapper.style.overflow = 'hidden';
    wrapper.style.borderRadius = '6px';
    wrapper.style.background = 'transparent';
    wrapper.style.colorScheme = 'normal';
    wrapper.style.display = 'block';

    var host = document.createElement('div');
    host.style.width = def.width + 'px';
    host.style.height = def.height + 'px';
    host.style.position = 'relative';
    host.style.overflow = 'hidden';
    positionWrapper(wrapper, host, el, def);
    wrapper.appendChild(host);
    layer.appendChild(wrapper);

    var entry = {
      id: slotId,
      def: def,
      tag: tag,
      activeRevSlot: revSlot,
      usedFallback: Boolean(override && override.usedFallback),
      status: 'mounting',
      filled: false,
      wrapper: wrapper,
      host: host,
      frame: null,
      timer: 0
    };
    state.slots[slotId] = entry;

    return boot().then(function (loader) {
      if (state.slots[slotId] !== entry || !host.isConnected) return false;
      var targetUrl = buildFrameUrl(revSlot, def.width, tag);
      var html = renderFrameHtml(CANONICAL_HOST, { slot: revSlot, maxWidth: def.width, frameTag: tag });
      return loader.mountShadow(host, targetUrl, {
        html: html,
        preload: true,
        useEdgeBundle: false,
        workerUrl: vendorBase + 'vd.js',
        isolation: 'ad'
      }).then(function (frame) {
        if (state.slots[slotId] !== entry) {
          if (frame && typeof frame.destroy === 'function') {
            try { frame.destroy(); } catch (e) {}
          }
          return false;
        }
        entry.frame = frame;
        entry.status = 'mounted';
        entry.timer = setTimeout(function () {
          if (state.slots[slotId] !== entry || entry.filled) return;
          if (entry.def.fallbackSlot && !entry.usedFallback) {
            entry.usedFallback = true;
            entry.activeRevSlot = entry.def.fallbackSlot;
            remountSlot(entry.id);
          } else {
            entry.status = 'empty';
          }
        }, RETRY_TIMEOUT_MS);
        return true;
      });
    }).catch(function () {
      if (state.slots[slotId] === entry) {
        destroySlotEntry(entry);
        delete state.slots[slotId];
      }
      return false;
    });
  }

  function syncAllSlots() {
    var ids = Object.keys(SLOT_DEFS);
    var toMount = [];
    for (var i = 0; i < ids.length; i++) {
      var id = ids[i];
      var def = SLOT_DEFS[id];
      var el = document.getElementById(id);
      if (!el) continue;
      var want = isSlotDesiredVisible(id);
      var entry = state.slots[id];
      if (want) {
        if (entry && entry.wrapper) {
          entry.wrapper.style.display = 'block';
          positionWrapper(entry.wrapper, entry.host, el, def);
        } else {
          toMount.push(id);
        }
      } else if (entry && entry.wrapper) {
        entry.wrapper.style.display = 'none';
      }
    }
    var started = [];
    for (var k = 0; k < toMount.length; k++) {
      (function (slotId, delayMs) {
        started.push(new Promise(function (resolve) {
          setTimeout(function () {
            mountSlot(slotId).then(resolve, function () { resolve(false); });
          }, delayMs);
        }));
      })(toMount[k], k * 250);
    }
    return Promise.all(started);
  }

  function destroyAll() {
    var ids = Object.keys(state.slots);
    for (var i = 0; i < ids.length; i++) {
      destroySlotEntry(state.slots[ids[i]]);
    }
    state.slots = {};
    if (state.overlay && state.overlay.parentNode) {
      state.overlay.parentNode.removeChild(state.overlay);
    }
    state.overlay = null;
  }

  function getStatus() {
    var slotSummary = {};
    var ids = Object.keys(state.slots);
    for (var i = 0; i < ids.length; i++) {
      var e = state.slots[ids[i]];
      slotSummary[ids[i]] = {
        revSlot: e.activeRevSlot,
        status: e.status,
        filled: e.filled,
        lastReason: e.lastReason || null,
        visible: e.wrapper ? e.wrapper.style.display !== 'none' : false,
        usedFallback: e.usedFallback
      };
    }
    return {
      status: state.status,
      error: state.error,
      wispUrl: wispUrl,
      vendorBase: vendorBase,
      requestCount: state.requestCount,
      errorCount: state.errorCount,
      slots: slotSummary
    };
  }

  function attachObservers() {
    var pendingTimer = 0;
    var scheduleScan = function () {
      if (pendingTimer) return;
      pendingTimer = setTimeout(function () {
        pendingTimer = 0;
        syncAllSlots();
      }, 120);
    };

    if (typeof MutationObserver === 'function') {
      var mo = new MutationObserver(scheduleScan);
      for (var j = 0; j < OBSERVED_CONTAINERS.length; j++) {
        var c = document.getElementById(OBSERVED_CONTAINERS[j]);
        if (c) mo.observe(c, { attributes: true, attributeFilter: ['style', 'class'] });
      }
    }
    if (typeof ResizeObserver === 'function') {
      var uiBase = document.getElementById('uiBase');
      if (uiBase) {
        var ro = new ResizeObserver(scheduleScan);
        ro.observe(uiBase);
      }
    }
    window.addEventListener('resize', scheduleScan, { passive: true });
  }

  function scheduleInitialBoot() {
    var isFirefox = /firefox/i.test(navigator.userAgent || '');
    var startAt = Date.now();
    var loadFiredAt = document.readyState === 'complete' ? Date.now() : 0;
    if (!loadFiredAt) {
      window.addEventListener('load', function () { loadFiredAt = Date.now(); }, { once: true });
    }

    var begin = function () {
      attachObservers();
      syncAllSlots();
    };

    var waitForGame = function () {
      var wasmReady = Boolean(window.__krunknative_wasm_ready);
      var loadSettled = Boolean(loadFiredAt && (Date.now() - loadFiredAt) >= 1500);
      var timedOut = (Date.now() - startAt) >= 4000;
      if (wasmReady || loadSettled || timedOut) {
        if (typeof window.requestIdleCallback === 'function' && !isFirefox) {
          window.requestIdleCallback(begin, { timeout: 1500 });
        } else {
          begin();
        }
        return;
      }
      setTimeout(waitForGame, 250);
    };

    setTimeout(waitForGame, 250);
  }

  window.__knShelf = {
    boot: boot,
    mountSlot: mountSlot,
    mountAllVisible: syncAllSlots,
    destroyAll: destroyAll,
    getStatus: getStatus
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', scheduleInitialBoot, { once: true });
  } else {
    scheduleInitialBoot();
  }
})();
