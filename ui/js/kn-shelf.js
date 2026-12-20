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
  var RETRY_TIMEOUT_MS = 22000;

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
      revSlot: 'leaderboard-swap-1', fallbackSlots: ['leaderboard-1', 'leaderboard-swap-2'], width: 728, height: 90, menuOnly: true,
      boxId: 'aContainer',
      ancestors: ['aHider', 'aHolder'],
      fallback: { bottom: 12, centerX: true }
    },
    'krunker-io_300x250_5': {
      revSlot: 'left-rail-1', width: 300, height: 250, menuOnly: true,
      minViewportWidth: 1480,
      boxId: 'topRightAdHolder',
      ancestors: ['aHider', 'aHolder', 'topRightAdHolder'],
      fallback: { top: 80, right: 328 }
    },
    'krunker-io_300x250_3': {
      revSlot: 'mobile-unit-swap-1', fallbackSlots: ['right-rail-1', 'left-rail-1'], width: 300, height: 250, menuOnly: true,
      minViewportWidth: 960,
      boxId: 'adCon',
      revealBoxOnFill: 'adCon',
      skipIfVisible: 'homeStoreAd',
      ancestors: ['aHider', 'aHolder'],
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
    errorCount: 0,
    recentErrors: []
  };

  var slotSeq = 0;

  function ensureOverlay() {
    if (state.overlay && state.overlay.isConnected) return state.overlay;
    try { document.documentElement.style.colorScheme = 'dark'; } catch (e) {}
    var layer = document.createElement('div');
    layer.setAttribute('data-kn-s', '1');
    layer.style.cssText = 'position:fixed;inset:0;pointer-events:none;z-index:25;overflow:hidden;margin:0;padding:0;background:transparent;';
    (document.body || document.documentElement).appendChild(layer);
    state.overlay = layer;
    return layer;
  }

  // Checks ONLY inline styles so cosmetic stylesheet rules (display:none !important)
  // injected by browser extensions cannot fool visibility detection.
  function inlineVisible(el, ignoreId) {
    if (!el || !el.isConnected) return false;
    var cur = el;
    while (cur && cur.nodeType === 1) {
      if (!ignoreId || cur.id !== ignoreId) {
        var st = cur.style;
        if (st) {
          if (st.display === 'none' || st.visibility === 'hidden' || st.opacity === '0') return false;
        }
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

  var AD_FREE_KEY = 'kn:adFreeUntil';
  var AD_FREE_DEFAULT_MS = 3600000;

  var rewardedState = {
    mounted: false,
    ready: false,
    showing: false,
    granted: false,
    pendingMode: null,
    pendingPop: null,
    container: null,
    host: null,
    frame: null,
    pill: null,
    lastReason: null,
    lastSeconds: 0,
    grantedCount: 0,
    visTimer: 0
  };

  function adFreeRemainingMs() {
    try {
      var raw = localStorage.getItem(AD_FREE_KEY);
      var until = raw ? parseInt(raw, 10) : 0;
      if (!isFinite(until) || until <= 0) return 0;
      return Math.max(0, until - Date.now());
    } catch (e) {
      return 0;
    }
  }

  function isAdFree() {
    return adFreeRemainingMs() > 0;
  }

  function grantAdFree(ms) {
    var dur = typeof ms === 'number' && isFinite(ms) && ms > 0 ? ms : AD_FREE_DEFAULT_MS;
    var until = Date.now() + dur;
    try {
      localStorage.setItem(AD_FREE_KEY, String(until));
    } catch (e) {}
    try { syncAllSlots(); } catch (e) {}
    try { syncRewardedPill(); } catch (e) {}
    return until;
  }

  function isMenuFallbackVisible() {
    var menu = document.getElementById('menuHolder');
    if (menu && !inlineVisible(menu)) return false;
    var inGame = document.getElementById('inGameUI');
    if (inGame && inlineVisible(inGame)) return false;
    return Boolean(menu);
  }

  function isSlotDesiredVisible(slotId) {
    if (isAdFree()) return false;
    var def = SLOT_DEFS[slotId];
    if (!def) return false;
    if (def.minViewportWidth && window.innerWidth < def.minViewportWidth) return false;
    if (def.menuOnly && isModalOpen()) return false;
    if (def.skipIfVisible) {
      var skipEl = document.getElementById(def.skipIfVisible);
      if (skipEl && inlineVisible(skipEl)) return false;
    }
    var el = document.getElementById(slotId);
    if (!el) {
      return Boolean(def.menuOnly && isMenuFallbackVisible());
    }
    if (!inlineVisible(el, def.revealBoxOnFill)) return false;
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
      '<meta name="color-scheme" content="dark" />' +
      '<meta name="robots" content="noindex, nofollow" />' +
      '<base target="_blank" />' +
      '<link rel="preconnect" href="https://js.rev.iq" crossorigin />' +
      '<link rel="preconnect" href="https://securepubads.g.doubleclick.net" crossorigin />' +
      '<title></title>' +
      '<style>' +
      'html,body{margin:0;padding:0;width:100%;height:100%;overflow:hidden;color-scheme:dark;background:transparent;color:#e5e5e5;font-family:system-ui,-apple-system,sans-serif}' +
      '#v-wrap{position:relative;width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden;border-radius:6px}' +
      '#v-wrap>div{width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden}' +
      '#v-wrap iframe,#v-wrap video{max-width:100%;max-height:100%;border:0;background:transparent}' +
      '[data-dev-placeholder]{display:none!important}' +
      '</style>' +
      '<script>(function(){' +
      'window.__reviqRewardedGate=true;' +
      'window.__knSlotWatched=true;' +
      'var TAG=' + JSON.stringify(frameTag) + ';' +
      'var SLOT=' + JSON.stringify(slot) + ';' +
      'var MAX_W=' + maxWidth + ';' +
      'var REWARDED_ONLY=' + JSON.stringify(rewardedOnly) + ';' +
      'var origAdd=EventTarget.prototype.addEventListener;' +
      'EventTarget.prototype.addEventListener=function(t,fn,o){if(t==="click"&&this&&this.hasAttribute&&this.hasAttribute("data-google-rewarded")&&this.getAttribute("data-av-rewarded")!=="true")return;return origAdd.call(this,t,fn,o);};' +
      'var emit=function(st,extra){' +
      'var p=Object.assign({__knSh:true,state:st,tag:TAG,slot:SLOT},extra||{});' +
      'try{if(typeof window.__knShelfBridge==="function"){window.__knShelfBridge(p);return;}}catch(e){}' +
      'try{var t=window.top&&window.top!==window?window.top:window.parent;if(t&&t!==window)t.postMessage(p,"*");}catch(e){}' +
      '};' +
      'var muteMedia=function(r){' +
      'if(REWARDED_ONLY)return;' +
      'try{var els=(r||document).querySelectorAll("video,audio");for(var i=0;i<els.length;i++){if(!els[i].dataset.knUserAudio){els[i].muted=true;els[i].setAttribute("muted","");}}}catch(e){}' +
      '};' +
      'var activeSlot=null,heldSlot=null,heldEntry=null,visTimer=0,shownAt=0,earned=0,notified=false,retries=0,creativeRetries=0;' +
      'var stopVisPoll=function(){if(visTimer){clearInterval(visTimer);visTimer=0;}};' +
      'var adOnScreen=function(){' +
      'try{var els=document.querySelectorAll("iframe,ins[id^=\'gpt_unit_\']");for(var i=0;i<els.length;i++){var r=els[i].getBoundingClientRect?els[i].getBoundingClientRect():null;var w=r?r.width:els[i].offsetWidth||0;var h=r?r.height:els[i].offsetHeight||0;if(w>=200&&h>=200)return true;}}catch(e){}' +
      'return false;' +
      '};' +
      'var startVisPoll=function(){' +
      'stopVisPoll();' +
      'visTimer=setInterval(function(){if(!activeSlot){stopVisPoll();return;}emit("rewarded-visible",{visible:adOnScreen()});},450);' +
      '};' +
      'var markPlaying=function(kind){if(notified)return;notified=true;try{var w=document.getElementById("v-wrap");if(w)w.classList.add("kn-live");}catch(e){}emit("playing",{kind:kind||"display"});};' +
      'var hasOnlyBrokenBanner=function(root){' +
      'try{' +
      'var docs=[],queue=[{node:root,depth:0}],seen=[root],crossOrigin=false,visibleFrame=false;' +
      'for(var q=0;q<queue.length&&docs.length<16;q++){' +
      'var item=queue[q];' +
      'var frames=item.node&&item.node.querySelectorAll?item.node.querySelectorAll("iframe"):[];' +
      'for(var i=0;i<frames.length;i++){' +
      'var f=frames[i];var fr=f.getBoundingClientRect?f.getBoundingClientRect():null;' +
      'var isVis=!!(fr&&fr.width>=100&&fr.height>=40);if(isVis)visibleFrame=true;' +
      'try{var cd=f.contentDocument;if(cd&&seen.indexOf(cd)===-1){seen.push(cd);docs.push(cd);if(item.depth<4)queue.push({node:cd,depth:item.depth+1});}}catch(e){if(isVis)crossOrigin=true;}' +
      '}}' +
      'if(crossOrigin)return false;' +
      'var brokenBanner=false,painted=false,textChars=0;' +
      'var chromeRe=/advertisement|ads by|ad options|send feedback|why this ad\\??|seen this ad multiple times|not interested in this ad|ad was inappropriate|ad covered content|stop seeing this ad|thanks\\.?\\s*feedback improves google ads|report this ad|open/gi;' +
      'for(var d=0;d<docs.length;d++){' +
      'var doc=docs[d];if(!doc||!doc.body)continue;var view=doc.defaultView;' +
      'var imgs=doc.querySelectorAll("img");' +
      'for(var k=0;k<imgs.length;k++){' +
      'var im=imgs[k];if(!im.complete)continue;' +
      'if((im.naturalWidth>=80&&im.naturalHeight>=40)||(im.naturalWidth>=48&&im.naturalHeight>=48)){painted=true;continue;}' +
      'if(im.naturalWidth===0){var aw=Number(im.getAttribute("width")||0),ah=Number(im.getAttribute("height")||0),alt=String(im.getAttribute("alt")||""),r=im.getBoundingClientRect();if(aw>=100||ah>=50||/advert/i.test(alt)||(r.width>=100&&r.height>=40))brokenBanner=true;}' +
      '}' +
      'if(!painted){var media=doc.querySelectorAll("canvas,video,svg");for(var m=0;m<media.length;m++){var mr=media[m].getBoundingClientRect();if(mr.width>=80&&mr.height>=40){painted=true;break;}}}' +
      'if(!painted&&view&&typeof view.getComputedStyle==="function"){var els=doc.querySelectorAll("div,a,span,section");for(var b=0;b<els.length&&b<40;b++){var br=els[b].getBoundingClientRect();if(br.width<80||br.height<40)continue;var bg=view.getComputedStyle(els[b]).backgroundImage;if(bg&&bg!=="none"){painted=true;break;}}}' +
      'var txt=(doc.body.innerText||"").replace(chromeRe,"").replace(/\\s+/g," ").trim();textChars+=txt.length;' +
      '}' +
      'if(painted||textChars>=24)return false;' +
      'return brokenBanner||visibleFrame;' +
      '}catch(e){return false;}' +
      '};' +
      'window.__knRevErr=function(){emit("empty",{reason:"rev-error"});};' +
      'if(REWARDED_ONLY){' +
      'window.addEventListener("message",function(ev){' +
      'var cmd=ev&&ev.data&&ev.data.__knAdCmd;' +
      'if(!cmd||!heldEntry)return;' +
      'if(cmd==="show-rewarded"){' +
      'try{var opened=heldEntry.show();if(opened===false)emit("rewarded-closed",{seconds:0});else startVisPoll();}catch(err){emit("rewarded-closed",{seconds:0});}' +
      '}else if(cmd==="refresh-rewarded"){heldEntry.refresh();}' +
      '});' +
      '}' +
      'var triggerRewarded=function(e,pubads){' +
      'if(!e||e.__knShown||typeof e.makeRewardedVisible!=="function")return;' +
      'e.__knShown=true;' +
      'if(!REWARDED_ONLY){e.makeRewardedVisible=function(){return true;};return;}' +
      'var rawShow=e.makeRewardedVisible;' +
      'e.makeRewardedVisible=function(){return true;};' +
      'heldSlot=e.slot||null;' +
      'heldEntry={' +
      'show:function(){activeSlot=e.slot||null;shownAt=Date.now();earned=0;return rawShow.call(e)!==false;},' +
      'refresh:function(){try{if(pubads&&typeof pubads.refresh==="function")pubads.refresh([e.slot]);}catch(err){}}' +
      '};' +
      'emit("rewarded-ready");' +
      '};' +
      'var g=(window.googletag=window.googletag||{});g.cmd=g.cmd||[];' +
      'g.cmd.push(function(){' +
      'var pa=g.pubads&&g.pubads();if(!pa||!pa.addEventListener)return;' +
      'var origOn=pa.addEventListener,origDestroy=g.destroySlots;' +
      'if(!REWARDED_ONLY&&typeof g.defineOutOfPageSlot==="function"){var origOOP=g.defineOutOfPageSlot;var fmt=g.enums&&g.enums.OutOfPageFormat||{};g.defineOutOfPageSlot=function(path,id){if(id===fmt.REWARDED||id===fmt.INTERSTITIAL||id===fmt.WEB_INTERSTITIAL||/rewarded|interstitial/i.test(String(id||"")))return null;return origOOP.apply(g,arguments);};}' +
      'if(REWARDED_ONLY&&typeof origDestroy==="function"){' +
      'g.destroySlots=function(slots){if(heldSlot&&(!slots||slots.indexOf(heldSlot)!==-1)){heldSlot=null;heldEntry=null;activeSlot=null;stopVisPoll();emit("rewarded-cleared");}return origDestroy.apply(this,arguments);};' +
      '}' +
      'pa.addEventListener=function(type,fn){' +
      'if(type==="rewardedSlotReady"&&typeof fn==="function"){return origOn.call(this,type,function(e){triggerRewarded(e,pa);return fn.apply(this,arguments);});}' +
      'return origOn.apply(this,arguments);' +
      '};' +
      'origOn.call(pa,"rewardedSlotReady",function(e){triggerRewarded(e,pa);});' +
      'origOn.call(pa,"rewardedSlotGranted",function(e){if(activeSlot&&e.slot!==activeSlot)return;earned=Math.max(1,Math.round((Date.now()-shownAt)/1000));emit("rewarded-granted",{seconds:earned});});' +
      'origOn.call(pa,"rewardedSlotClosed",function(e){if(activeSlot&&e.slot!==activeSlot)return;stopVisPoll();activeSlot=null;notified=false;emit("rewarded-closed",{seconds:earned});});' +
      'origOn.call(pa,"slotRenderEnded",function(e){' +
      'if(!e||!e.slot||REWARDED_ONLY)return;' +
      'var sw=document.getElementById("v-wrap");' +
      'var sid=typeof e.slot.getSlotElementId==="function"?e.slot.getSlotElementId():"";' +
      'var st=sid?document.getElementById(sid):null;' +
      'if(!sw||!st||!sw.contains(st))return;' +
      'var w=Array.isArray(e.size)?e.size[0]:0;' +
      'var tooWide=MAX_W>0&&w>MAX_W+40;' +
      'if(e.isEmpty||tooWide){' +
      'try{sw.classList.remove("kn-live");}catch(err){}' +
      'if(tooWide){emit("empty",{reason:"too-wide"});return;}' +
      'if(!notified&&++retries<=2){setTimeout(function(){try{if(!notified)pa.refresh([e.slot]);}catch(err){}},2500);}else if(!notified){emit("empty",{reason:"unfilled"});}return;' +
      '}' +
      'retries=0;markPlaying("gpt");muteMedia(document);' +
      'if(creativeRetries<2){setTimeout(function(){if(creativeRetries>=2)return;var wrap=document.getElementById("v-wrap");if(wrap&&hasOnlyBrokenBanner(wrap)){creativeRetries++;try{wrap.classList.remove("kn-live");}catch(err){}notified=false;try{pa.refresh([e.slot]);}catch(err){}}},4200);}' +
      '});' +
      '});' +
      'document.addEventListener("DOMContentLoaded",function(){muteMedia(document);});' +
      'var obs=new MutationObserver(function(){muteMedia(document);});' +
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

  function setRewardedOverlayVisible(show) {
    rewardedState.showing = Boolean(show);
    var c = rewardedState.container;
    if (!c) return;
    if (show) {
      c.style.zIndex = '2147483640';
      c.style.opacity = '1';
      c.style.pointerEvents = 'auto';
      c.style.background = 'rgba(0,0,0,0.82)';
      if (rewardedState.host) rewardedState.host.style.pointerEvents = 'auto';
    } else {
      c.style.zIndex = '-1';
      c.style.opacity = '0';
      c.style.pointerEvents = 'none';
      c.style.background = 'transparent';
      if (rewardedState.host) rewardedState.host.style.pointerEvents = 'none';
    }
  }

  function clickModalButton(pop, selector) {
    if (!pop || !pop.isConnected) return false;
    var btn = pop.querySelector(selector);
    if (btn && typeof btn.click === 'function') {
      try { btn.click(); return true; } catch (e) {}
    }
    return false;
  }

  function finishPendingModal(granted) {
    var pop = rewardedState.pendingPop;
    rewardedState.pendingPop = null;
    if (!pop || !pop.isConnected) return;
    if (!granted) {
      clickModalButton(pop, '.knAdClose');
      return;
    }
    var attempts = 0;
    var tryContinue = function () {
      if (!pop || !pop.isConnected) return;
      var cont = pop.querySelector('.knAdContinue');
      if (cont && !cont.classList.contains('knAdWait')) {
        try { cont.click(); } catch (e) {}
        return;
      }
      if (++attempts < 80) setTimeout(tryContinue, 250);
      else clickModalButton(pop, '.knAdClose');
    };
    tryContinue();
  }

  function handleRewardedMessage(data, frame) {
    var st = data.state;
    if (st === 'rewarded-ready') {
      rewardedState.ready = true;
      rewardedState.lastReason = 'ready';
      if (frame) rewardedState.frame = frame;
      syncRewardedPill();
      return;
    }
    if (st === 'rewarded-cleared') {
      rewardedState.ready = false;
      rewardedState.lastReason = 'cleared';
      rewardedState.frame = null;
      setRewardedOverlayVisible(false);
      syncRewardedPill();
      return;
    }
    if (st === 'rewarded-visible') {
      return;
    }
    if (st === 'rewarded-granted') {
      rewardedState.granted = true;
      rewardedState.grantedCount++;
      rewardedState.lastSeconds = typeof data.seconds === 'number' ? data.seconds : 0;
      rewardedState.lastReason = 'granted';
      if (rewardedState.pendingMode === 'adfree') {
        grantAdFree(AD_FREE_DEFAULT_MS);
      }
      return;
    }
    if (st === 'rewarded-closed') {
      var wasGranted = rewardedState.granted;
      var mode = rewardedState.pendingMode;
      rewardedState.granted = false;
      rewardedState.pendingMode = null;
      rewardedState.ready = false;
      rewardedState.lastSeconds = typeof data.seconds === 'number' ? data.seconds : 0;
      rewardedState.lastReason = wasGranted ? 'completed' : 'closed';
      setRewardedOverlayVisible(false);
      if (mode === 'modal') {
        finishPendingModal(wasGranted);
      }
      if (rewardedState.frame && typeof rewardedState.frame.postMessage === 'function') {
        try { rewardedState.frame.postMessage({ __knAdCmd: 'refresh-rewarded' }); } catch (e) {}
      }
      syncRewardedPill();
    }
  }

  function showRewardedAd(mode, popEl) {
    if (!rewardedState.ready || !rewardedState.frame || rewardedState.showing) return false;
    if (typeof rewardedState.frame.postMessage !== 'function') return false;
    rewardedState.pendingMode = mode || 'direct';
    rewardedState.pendingPop = popEl || null;
    rewardedState.granted = false;
    setRewardedOverlayVisible(true);
    try {
      rewardedState.frame.postMessage({ __knAdCmd: 'show-rewarded' });
      return true;
    } catch (e) {
      setRewardedOverlayVisible(false);
      rewardedState.pendingMode = null;
      rewardedState.pendingPop = null;
      return false;
    }
  }

  function watchForAdFree() {
    if (isAdFree()) return false;
    return showRewardedAd('adfree', null);
  }

  function ensureRewardedPill() {
    if (rewardedState.pill && rewardedState.pill.isConnected) return rewardedState.pill;
    var layer = ensureOverlay();
    var pill = document.createElement('button');
    pill.type = 'button';
    pill.setAttribute('data-kn-perk', '1');
    pill.textContent = '1h Ad-Free';
    pill.style.cssText = 'position:fixed;left:16px;bottom:56px;z-index:20;display:none;align-items:center;gap:6px;padding:6px 12px;border:1px solid rgba(255,214,0,0.45);border-radius:999px;background:rgba(15,15,20,0.82);color:#FFD600;font:600 12px/1.2 system-ui,-apple-system,sans-serif;cursor:pointer;pointer-events:auto;box-shadow:0 2px 8px rgba(0,0,0,0.4);';
    pill.addEventListener('click', function () {
      watchForAdFree();
    });
    layer.appendChild(pill);
    rewardedState.pill = pill;
    return pill;
  }

  function syncRewardedPill() {
    var pill = rewardedState.pill;
    var aHolder = document.getElementById('aHolder');
    var show = Boolean(
      rewardedState.ready &&
      !rewardedState.showing &&
      !isAdFree() &&
      !isModalOpen() &&
      aHolder &&
      inlineVisible(aHolder)
    );
    if (!show) {
      if (pill) pill.style.display = 'none';
      return;
    }
    pill = ensureRewardedPill();
    pill.style.display = 'inline-flex';
  }

  function mountRewardedHost() {
    if (rewardedState.mounted || isAdFree()) return Promise.resolve(false);
    rewardedState.mounted = true;
    var layer = ensureOverlay();
    var container = document.createElement('div');
    container.setAttribute('data-kn-rw', '1');
    container.style.cssText = 'position:fixed;inset:0;width:100vw;height:100vh;z-index:-1;opacity:0;pointer-events:none;background:transparent;color-scheme:dark;overflow:hidden;';
    var host = document.createElement('div');
    host.style.cssText = 'width:100%;height:100%;position:relative;overflow:hidden;pointer-events:none;background:transparent;color-scheme:dark;';
    container.appendChild(host);
    layer.appendChild(container);
    rewardedState.container = container;
    rewardedState.host = host;

    return boot().then(function (loader) {
      if (!host.isConnected) return false;
      var targetUrl = buildFrameUrl('rewarded', 0, 'rewarded');
      var html = renderFrameHtml(CANONICAL_HOST, { slot: 'rewarded', frameTag: 'rewarded' });
      return loader.mountShadow(host, targetUrl, {
        html: html,
        preload: true,
        useEdgeBundle: false,
        workerUrl: vendorBase + 'vd.js',
        isolation: 'ad'
      }).then(function (frame) {
        rewardedState.frame = frame;
        return true;
      });
    }).catch(function () {
      rewardedState.mounted = false;
      if (container.parentNode) container.parentNode.removeChild(container);
      rewardedState.container = null;
      rewardedState.host = null;
      rewardedState.frame = null;
      return false;
    });
  }

  function maybeInterceptRewardedModal(el) {
    if (!el || !el.isConnected || rewardedState.showing || !rewardedState.ready) return;
    if (el.id === 'genericPop') {
      var cls = el.className || '';
      if (typeof cls !== 'string' || cls.indexOf('knAdPop') === -1) return;
      if (!inlineVisible(el)) return;
    } else if (el.id === 'knAdStrikePop') {
      if (!inlineVisible(el)) return;
    } else {
      return;
    }
    showRewardedAd('modal', el);
  }

  function setWrapperShown(wrapper, show) {
    if (!wrapper) return;
    if (show) {
      wrapper.style.setProperty('display', 'block', 'important');
      wrapper.style.setProperty('visibility', 'visible', 'important');
    } else {
      wrapper.style.setProperty('display', 'none', 'important');
    }
  }

  function revealEntryBox(entry, show) {
    if (!entry || !entry.def || !entry.def.revealBoxOnFill) return;
    var box = document.getElementById(entry.def.revealBoxOnFill);
    if (!box) return;
    if (show) {
      entry.revealedBox = true;
      box.style.display = 'block';
      box.style.width = entry.def.width + 'px';
      box.style.height = entry.def.height + 'px';
      box.style.background = 'transparent';
    } else if (entry.revealedBox) {
      entry.revealedBox = false;
      box.style.display = 'none';
    }
  }

  function getFallbackList(def) {
    if (!def) return [];
    if (Array.isArray(def.fallbackSlots) && def.fallbackSlots.length > 0) return def.fallbackSlots;
    return def.fallbackSlot ? [def.fallbackSlot] : [];
  }

  function advanceOrMarkEmpty(entry) {
    var fallbacks = getFallbackList(entry.def);
    if (entry.fallbackIdx < fallbacks.length) {
      entry.activeRevSlot = fallbacks[entry.fallbackIdx];
      entry.fallbackIdx++;
      remountSlot(entry.id);
      return;
    }
    entry.status = 'empty';
    revealEntryBox(entry, false);
    if (entry.wrapper) {
      setWrapperShown(entry.wrapper, false);
      entry.wrapper.style.opacity = '0';
      entry.wrapper.style.pointerEvents = 'none';
    }
    if ((entry.recoveryCycle || 0) < 2) {
      var nextCycle = (entry.recoveryCycle || 0) + 1;
      clearEntryTimer(entry);
      entry.timer = setTimeout(function () {
        if (state.slots[entry.id] !== entry || entry.filled) return;
        if (!isSlotDesiredVisible(entry.id)) return;
        destroySlotEntry(entry);
        delete state.slots[entry.id];
        mountSlot(entry.id, { revSlot: entry.def.revSlot, fallbackIdx: 0, recoveryCycle: nextCycle });
      }, 35000);
    }
  }

  function handleFrameMessage(data, frame) {
    if (!data || typeof data !== 'object') return;
    var tag = typeof data.tag === 'string' ? data.tag : '';
    if (!tag) return;
    if (tag === 'rewarded') {
      handleRewardedMessage(data, frame);
      return;
    }
    var entry = findEntryByTag(tag);
    if (!entry) return;

    if (data.state === 'playing') {
      entry.filled = true;
      entry.status = 'filled';
      entry.lastReason = data.kind || 'playing';
      if (entry.def.revealBoxOnFill) {
        revealEntryBox(entry, true);
        var hostTarget = document.getElementById(entry.id);
        if (entry.wrapper && hostTarget) {
          positionWrapper(entry.wrapper, entry.host, hostTarget, entry.def);
        }
      }
      if (entry.wrapper) {
        setWrapperShown(entry.wrapper, true);
        entry.wrapper.style.opacity = '1';
        entry.wrapper.style.pointerEvents = 'auto';
      }
      if (entry.host) {
        entry.host.style.opacity = '1';
      }
      clearEntryTimer(entry);
    } else if (data.state === 'empty' || data.state === 'error') {
      if (entry.filled) return;
      entry.lastReason = data.reason || data.state;
      clearEntryTimer(entry);
      advanceOrMarkEmpty(entry);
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
          onError: function (err) {
            state.errorCount++;
            try {
              var detail = '';
              if (err && typeof err === 'object') {
                var e = err.error;
                var emsg = (e && (e.message || (typeof e.status !== 'undefined' ? 'status ' + e.status : ''))) ||
                  err.message || (e ? String(e) : '');
                var parts = [];
                if (err.stage) parts.push('[' + err.stage + ']');
                if (err.url) parts.push(err.url);
                if (emsg && emsg !== err.url) parts.push(emsg);
                detail = parts.join(' ') || String(err);
              } else {
                detail = err ? String(err) : 'error';
              }
              state.recentErrors.push(detail.slice(0, 220));
              if (state.recentErrors.length > 10) state.recentErrors.shift();
            } catch (e) {}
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
    return mountSlot(slotId, {
      revSlot: entry.activeRevSlot,
      fallbackIdx: entry.fallbackIdx,
      recoveryCycle: entry.recoveryCycle
    });
  }

  function mountSlot(slotId, override) {
    var def = SLOT_DEFS[slotId];
    if (!def) return Promise.resolve(false);
    if (!isSlotDesiredVisible(slotId)) return Promise.resolve(false);
    var el = document.getElementById(slotId);
    if (!el && !def.menuOnly) return Promise.resolve(false);

    var existing = state.slots[slotId];
    if (existing) {
      if (existing.wrapper) {
        if (existing.status === 'empty') {
          setWrapperShown(existing.wrapper, false);
          revealEntryBox(existing, false);
        } else {
          setWrapperShown(existing.wrapper, true);
          positionWrapper(existing.wrapper, existing.host, el, def);
        }
      }
      if (existing.status === 'mounting' || existing.status === 'mounted' || existing.status === 'filled' || existing.status === 'empty') {
        return Promise.resolve(existing.status !== 'empty');
      }
    }

    var revSlot = (override && override.revSlot) || def.revSlot;
    var tag = 'kn' + (++slotSeq) + '-' + revSlot.replace(/[^a-z0-9]/gi, '').slice(0, 14);
    var layer = ensureOverlay();

    var wrapper = document.createElement('div');
    wrapper.setAttribute('data-kn-cell', '1');
    wrapper.style.pointerEvents = 'none';
    wrapper.style.opacity = '0.01';
    wrapper.style.overflow = 'hidden';
    wrapper.style.borderRadius = '6px';
    wrapper.style.background = 'transparent';
    wrapper.style.colorScheme = 'dark';
    setWrapperShown(wrapper, true);

    var host = document.createElement('div');
    host.style.width = def.width + 'px';
    host.style.height = def.height + 'px';
    host.style.position = 'relative';
    host.style.overflow = 'hidden';
    host.style.background = 'transparent';
    positionWrapper(wrapper, host, el, def);
    wrapper.appendChild(host);
    layer.appendChild(wrapper);

    var entry = {
      id: slotId,
      def: def,
      tag: tag,
      activeRevSlot: revSlot,
      fallbackIdx: override && typeof override.fallbackIdx === 'number' ? override.fallbackIdx : 0,
      recoveryCycle: override && typeof override.recoveryCycle === 'number' ? override.recoveryCycle : 0,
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
          advanceOrMarkEmpty(entry);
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
      if (!el && !def.menuOnly) continue;
      var want = isSlotDesiredVisible(id);
      var entry = state.slots[id];
      if (want) {
        if (entry && entry.wrapper) {
          if (entry.status === 'empty') {
            setWrapperShown(entry.wrapper, false);
            revealEntryBox(entry, false);
          } else {
            if (entry.filled && entry.def.revealBoxOnFill) revealEntryBox(entry, true);
            setWrapperShown(entry.wrapper, true);
            positionWrapper(entry.wrapper, entry.host, el, def);
          }
        } else {
          toMount.push(id);
        }
      } else if (entry && entry.wrapper) {
        setWrapperShown(entry.wrapper, false);
        revealEntryBox(entry, false);
      }
    }
    syncRewardedPill();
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
    if (rewardedState.frame && typeof rewardedState.frame.destroy === 'function') {
      try { rewardedState.frame.destroy(); } catch (e) {}
    }
    rewardedState.frame = null;
    rewardedState.mounted = false;
    rewardedState.ready = false;
    rewardedState.showing = false;
    rewardedState.granted = false;
    rewardedState.pendingMode = null;
    rewardedState.pendingPop = null;
    rewardedState.container = null;
    rewardedState.host = null;
    rewardedState.pill = null;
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
        usedFallback: e.fallbackIdx > 0
      };
    }
    return {
      status: state.status,
      error: state.error,
      wispUrl: wispUrl,
      vendorBase: vendorBase,
      requestCount: state.requestCount,
      errorCount: state.errorCount,
      recentErrors: state.recentErrors.slice(),
      analytics: {
        id: gaState.id,
        mode: gaState.mode,
        sentCount: gaState.sentCount
      },
      rewarded: {
        mounted: rewardedState.mounted,
        ready: rewardedState.ready,
        showing: rewardedState.showing,
        grantedCount: rewardedState.grantedCount,
        lastReason: rewardedState.lastReason,
        lastSeconds: rewardedState.lastSeconds,
        adFree: isAdFree(),
        adFreeRemainingMs: adFreeRemainingMs()
      },
      slots: slotSummary
    };
  }

  // ---- GA4 v2 analytics over the shared STomp DirectTransport (0xE5) ----
  function detectGaId() {
    var fromMeta = meta('kn-ga');
    if (/^G-[A-Z0-9]+$/i.test(fromMeta)) return fromMeta;
    try {
      var scripts = document.querySelectorAll('script[src*="googletagmanager.com/gtag/js"]');
      for (var i = 0; i < scripts.length; i++) {
        var m = /[?&]id=(G-[A-Z0-9]+)/i.exec(scripts[i].getAttribute('src') || '');
        if (m) return m[1];
      }
    } catch (e) {}
    return 'G-6EGYKRF020';
  }

  var gaState = {
    id: detectGaId(),
    mode: 'pending',
    scriptFailed: false,
    sentCount: 0,
    session: null,
    visibleSinceMs: document.hidden ? 0 : Date.now(),
    engagedSent: false,
    wrappedGtag: false
  };

  window.addEventListener('error', function (ev) {
    try {
      var t = ev && ev.target;
      if (t && t.tagName === 'SCRIPT' && t.src && /googletagmanager\.com\/gtag\/js/i.test(t.src)) {
        gaState.scriptFailed = true;
      }
    } catch (e) {}
  }, true);

  function isGtagHealthy(id) {
    if (gaState.scriptFailed) return false;
    try {
      var gtm = window.google_tag_manager;
      if (!gtm || typeof gtm !== 'object') return false;
      var container = gtm[id];
      if (!container || typeof container !== 'object') return false;
      return Object.keys(container).length > 0 || typeof gtm.dataLayer === 'object';
    } catch (e) {
      return false;
    }
  }

  function resolveGaSession() {
    var now = Date.now();
    var storage = null;
    try { storage = window.localStorage; } catch (e) {}
    var cid = '';
    var sid = '';
    var sct = 1;
    var last = 0;
    var firstVisit = false;
    var sessionStart = false;
    if (storage) {
      try {
        cid = storage.getItem('kn:ga:cid') || '';
        sid = storage.getItem('kn:ga:sid') || '';
        sct = parseInt(storage.getItem('kn:ga:sct') || '0', 10) || 0;
        last = parseInt(storage.getItem('kn:ga:last') || '0', 10) || 0;
      } catch (e) {}
    }
    if (!cid) {
      cid = String(Math.floor(Math.random() * 2000000000)) + '.' + String(Math.floor(now / 1000));
      firstVisit = true;
    }
    if (!sid || !last || (now - last) > 1800000) {
      sid = String(Math.floor(now / 1000));
      sct = Math.max(0, sct) + 1;
      sessionStart = true;
    }
    if (storage) {
      try {
        storage.setItem('kn:ga:cid', cid);
        storage.setItem('kn:ga:sid', sid);
        storage.setItem('kn:ga:sct', String(sct));
        storage.setItem('kn:ga:last', String(now));
      } catch (e) {}
    }
    return { cid: cid, sid: sid, sct: sct, firstVisit: firstVisit, sessionStart: sessionStart };
  }

  function buildGa4CollectUrl(eventName, opts) {
    if (!gaState.session) gaState.session = resolveGaSession();
    var s = gaState.session;
    var p = new URLSearchParams();
    p.set('v', '2');
    p.set('tid', gaState.id);
    p.set('gtm', '45je51');
    p.set('_p', String(Math.floor(Math.random() * 2000000000)));
    p.set('cid', s.cid);
    p.set('ul', String(navigator.language || 'en-us').toLowerCase());
    if (typeof screen !== 'undefined' && screen.width && screen.height) {
      p.set('sr', String(screen.width) + 'x' + String(screen.height));
    }
    p.set('sid', s.sid);
    p.set('sct', String(Math.max(1, s.sct)));
    p.set('seg', gaState.engagedSent || (opts && opts.engagementMs > 0) ? '1' : '0');
    p.set('dl', (opts && opts.url) || window.location.href);
    p.set('dt', String((opts && opts.title) || document.title || 'krunk.io').slice(0, 200));
    if (document.referrer) p.set('dr', document.referrer);
    p.set('en', eventName);
    p.set('_ee', '1');
    if (opts && opts.firstVisit) p.set('_fv', '1');
    if (opts && opts.sessionStart) p.set('_ss', '1');
    if (opts && typeof opts.engagementMs === 'number' && opts.engagementMs > 0) {
      p.set('_et', String(Math.round(opts.engagementMs)));
    }
    var ep = opts && opts.eventParams;
    if (ep && typeof ep === 'object') {
      var keys = Object.keys(ep);
      for (var i = 0; i < keys.length; i++) {
        var k = keys[i];
        var v = ep[k];
        if (v === null || v === undefined || !/^[a-zA-Z0-9_]{1,40}$/.test(k)) continue;
        if (typeof v === 'number' && isFinite(v)) p.set('epn.' + k, String(v));
        else if (typeof v === 'boolean') p.set('ep.' + k, v ? 'true' : 'false');
        else if (typeof v === 'string' && v.length > 0) p.set('ep.' + k, v.slice(0, 100));
      }
    }
    return 'https://www.google-analytics.com/g/collect?' + p.toString();
  }

  function sendProxiedGa4Event(eventName, opts) {
    try {
      var bootRef = state.transport ? Promise.resolve(state.transport) : boot().then(function () { return state.transport; });
      return bootRef.then(function (transport) {
        if (!transport || typeof transport.request !== 'function') return;
        var url = buildGa4CollectUrl(eventName, opts);
        var headers = [
          ['accept', '*/*'],
          ['accept-language', navigator.language || 'en-US,en;q=0.9'],
          ['user-agent', navigator.userAgent || ''],
          ['origin', window.location.origin],
          ['referer', window.location.origin + '/']
        ];
        return transport.request(new URL(url), 'POST', null, headers, undefined).then(function (res) {
          gaState.sentCount++;
          if (res && res.body && typeof res.body.cancel === 'function') {
            return res.body.cancel().catch(function () {});
          }
        });
      }).catch(function () {});
    } catch (e) {
      return Promise.resolve();
    }
  }

  function flushGaEngagement() {
    if (gaState.mode !== 'stomp' || !gaState.visibleSinceMs) return;
    var elapsed = Date.now() - gaState.visibleSinceMs;
    gaState.visibleSinceMs = document.hidden ? 0 : Date.now();
    if (elapsed < 1000) return;
    gaState.engagedSent = true;
    sendProxiedGa4Event('user_engagement', { engagementMs: elapsed });
  }

  function activateGaFallback() {
    try {
      if (isGtagHealthy(gaState.id)) {
        gaState.mode = 'native';
        return;
      }
      gaState.mode = 'stomp';
      var sess = gaState.session || (gaState.session = resolveGaSession());
      sendProxiedGa4Event('page_view', { firstVisit: sess.firstVisit, sessionStart: sess.sessionStart });

      if (!gaState.wrappedGtag) {
        gaState.wrappedGtag = true;
        var prevGtag = typeof window.gtag === 'function' ? window.gtag : null;
        window.gtag = function () {
          try {
            if (prevGtag) prevGtag.apply(window, arguments);
          } catch (e) {}
          try {
            if (arguments[0] === 'event' && typeof arguments[1] === 'string') {
              sendProxiedGa4Event(arguments[1], { eventParams: arguments[2] });
            }
          } catch (e) {}
        };
      }

      document.addEventListener('visibilitychange', function () {
        try {
          if (document.hidden) flushGaEngagement();
          else gaState.visibleSinceMs = Date.now();
        } catch (e) {}
      });
      window.addEventListener('pagehide', function () {
        try { flushGaEngagement(); } catch (e) {}
      });
    } catch (e) {}
  }

  function attachObservers() {
    try {
      var pendingTimer = 0;
      var scheduleScan = function () {
        if (pendingTimer) return;
        pendingTimer = setTimeout(function () {
          pendingTimer = 0;
          try { syncAllSlots(); } catch (e) {}
        }, 120);
      };

      if (typeof MutationObserver === 'function') {
        var mo = new MutationObserver(scheduleScan);
        for (var j = 0; j < OBSERVED_CONTAINERS.length; j++) {
          var c = document.getElementById(OBSERVED_CONTAINERS[j]);
          if (c) mo.observe(c, { attributes: true, attributeFilter: ['style', 'class'] });
        }
        var gp = document.getElementById('genericPop');
        if (gp) {
          var gpo = new MutationObserver(function () {
            try { maybeInterceptRewardedModal(gp); } catch (e) {}
          });
          gpo.observe(gp, { attributes: true, attributeFilter: ['class', 'style'], childList: true });
        }
        if (document.body) {
          var bo = new MutationObserver(function (muts) {
            try {
              for (var m = 0; m < muts.length; m++) {
                var added = muts[m].addedNodes;
                for (var n = 0; n < added.length; n++) {
                  if (added[n] && added[n].id === 'knAdStrikePop') {
                    maybeInterceptRewardedModal(added[n]);
                  }
                }
              }
            } catch (e) {}
          });
          bo.observe(document.body, { childList: true });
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
    } catch (e) {}
  }

  function scheduleInitialBoot() {
    try {
      var isFirefox = /firefox/i.test(navigator.userAgent || '');
      var startAt = Date.now();
      var wasmReadyAt = window.__krunknative_wasm_ready ? Date.now() : 0;
      var loadFiredAt = document.readyState === 'complete' ? Date.now() : 0;
      if (!loadFiredAt) {
        window.addEventListener('load', function () { loadFiredAt = Date.now(); }, { once: true });
      }

      var begin = function () {
        try {
          attachObservers();
          syncAllSlots();
          setTimeout(function () {
            try { mountRewardedHost(); } catch (e) {}
          }, 1200);
          setTimeout(activateGaFallback, 1500);
        } catch (e) {}
      };

      var settleDelay = isFirefox ? 1000 : 350;
      var waitForGame = function () {
        try {
          if (window.__krunknative_wasm_ready && !wasmReadyAt) wasmReadyAt = Date.now();
          var readyAndSettled = Boolean(wasmReadyAt && (Date.now() - wasmReadyAt) >= settleDelay);
          var staticNoWasm = Boolean(window.__krunknative_wasm_missing);
          var longTimeout = Boolean(loadFiredAt && (Date.now() - startAt) >= 12000);
          if (readyAndSettled || staticNoWasm || longTimeout) {
            begin();
            return;
          }
          setTimeout(waitForGame, 200);
        } catch (e) {}
      };

      setTimeout(waitForGame, 300);
    } catch (e) {}
  }

  window.__knShelf = {
    boot: boot,
    mountSlot: mountSlot,
    mountAllVisible: syncAllSlots,
    destroyAll: destroyAll,
    getStatus: getStatus,
    rewarded: {
      isReady: function () { return rewardedState.ready; },
      show: function () { return showRewardedAd('direct', null); },
      watchForAdFree: watchForAdFree,
      isAdFree: isAdFree,
      adFreeRemainingMs: adFreeRemainingMs
    }
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', scheduleInitialBoot, { once: true });
  } else {
    scheduleInitialBoot();
  }
})();
