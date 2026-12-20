// Zero-SW worker-backed STomp RevIQ ads for KrunkNative web pages.
// Runs RevIQ / GPT / Prebid inside isolated VDOM Web Workers (vendor/rt/vd.js)
// over one shared off-main-thread transport worker (vendor/rt/tw.js) with
// HolyWisp TLS + WebTransport + 0xE5 transparent HTTP/S for ad domains.
(function () {
  'use strict';

  if (typeof window === 'undefined' || typeof document === 'undefined') return;
  if (location.protocol !== 'http:' && location.protocol !== 'https:') return;

  function meta(name) {
    var el = document.querySelector('meta[name="' + name + '"]');
    return el ? (el.getAttribute('content') || '').trim() : '';
  }

  function hasNoAdsQuery() {
    try {
      var q = new URLSearchParams(location.search);
      return q.get('noads') === '1' || q.get('ads') === 'off';
    } catch (e) {
      return false;
    }
  }

  if (meta('kn-ads') === 'off' || hasNoAdsQuery()) return;

  var CANONICAL_AD_HOST = 'krunk.io';
  var AD_FRAME_PATH = '/_/v';
  var DEFAULT_WISP_URL = 'wss://play.krunk.io/wisp/';
  var RETRY_TIMEOUT_MS = 26000;

  var AD_TRANSPARENT_DOMAINS = [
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
    // Major ad creative & SSP CDNs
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

  var SLOT_DEFS = {
    'krunker-io_728x90': { revSlot: 'leaderboard-1', width: 728, height: 90 },
    'krunker-io_300x250_5': { revSlot: 'right-rail-1', width: 300, height: 250 },
    'krunker-io_300x250_3': { revSlot: 'mobile-unit-swap-1', width: 300, height: 250 },
    'krunker-io_300x600': { revSlot: 'left-rail-2', fallbackSlot: 'left-rail-1', width: 300, height: 600 },
    'krunker-io_300x600_2': { revSlot: 'right-rail-2', fallbackSlot: 'right-rail-1', width: 300, height: 600 },
    'krunker-io_728x90_2': { revSlot: 'leaderboard-swap-1', width: 728, height: 90 },
    'krunker-io_728x90_3': { revSlot: 'leaderboard-swap-2', width: 728, height: 90 },
    'krunker-io_728x90_4': { revSlot: 'leaderboard-swap-3', width: 728, height: 90 }
  };

  var OBSERVED_CONTAINERS = [
    'aHider',
    'aHolder',
    'topRightAdHolder',
    'endMidHolder',
    'endAHolderL',
    'endAHolderR',
    'innerBannerHide',
    'rightAHol'
  ];

  var root = meta('kn-root');
  var vendorBase = new URL((root || '') + 'vendor/rt/', location.href).href;
  var wispUrl = meta('kn-wisp') || DEFAULT_WISP_URL;
  var adHost = CANONICAL_AD_HOST;

  var PREFETCH_URLS = [
    'https://js.rev.iq/' + adHost,
    'https://securepubads.g.doubleclick.net/tag/js/gpt.js'
  ];

  var state = {
    status: 'idle',
    error: null,
    transport: null,
    loader: null,
    bootPromise: null,
    slots: {},
    requestCount: 0,
    errorCount: 0
  };

  var slotSeq = 0;

  function renderAdFrameHtml(rawHost, opts) {
    var host = /^[a-z0-9.-]+$/i.test(rawHost || '') ? rawHost.toLowerCase() : CANONICAL_AD_HOST;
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
      '<meta name="color-scheme" content="dark" />' +
      '<meta name="robots" content="noindex, nofollow" />' +
      '<base target="_blank" />' +
      '<link rel="preconnect" href="https://js.rev.iq" crossorigin />' +
      '<link rel="preconnect" href="https://securepubads.g.doubleclick.net" crossorigin />' +
      '<title></title>' +
      '<style>' +
      'html,body{margin:0;padding:0;width:100%;height:100%;overflow:hidden;background:transparent;color:#e5e5e5;font-family:system-ui,-apple-system,sans-serif}' +
      '#v-wrap{position:relative;width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden;border-radius:6px}' +
      '#v-wrap>div{width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden}' +
      '#v-wrap iframe,#v-wrap video{max-width:100%;max-height:100%}' +
      '[data-dev-placeholder]{display:none!important}' +
      '</style>' +
      '<script>(function(){' +
      'window.__reviqRewardedGate=true;' +
      'window.__knAdSlotWatched=true;' +
      'var TAG=' + JSON.stringify(frameTag) + ';' +
      'var SLOT=' + JSON.stringify(slot) + ';' +
      'var MAX_W=' + maxWidth + ';' +
      'var REWARDED_ONLY=' + JSON.stringify(rewardedOnly) + ';' +
      'if(!REWARDED_ONLY){' +
      'var origAdd=EventTarget.prototype.addEventListener;' +
      'EventTarget.prototype.addEventListener=function(t,fn,o){if(t==="click"&&this&&this.hasAttribute&&this.hasAttribute("data-google-rewarded")&&this.getAttribute("data-av-rewarded")!=="true")return;return origAdd.call(this,t,fn,o);};' +
      '}' +
      'var emit=function(st,extra){' +
      'var p=Object.assign({__knAd:true,state:st,tag:TAG,slot:SLOT},extra||{});' +
      'try{if(typeof window.__knAdBridge==="function"){window.__knAdBridge(p);return;}}catch(e){}' +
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
      'if(!e)return;' +
      'if(e.isEmpty){if(++retries<=2){setTimeout(function(){try{pa.refresh([e.slot]);}catch(err){}},4000);}else{emit("empty",{reason:"unfilled"});}return;}' +
      'var w=Array.isArray(e.size)?e.size[0]:0;' +
      'if(MAX_W&&w>MAX_W){emit("empty",{reason:"oversized"});return;}' +
      'markPlaying("gpt");muteMedia(document);' +
      '});' +
      '});' +
      'document.addEventListener("DOMContentLoaded",function(){muteMedia(document);});' +
      'var obs=new MutationObserver(function(){muteMedia(document);var f=document.querySelector("#v-wrap iframe,#v-wrap video");if(f&&(f.offsetWidth>=80||f.offsetHeight>=40))markPlaying("dom");});' +
      'try{obs.observe(document.documentElement,{childList:true,subtree:true});}catch(e){}' +
      '})();</script>' +
      revScript +
      '</head><body><div id="v-wrap">' + bodySlot + '</div></body></html>';
  }

  function buildAdFrameUrl(revSlot, maxWidth, tag) {
    var params = new URLSearchParams();
    if (revSlot) params.set('slot', revSlot);
    if (maxWidth) params.set('mw', String(maxWidth));
    if (tag) params.set('t', tag);
    return 'https://' + adHost + AD_FRAME_PATH + '?' + params.toString();
  }

  function isElementVisible(el) {
    if (!el || !el.isConnected) return false;
    var cur = el;
    while (cur && cur.nodeType === 1) {
      var st = window.getComputedStyle ? window.getComputedStyle(cur) : null;
      if (st) {
        if (st.display === 'none' || st.visibility === 'hidden' || st.opacity === '0') return false;
      }
      cur = cur.parentElement;
    }
    var r = el.getBoundingClientRect();
    return r.width >= 1 && r.height >= 1;
  }

  function openExternalUrl(url) {
    if (typeof url === 'string' && /^https?:\/\//i.test(url)) {
      window.open(url, '_blank', 'noopener,noreferrer');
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
      clearEntryTimer(entry);
    } else if (data.state === 'empty' || data.state === 'error') {
      entry.filled = false;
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
        throw new Error('kn-ads: createDirectTransport missing from api.mjs');
      }
      if (!drMod || typeof drMod.createDirectLoader !== 'function') {
        throw new Error('kn-ads: createDirectLoader missing from dr.mjs');
      }

      return apiMod.createDirectTransport({
        worker: vendorBase + 'tw.js',
        transport: {
          module: vendorBase + 'hw.mjs',
          options: [{
            wisp: wispUrl,
            webTransport: true,
            wasmUrl: vendorBase + 'ht.wasm',
            wasmSimdUrl: vendorBase + 'hts.wasm'
          }],
          webTransport: true,
          transparentDomains: AD_TRANSPARENT_DOMAINS
        }
      }).then(function (transport) {
        state.transport = transport;
        return drMod.createDirectLoader({
          transport: transport,
          wasm: vendorBase + 'rx.wasm',
          workerRewriter: true,
          obfuscateDom: true,
          frameBridge: '__knAdBridge',
          onOpen: openExternalUrl,
          onNavigate: function (url) {
            try {
              if (new URL(url).pathname === AD_FRAME_PATH) return true;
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
        console.warn('[kn-ads] boot failed:', state.error);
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
    if (entry.host && entry.host.parentNode) {
      entry.host.parentNode.removeChild(entry.host);
    }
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
    if (!isElementVisible(el)) return Promise.resolve(false);

    var existing = state.slots[slotId];
    if (existing && (existing.status === 'mounting' || existing.status === 'mounted' || existing.status === 'filled')) {
      return Promise.resolve(true);
    }

    var revSlot = (override && override.revSlot) || def.revSlot;
    var tag = 'kn' + (++slotSeq) + '-' + revSlot.replace(/[^a-z0-9]/gi, '').slice(0, 14);
    var host = document.createElement('div');
    host.className = 'kn-ad-shadow-host';
    host.style.width = def.width + 'px';
    host.style.height = def.height + 'px';
    host.style.maxWidth = '100%';
    host.style.maxHeight = '100%';
    host.style.overflow = 'hidden';
    host.style.margin = '0 auto';
    host.style.position = 'relative';
    el.innerHTML = '';
    el.appendChild(host);

    var entry = {
      id: slotId,
      def: def,
      tag: tag,
      activeRevSlot: revSlot,
      usedFallback: Boolean(override && override.usedFallback),
      status: 'mounting',
      filled: false,
      host: host,
      frame: null,
      timer: 0
    };
    state.slots[slotId] = entry;

    return boot().then(function (loader) {
      if (state.slots[slotId] !== entry || !host.isConnected) return false;
      var targetUrl = buildAdFrameUrl(revSlot, def.width, tag);
      var html = renderAdFrameHtml(adHost, { slot: revSlot, maxWidth: def.width, frameTag: tag });
      return loader.mountShadow(host, targetUrl, {
        html: html,
        preload: true,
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

  function mountAllVisible() {
    var ids = Object.keys(SLOT_DEFS);
    var started = [];
    for (var i = 0; i < ids.length; i++) {
      var id = ids[i];
      var el = document.getElementById(id);
      if (el && isElementVisible(el)) {
        started.push(mountSlot(id));
      }
    }
    return Promise.all(started);
  }

  function destroyAll() {
    var ids = Object.keys(state.slots);
    for (var i = 0; i < ids.length; i++) {
      destroySlotEntry(state.slots[ids[i]]);
    }
    state.slots = {};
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
        usedFallback: e.usedFallback
      };
    }
    return {
      status: state.status,
      error: state.error,
      wispUrl: wispUrl,
      vendorBase: vendorBase,
      adHost: adHost,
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
        if (state.status === 'ready' || state.status === 'booting') {
          mountAllVisible();
        }
      }, 150);
    };

    if (typeof IntersectionObserver === 'function') {
      var io = new IntersectionObserver(function (entries) {
        for (var i = 0; i < entries.length; i++) {
          if (entries[i].isIntersecting && entries[i].target && entries[i].target.id) {
            mountSlot(entries[i].target.id);
          }
        }
      }, { threshold: 0.01 });

      var ids = Object.keys(SLOT_DEFS);
      for (var i = 0; i < ids.length; i++) {
        var el = document.getElementById(ids[i]);
        if (el) io.observe(el);
      }
    }

    if (typeof MutationObserver === 'function') {
      var mo = new MutationObserver(scheduleScan);
      for (var j = 0; j < OBSERVED_CONTAINERS.length; j++) {
        var c = document.getElementById(OBSERVED_CONTAINERS[j]);
        if (c) mo.observe(c, { attributes: true, attributeFilter: ['style', 'class'] });
      }
    }
  }

  function scheduleInitialBoot() {
    var isFirefox = /firefox/i.test(navigator.userAgent || '');
    var lowSpec = (navigator.hardwareConcurrency && navigator.hardwareConcurrency <= 4) ||
      (navigator.deviceMemory && navigator.deviceMemory <= 4);
    var delay = isFirefox || lowSpec ? 1200 : 400;

    setTimeout(function () {
      var start = function () {
        attachObservers();
        mountAllVisible();
      };
      if (typeof window.requestIdleCallback === 'function' && !isFirefox) {
        window.requestIdleCallback(start, { timeout: 1500 });
      } else {
        start();
      }
    }, delay);
  }

  window.knAds = {
    boot: boot,
    mountSlot: mountSlot,
    mountAllVisible: mountAllVisible,
    destroyAll: destroyAll,
    getStatus: getStatus
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', scheduleInitialBoot, { once: true });
  } else {
    scheduleInitialBoot();
  }
})();
