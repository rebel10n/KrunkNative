'use strict';

// Browser embed runtime wrapper for KrunkNative WASM (KN_SDK_EMBED=1).
// Coordinates host-owned <canvas>, pointer lock, input focus handoff, settings JSON,
// custom transport injection, runtime models/viewmodels/accessories, and KNW1 custom events.

const ACCESSORY_SLOTS = {
  head: 0,
  back: 1,
  face: 2,
  hands: 3,
  aura: 4
};

function resolveSlot(slot) {
  if (typeof slot === 'number' && slot >= 0 && slot <= 4) return slot | 0;
  if (typeof slot === 'string' && Object.prototype.hasOwnProperty.call(ACCESSORY_SLOTS, slot)) {
    return ACCESSORY_SLOTS[slot];
  }
  return -1;
}

function toUint8Array(data) {
  if (!data) return null;
  if (data instanceof Uint8Array) return data;
  if (data instanceof ArrayBuffer) return new Uint8Array(data);
  if (ArrayBuffer.isView(data)) return new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
  return null;
}

function allocUtf8(mod, str) {
  if (!mod || typeof mod.stringToNewUTF8 !== 'function') return 0;
  return mod.stringToNewUTF8(String(str));
}

function allocBytes(mod, u8) {
  if (!mod || !u8 || u8.byteLength === 0 || typeof mod._malloc !== 'function' || !mod.HEAPU8) return 0;
  const ptr = mod._malloc(u8.byteLength);
  if (ptr) mod.HEAPU8.set(u8, ptr);
  return ptr;
}

function normalizeAssetPath(p) {
  let s = String(p || '').trim();
  while (s.startsWith('/')) s = s.slice(1);
  if (s.startsWith('assets/')) s = s.slice(7);
  return s;
}

function normalizeAssetManifest(manifest) {
  if (!manifest) return null;
  const out = Object.create(null);
  const add = (rawPath, val) => {
    const rel = normalizeAssetPath(rawPath);
    if (!rel) return;
    if (val === false || val === 0 || val === null || val === undefined || val === '') return;
    const normalizedVal = typeof val === 'string' ? val : true;
    out[rel] = normalizedVal;
    out['assets/' + rel] = normalizedVal;
  };
  if (Array.isArray(manifest)) {
    for (let i = 0; i < manifest.length; i++) {
      if (typeof manifest[i] === 'string') add(manifest[i], true);
    }
  } else if (typeof manifest === 'object') {
    for (const [k, v] of Object.entries(manifest)) {
      add(k, v);
    }
  } else {
    return null;
  }
  return out;
}

function loadScript(url) {
  return new Promise((resolve, reject) => {
    if (typeof document === 'undefined') {
      resolve();
      return;
    }
    const s = document.createElement('script');
    s.src = url;
    s.async = true;
    s.onload = () => resolve();
    s.onerror = () => reject(new Error('krunknative/client: failed to load ' + url));
    document.head.appendChild(s);
  });
}

function mount(canvas, opts) {
  if (!canvas) return Promise.reject(new Error('krunknative/client: canvas is required'));
  opts = opts || {};

  const initialSettings = Object.assign({}, opts.settings || {});
  if (typeof opts.hideDefaultHud === 'boolean') initialSettings.hideDefaultHud = opts.hideDefaultHud;
  if (typeof opts.hideCrosshair === 'boolean') initialSettings.hideCrosshair = opts.hideCrosshair;
  if (typeof opts.hideDefaultWeapon === 'boolean') initialSettings.hideDefaultWeapon = opts.hideDefaultWeapon;
  const settings = Object.assign({
    fov: 90,
    weaponFov: 70,
    sensitivityX: 1,
    sensitivityY: 1,
    aimSensitivity: 1,
    invertY: false,
    renderScale: 1,
    preset: 'high',
    graphicsPreset: 'high',
    shadows: true,
    antialias: true,
    lighting: 2,
    pbr: true,
    bloom: true,
    taa: true,
    physicalSky: true,
    volumetricShafts: false,
    localLightShadows: true,
    sharpen: 1,
    rtMode: 1,
    rtPreset: 0,
    rtScale: 0.5,
    rtSamples: 1,
    rtDenoise: true,
    masterVolume: 0.7,
    sfxVolume: 1,
    showViewmodel: true,
    leftHanded: false,
    hideDefaultHud: false,
    hideCrosshair: false,
    hideDefaultWeapon: false,
    crosshair: {},
    keybinds: {}
  }, initialSettings);

  let focusMode = 'canvas';
  let activeTransport = opts.transport || null;
  const plListeners = new Set();
  const evListeners = new Set();
  const frameListeners = new Set();
  const models = new Map();
  const viewmodels = new Map();
  const worldWeapons = new Map();
  const accessories = new Map();
  const worldMeshes = new Map();
  let cachedFontBytes = null;

  const getMod = () => {
    if (opts.module) return opts.module;
    if (typeof window !== 'undefined' && window.Module) return window.Module;
    return null;
  };

  const applyEditorTheme = (mod, theme) => {
    if (!theme || typeof theme !== 'object') return false;
    if (typeof document !== 'undefined' && document.documentElement && document.documentElement.style) {
      const st = document.documentElement.style;
      if (theme.bg) st.setProperty('--kn-editor-bg', String(theme.bg));
      if (theme.surface) st.setProperty('--kn-editor-surface', String(theme.surface));
      if (theme.accent) st.setProperty('--kn-editor-accent', String(theme.accent));
      if (theme.text) st.setProperty('--kn-editor-text', String(theme.text));
      if (theme.border) st.setProperty('--kn-editor-border', String(theme.border));
    }
    if (mod && typeof mod._kn_sdk_client_set_editor_theme_json === 'function') {
      const ptr = allocUtf8(mod, JSON.stringify(theme));
      if (!ptr) return false;
      try {
        return !!mod._kn_sdk_client_set_editor_theme_json(ptr);
      } finally {
        if (typeof mod._free === 'function') mod._free(ptr);
      }
    }
    return true;
  };

  const pushFontBytes = (mod, bytes) => {
    const u8 = toUint8Array(bytes);
    if (!mod || !u8 || u8.byteLength === 0 || typeof mod._kn_sdk_client_load_font_memory !== 'function') return false;
    const ptr = allocBytes(mod, u8);
    if (!ptr) return false;
    try {
      return !!mod._kn_sdk_client_load_font_memory(ptr, u8.byteLength);
    } finally {
      if (typeof mod._free === 'function') mod._free(ptr);
    }
  };

  const applySettingsToWasm = (mod, obj) => {
    if (!mod || typeof mod._kn_sdk_client_apply_settings_json !== 'function') return;
    const ptr = allocUtf8(mod, JSON.stringify(obj));
    if (!ptr) return;
    try {
      mod._kn_sdk_client_apply_settings_json(ptr);
    } finally {
      if (typeof mod._free === 'function') mod._free(ptr);
    }
  };

  const pushClassModelToWasm = (mod, key, bytes, modelOpts) => {
    if (!mod || typeof mod._kn_sdk_register_class_model !== 'function') return false;
    const u8 = toUint8Array(bytes);
    const keyPtr = allocUtf8(mod, key);
    const dataPtr = u8 ? allocBytes(mod, u8) : 0;
    const fmtGlb = (modelOpts && (modelOpts.format === 'glb' || modelOpts.format === 'gltf')) ? 1 : 0;
    const scale = (modelOpts && typeof modelOpts.scale === 'number') ? modelOpts.scale : 1.0;
    const yOff = (modelOpts && typeof modelOpts.yOffset === 'number') ? modelOpts.yOffset : 0.0;
    try {
      const ok = !!mod._kn_sdk_register_class_model(keyPtr, dataPtr, u8 ? u8.byteLength : 0, fmtGlb, scale, yOff);
      if (ok && modelOpts && typeof modelOpts.rotY === 'number' && typeof mod._kn_sdk_set_class_model_rot_y === 'function') {
        mod._kn_sdk_set_class_model_rot_y(keyPtr, modelOpts.rotY);
      }
      return ok;
    } finally {
      if (typeof mod._free === 'function') {
        if (keyPtr) mod._free(keyPtr);
        if (dataPtr) mod._free(dataPtr);
      }
    }
  };

  const pushViewmodelToWasm = (mod, weaponKey, bytes, modelOpts) => {
    if (!mod || typeof mod._kn_sdk_register_viewmodel !== 'function') return false;
    const u8 = toUint8Array(bytes);
    const keyPtr = allocUtf8(mod, weaponKey);
    const dataPtr = u8 ? allocBytes(mod, u8) : 0;
    const fmtGlb = (modelOpts && (modelOpts.format === 'glb' || modelOpts.format === 'gltf')) ? 1 : 0;
    const scale = (modelOpts && typeof modelOpts.scale === 'number') ? modelOpts.scale : 1.0;
    const offX = (modelOpts && typeof modelOpts.offX === 'number') ? modelOpts.offX : 0.0;
    const offY = (modelOpts && typeof modelOpts.offY === 'number') ? modelOpts.offY : 0.0;
    const offZ = (modelOpts && typeof modelOpts.offZ === 'number') ? modelOpts.offZ : 0.0;
    try {
      return !!mod._kn_sdk_register_viewmodel(keyPtr, dataPtr, u8 ? u8.byteLength : 0, fmtGlb, scale, offX, offY, offZ);
    } finally {
      if (typeof mod._free === 'function') {
        if (keyPtr) mod._free(keyPtr);
        if (dataPtr) mod._free(dataPtr);
      }
    }
  };

  const pushWorldWeaponToWasm = (mod, weaponKey, bytes, modelOpts) => {
    if (!mod || typeof mod._kn_sdk_register_world_weapon !== 'function') return false;
    const u8 = toUint8Array(bytes);
    const keyPtr = allocUtf8(mod, weaponKey);
    const dataPtr = u8 ? allocBytes(mod, u8) : 0;
    const fmtGlb = (modelOpts && (modelOpts.format === 'glb' || modelOpts.format === 'gltf')) ? 1 : 0;
    const scale = (modelOpts && typeof modelOpts.scale === 'number') ? modelOpts.scale : 1.0;
    const offX = (modelOpts && typeof modelOpts.offX === 'number') ? modelOpts.offX : 0.0;
    const offY = (modelOpts && typeof modelOpts.offY === 'number') ? modelOpts.offY : 0.0;
    const offZ = (modelOpts && typeof modelOpts.offZ === 'number') ? modelOpts.offZ : 0.0;
    try {
      return !!mod._kn_sdk_register_world_weapon(keyPtr, dataPtr, u8 ? u8.byteLength : 0, fmtGlb, scale, offX, offY, offZ);
    } finally {
      if (typeof mod._free === 'function') {
        if (keyPtr) mod._free(keyPtr);
        if (dataPtr) mod._free(dataPtr);
      }
    }
  };

  const pushAccessoryToWasm = (mod, playerUid, slotIdx, bytes, modelOpts) => {
    if (!mod) return false;
    const hasOffsetFn = typeof mod._kn_sdk_set_player_accessory_offset === 'function';
    const hasBaseFn = typeof mod._kn_sdk_set_player_accessory === 'function';
    if (!hasOffsetFn && !hasBaseFn) return false;
    const u8 = toUint8Array(bytes);
    const dataPtr = u8 ? allocBytes(mod, u8) : 0;
    const fmtGlb = (modelOpts && (modelOpts.format === 'glb' || modelOpts.format === 'gltf')) ? 1 : 0;
    const scale = (modelOpts && typeof modelOpts.scale === 'number') ? modelOpts.scale : 1.0;
    const offX = (modelOpts && typeof modelOpts.offX === 'number') ? modelOpts.offX : 0.0;
    const offY = (modelOpts && typeof modelOpts.offY === 'number') ? modelOpts.offY : 0.0;
    const offZ = (modelOpts && typeof modelOpts.offZ === 'number') ? modelOpts.offZ : 0.0;
    try {
      if (hasOffsetFn) {
        return !!mod._kn_sdk_set_player_accessory_offset(playerUid | 0, slotIdx | 0, dataPtr, u8 ? u8.byteLength : 0, fmtGlb, scale, offX, offY, offZ);
      }
      return !!mod._kn_sdk_set_player_accessory(playerUid | 0, slotIdx | 0, dataPtr, u8 ? u8.byteLength : 0, fmtGlb, scale);
    } finally {
      if (dataPtr && typeof mod._free === 'function') mod._free(dataPtr);
    }
  };

  const pushWorldMeshToWasm = (mod, id, bytes, wmOpts) => {
    if (!mod || typeof mod._kn_sdk_register_world_mesh !== 'function') return false;
    const u8 = toUint8Array(bytes);
    if (!u8 || u8.byteLength === 0) return false;
    const idPtr = allocUtf8(mod, id);
    const dataPtr = allocBytes(mod, u8);
    if (!idPtr || !dataPtr) {
      if (typeof mod._free === 'function') {
        if (idPtr) mod._free(idPtr);
        if (dataPtr) mod._free(dataPtr);
      }
      return false;
    }
    const pos = wmOpts && Array.isArray(wmOpts.pos) ? wmOpts.pos : null;
    const rot = wmOpts && Array.isArray(wmOpts.rot) ? wmOpts.rot : null;
    const px = pos && typeof pos[0] === 'number' ? pos[0] : 0.0;
    const py = pos && typeof pos[1] === 'number' ? pos[1] : 0.0;
    const pz = pos && typeof pos[2] === 'number' ? pos[2] : 0.0;
    const rx = rot && typeof rot[0] === 'number' ? rot[0] : 0.0;
    const ry = rot && typeof rot[1] === 'number' ? rot[1] : 0.0;
    const rz = rot && typeof rot[2] === 'number' ? rot[2] : 0.0;
    let sx = 1.0;
    let sy = 1.0;
    let sz = 1.0;
    if (wmOpts && typeof wmOpts.scale === 'number') {
      sx = sy = sz = wmOpts.scale;
    } else if (wmOpts && Array.isArray(wmOpts.scale)) {
      if (typeof wmOpts.scale[0] === 'number') sx = wmOpts.scale[0];
      if (typeof wmOpts.scale[1] === 'number') sy = wmOpts.scale[1];
      if (typeof wmOpts.scale[2] === 'number') sz = wmOpts.scale[2];
    }
    const castShadow = (!wmOpts || wmOpts.castShadow !== false) ? 1 : 0;
    const receiveShadow = (!wmOpts || wmOpts.receiveShadow !== false) ? 1 : 0;
    try {
      return !!mod._kn_sdk_register_world_mesh(idPtr, dataPtr, u8.byteLength, px, py, pz, rx, ry, rz, sx, sy, sz, castShadow, receiveShadow);
    } finally {
      if (typeof mod._free === 'function') {
        mod._free(idPtr);
        mod._free(dataPtr);
      }
    }
  };

  const wireModuleHooks = (mod) => {
    if (!mod) return;
    mod.canvas = canvas;
    if (opts.wasmUrl && !mod.locateFile) {
      mod.locateFile = (path) => (path.endsWith('.wasm') ? opts.wasmUrl : (opts.assetBase ? opts.assetBase + path : path));
    }
    if (activeTransport) mod.knSdkTransport = activeTransport;
    mod.knSdkFocus = focusMode;
    mod.knSdkSettings = Object.assign({}, settings);
    mod.knSdkOnPointerLock = (locked) => {
      for (const fn of plListeners) fn(!!locked);
    };
    mod.knSdkOnCustomEvent = (channel, payload) => {
      for (const fn of evListeners) fn(channel, payload);
    };
    mod.knSdkOnCustomEventFrame = (frameBytes) => {
      for (const fn of frameListeners) fn(frameBytes);
    };
    const flushPendingAssets = (targetMod) => {
      if (!targetMod) return;
      if (typeof targetMod._kn_sdk_client_set_input_focus === 'function') {
        targetMod._kn_sdk_client_set_input_focus(focusMode === 'canvas' ? 1 : 0);
      }
      if (Object.keys(initialSettings).length > 0) {
        applySettingsToWasm(targetMod, initialSettings);
      }
      if (typeof targetMod._kn_sdk_register_class_model === 'function') {
        for (const [k, entry] of models.entries()) pushClassModelToWasm(targetMod, k, entry.bytes, entry.opts);
      }
      if (typeof targetMod._kn_sdk_register_viewmodel === 'function') {
        for (const [k, entry] of viewmodels.entries()) pushViewmodelToWasm(targetMod, k, entry.bytes, entry.opts);
      }
      if (typeof targetMod._kn_sdk_register_world_weapon === 'function') {
        for (const [k, entry] of worldWeapons.entries()) pushWorldWeaponToWasm(targetMod, k, entry.bytes, entry.opts);
      }
      if (typeof targetMod._kn_sdk_set_player_accessory_offset === 'function' ||
          typeof targetMod._kn_sdk_set_player_accessory === 'function') {
        for (const entry of accessories.values()) {
          pushAccessoryToWasm(targetMod, entry.playerUid, entry.slotIdx, entry.bytes, entry.opts);
        }
      }
      if (typeof targetMod._kn_sdk_register_world_mesh === 'function') {
        for (const [id, entry] of worldMeshes.entries()) pushWorldMeshToWasm(targetMod, id, entry.bytes, entry.opts);
      }
      if (cachedFontBytes && typeof targetMod._kn_sdk_client_load_font_memory === 'function') {
        pushFontBytes(targetMod, cachedFontBytes);
      }
    };
    flushPendingAssets(mod);
    if (!mod._knSdkAssetsInitHooked) {
      mod._knSdkAssetsInitHooked = true;
      const prevInit = mod.onRuntimeInitialized;
      mod.onRuntimeInitialized = function () {
        if (typeof prevInit === 'function') prevInit.apply(this, arguments);
        flushPendingAssets(mod);
      };
    }
  };

  const onPlChange = () => {
    if (typeof document === 'undefined') return;
    const locked = (document.pointerLockElement || document.webkitPointerLockElement) === canvas;
    const mod = getMod();
    if (mod && typeof mod._kn_sdk_client_notify_pointer_lock === 'function') {
      mod._kn_sdk_client_notify_pointer_lock(locked ? 1 : 0);
    } else {
      for (const fn of plListeners) fn(locked);
    }
  };
  // Emscripten GLFW attaches a window-capture keydown listener that preventDefault()s Tab and Backspace globally.
  const isEditableTarget = (t) => {
    if (!t || typeof t !== 'object') return false;
    const tag = t.tagName ? String(t.tagName).toUpperCase() : '';
    return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || !!t.isContentEditable;
  };
  const onPreGlfwKeydown = (ev) => {
    if (!ev || (ev.key !== 'Backspace' && ev.key !== 'Tab')) return;
    if (focusMode !== 'ui' && !isEditableTarget(ev.target)) return;
    if (ev._knGlfwGuard) return;
    ev._knGlfwGuard = true;
    const origPrevent = typeof ev.preventDefault === 'function' ? ev.preventDefault.bind(ev) : null;
    if (!origPrevent) return;
    let restored = false;
    const restore = () => {
      if (restored) return;
      restored = true;
      ev.preventDefault = origPrevent;
    };
    ev.preventDefault = () => {};
    if (typeof document !== 'undefined') {
      document.addEventListener('keydown', restore, { capture: true, once: true });
    }
    if (typeof queueMicrotask === 'function') queueMicrotask(restore);
    else Promise.resolve().then(restore);
  };
  if (typeof window !== 'undefined') {
    window.addEventListener('keydown', onPreGlfwKeydown, true);
  }
  if (typeof document !== 'undefined') {
    document.addEventListener('pointerlockchange', onPlChange);
    document.addEventListener('webkitpointerlockchange', onPlChange);
  }

  const handle = {
    unmount() {
      if (typeof window !== 'undefined') {
        window.removeEventListener('keydown', onPreGlfwKeydown, true);
      }
      if (typeof document !== 'undefined') {
        document.removeEventListener('pointerlockchange', onPlChange);
        document.removeEventListener('webkitpointerlockchange', onPlChange);
      }
      const mod = getMod();
      if (mod) {
        mod.knSdkTransportGen = 0;
        if (typeof mod._kn_sdk_transport_disconnect === 'function') {
          mod._kn_sdk_transport_disconnect();
        }
        mod.knSdkTransport = null;
        mod._knSdkActiveTransport = null;
      }
      if (activeTransport && typeof activeTransport.close === 'function') {
        try { activeTransport.close(); } catch (e) {}
      }
      activeTransport = null;
      if (mod && typeof mod._kn_sdk_client_reset === 'function') {
        mod._kn_sdk_client_reset();
      }
      plListeners.clear();
      evListeners.clear();
      frameListeners.clear();
      models.clear();
      viewmodels.clear();
      worldWeapons.clear();
      accessories.clear();
      worldMeshes.clear();
      cachedFontBytes = null;
    },

    setInputFocus(mode) {
      focusMode = mode === 'ui' || mode === false || mode === 0 ? 'ui' : 'canvas';
      const focused = focusMode === 'canvas' ? 1 : 0;
      if (!focused && typeof document !== 'undefined' &&
          (document.pointerLockElement || document.webkitPointerLockElement) === canvas) {
        if (document.exitPointerLock) document.exitPointerLock();
      }
      const mod = getMod();
      if (mod) {
        mod.knSdkFocus = focusMode;
        if (typeof mod._kn_sdk_client_set_input_focus === 'function') {
          mod._kn_sdk_client_set_input_focus(focused);
        }
      }
    },

    setPointerLock(locked) {
      const want = !!locked;
      if (want && focusMode !== 'canvas') return;
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_client_set_pointer_lock === 'function') {
        mod._kn_sdk_client_set_pointer_lock(want ? 1 : 0);
        return;
      }
      if (typeof document === 'undefined') return;
      if (want) {
        if (canvas.requestPointerLock) {
          try {
            var p = canvas.requestPointerLock();
            if (p && typeof p.catch === 'function') p.catch(function(){});
          } catch (e) {}
        }
      } else if ((document.pointerLockElement || document.webkitPointerLockElement) === canvas) {
        if (document.exitPointerLock) document.exitPointerLock();
      }
    },

    onPointerLockChange(cb) {
      plListeners.add(cb);
      return () => plListeners.delete(cb);
    },

    setSettings(partial) {
      if (!partial || typeof partial !== 'object') return;
      Object.assign(settings, partial);
      if (partial.preset && !partial.graphicsPreset) settings.graphicsPreset = partial.preset;
      if (partial.graphicsPreset && !partial.preset) settings.preset = partial.graphicsPreset;
      const mod = getMod();
      if (mod) {
        mod.knSdkSettings = Object.assign({}, settings);
        applySettingsToWasm(mod, partial);
      }
    },

    getSettings() {
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_client_get_settings_json_alloc === 'function' &&
          typeof mod.UTF8ToString === 'function') {
        const ptr = mod._kn_sdk_client_get_settings_json_alloc();
        if (ptr) {
          try {
            const parsed = JSON.parse(mod.UTF8ToString(ptr));
            Object.assign(settings, parsed);
            return parsed;
          } finally {
            if (typeof mod._free === 'function') mod._free(ptr);
          }
        }
      }
      return Object.assign({}, settings);
    },

    connect(transport, target) {
      const prev = activeTransport;
      const mod = getMod();
      if (mod) {
        mod.knSdkTransportGen = 0;
        if (prev && prev === mod._knSdkActiveTransport) mod._knSdkActiveTransport = null;
      }
      if (prev && prev !== transport && typeof prev.close === 'function') {
        try { prev.close(); } catch (e) {}
      }
      activeTransport = transport || null;
      if (mod) {
        mod.knSdkTransport = activeTransport;
        mod.knSdkTarget = target || '';
        if (activeTransport && typeof mod._kn_sdk_transport_connect === 'function') {
          mod._kn_sdk_transport_connect();
        } else if (!activeTransport && typeof mod._kn_sdk_transport_disconnect === 'function') {
          mod._kn_sdk_transport_disconnect();
        }
      }
    },

    registerClassModel(key, bytes, modelOpts) {
      if (!bytes) models.delete(key);
      else models.set(key, { bytes, opts: modelOpts || {} });
      const mod = getMod();
      if (mod) {
        mod.knSdkClassModels = models;
        return pushClassModelToWasm(mod, key, bytes, modelOpts);
      }
      return true;
    },

    registerViewmodel(weaponKey, bytes, modelOpts) {
      if (!bytes) viewmodels.delete(weaponKey);
      else viewmodels.set(weaponKey, { bytes, opts: modelOpts || {} });
      const mod = getMod();
      if (mod) {
        mod.knSdkViewmodels = viewmodels;
        return pushViewmodelToWasm(mod, weaponKey, bytes, modelOpts);
      }
      return true;
    },

    registerWorldWeapon(weaponKey, bytes, modelOpts) {
      if (!bytes) worldWeapons.delete(weaponKey);
      else worldWeapons.set(weaponKey, { bytes, opts: modelOpts || {} });
      const mod = getMod();
      if (mod) {
        mod.knSdkWorldWeapons = worldWeapons;
        return pushWorldWeaponToWasm(mod, weaponKey, bytes, modelOpts);
      }
      return true;
    },

    setPlayerAccessory(playerUid, slot, bytes, modelOpts) {
      const slotIdx = resolveSlot(slot);
      if (slotIdx < 0) return false;
      const uid = playerUid | 0;
      const mapKey = uid + ':' + slotIdx;
      if (!bytes) accessories.delete(mapKey);
      else accessories.set(mapKey, { playerUid: uid, slotIdx, bytes, opts: modelOpts || {} });
      const mod = getMod();
      if (mod) {
        mod.knSdkAccessories = accessories;
        return pushAccessoryToWasm(mod, uid, slotIdx, bytes, modelOpts);
      }
      return true;
    },

    registerWorldMesh(id, bytes, wmOpts) {
      const u8 = toUint8Array(bytes);
      if (typeof id !== 'string' || !id || !u8 || u8.byteLength === 0) return false;
      worldMeshes.set(id, { bytes: u8, opts: wmOpts || {} });
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_register_world_mesh === 'function') {
        return pushWorldMeshToWasm(mod, id, u8, wmOpts);
      }
      return true;
    },

    setWorldMeshTransform(id, wmOpts) {
      if (typeof id !== 'string' || !id || !wmOpts || typeof wmOpts !== 'object') return false;
      const entry = worldMeshes.get(id);
      if (entry) {
        const next = Object.assign({}, entry.opts);
        if (Array.isArray(wmOpts.pos)) next.pos = wmOpts.pos.slice(0, 3);
        if (Array.isArray(wmOpts.rot)) next.rot = wmOpts.rot.slice(0, 3);
        if (typeof wmOpts.scale === 'number' || Array.isArray(wmOpts.scale)) {
          next.scale = Array.isArray(wmOpts.scale) ? wmOpts.scale.slice(0, 3) : wmOpts.scale;
        }
        entry.opts = next;
      }
      const mod = getMod();
      if (!mod || typeof mod._kn_sdk_set_world_mesh_transform !== 'function') return !!entry;
      const idPtr = allocUtf8(mod, id);
      if (!idPtr) return false;
      const cur = entry ? entry.opts : wmOpts;
      const pos = Array.isArray(cur.pos) ? cur.pos : null;
      const rot = Array.isArray(cur.rot) ? cur.rot : null;
      const px = pos && typeof pos[0] === 'number' ? pos[0] : 0.0;
      const py = pos && typeof pos[1] === 'number' ? pos[1] : 0.0;
      const pz = pos && typeof pos[2] === 'number' ? pos[2] : 0.0;
      const rx = rot && typeof rot[0] === 'number' ? rot[0] : 0.0;
      const ry = rot && typeof rot[1] === 'number' ? rot[1] : 0.0;
      const rz = rot && typeof rot[2] === 'number' ? rot[2] : 0.0;
      let sx = 1.0;
      let sy = 1.0;
      let sz = 1.0;
      if (typeof cur.scale === 'number') {
        sx = sy = sz = cur.scale;
      } else if (Array.isArray(cur.scale)) {
        if (typeof cur.scale[0] === 'number') sx = cur.scale[0];
        if (typeof cur.scale[1] === 'number') sy = cur.scale[1];
        if (typeof cur.scale[2] === 'number') sz = cur.scale[2];
      }
      try {
        return !!mod._kn_sdk_set_world_mesh_transform(idPtr, px, py, pz, rx, ry, rz, sx, sy, sz);
      } finally {
        if (typeof mod._free === 'function') mod._free(idPtr);
      }
    },

    removeWorldMesh(id) {
      if (typeof id !== 'string' || !id) return false;
      const existed = worldMeshes.delete(id);
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_remove_world_mesh === 'function') {
        const idPtr = allocUtf8(mod, id);
        if (!idPtr) return false;
        try {
          return !!mod._kn_sdk_remove_world_mesh(idPtr);
        } finally {
          if (typeof mod._free === 'function') mod._free(idPtr);
        }
      }
      return existed;
    },

    clearWorldMeshes() {
      worldMeshes.clear();
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_clear_world_meshes === 'function') {
        mod._kn_sdk_clear_world_meshes();
      }
    },

    setMaterialPbr(matName, params) {
      if (typeof matName !== 'string' || !matName || !params || typeof params !== 'object') return 0;
      const mod = getMod();
      if (!mod || typeof mod._kn_sdk_client_set_material_pbr !== 'function') return 0;
      const ptr = allocUtf8(mod, matName);
      if (!ptr) return 0;
      try {
        const num = (v) => (typeof v === 'number' && Number.isFinite(v) ? v : -1);
        return mod._kn_sdk_client_set_material_pbr(
          ptr,
          num(params.roughness),
          num(params.metalness),
          num(params.envIntensity),
          num(params.normalScale),
          num(params.aoStrength),
          num(params.emissiveScale)
        ) | 0;
      } finally {
        if (typeof mod._free === 'function') mod._free(ptr);
      }
    },

    recaptureEnvProbe(pos) {
      const mod = getMod();
      if (!mod || typeof mod._kn_sdk_client_recapture_env_probe !== 'function') return false;
      const x = Array.isArray(pos) && typeof pos[0] === 'number' ? pos[0] : 0;
      const y = Array.isArray(pos) && typeof pos[1] === 'number' ? pos[1] : 9.2;
      const z = Array.isArray(pos) && typeof pos[2] === 'number' ? pos[2] : 0;
      return !!mod._kn_sdk_client_recapture_env_probe(x, y, z);
    },

    onCustomEvent(cb) {
      evListeners.add(cb);
      return () => evListeners.delete(cb);
    },

    onCustomEventFrame(cb) {
      frameListeners.add(cb);
      return () => frameListeners.delete(cb);
    },

    sendCustomEvent(channel, payload) {
      const u8 = toUint8Array(payload) || new Uint8Array(0);
      const ch = String(channel);
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_client_send_custom_event === 'function') {
        const chPtr = allocUtf8(mod, ch);
        const payPtr = allocBytes(mod, u8);
        try {
          return !!mod._kn_sdk_client_send_custom_event(chPtr, payPtr, u8.byteLength);
        } finally {
          if (typeof mod._free === 'function') {
            if (chPtr) mod._free(chPtr);
            if (payPtr) mod._free(payPtr);
          }
        }
      }
      return false;
    },

    receiveCustomEventFrame(frameBytes) {
      const u8 = toUint8Array(frameBytes);
      if (!u8 || u8.byteLength === 0) return false;
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_client_receive_knw_frame === 'function') {
        const ptr = allocBytes(mod, u8);
        try {
          return !!mod._kn_sdk_client_receive_knw_frame(ptr, u8.byteLength);
        } finally {
          if (ptr && typeof mod._free === 'function') mod._free(ptr);
        }
      }
      return false;
    },

    spawn(spawnOpts) {
      const classIndex = spawnOpts && typeof spawnOpts.classIndex === 'number' ? (spawnOpts.classIndex | 0) : -1;
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_client_spawn === 'function') {
        return !!mod._kn_sdk_client_spawn(classIndex);
      }
      return false;
    },

    setSpectate(enabled) {
      const mod = getMod();
      if (mod && typeof mod._kn_sdk_client_set_spectate === 'function') {
        return !!mod._kn_sdk_client_set_spectate(enabled ? 1 : 0);
      }
      return false;
    },

    setEditorTheme(theme) {
      return applyEditorTheme(getMod(), theme);
    },

    async loadFont(bytesOrUrl) {
      if (typeof bytesOrUrl === 'string') {
        if (typeof fetch !== 'function') return false;
        const r = await fetch(bytesOrUrl);
        if (!r.ok) return false;
        const buf = await r.arrayBuffer();
        const u8 = new Uint8Array(buf);
        if (u8.byteLength === 0) return false;
        cachedFontBytes = u8;
        return pushFontBytes(getMod(), u8);
      }
      const u8 = toUint8Array(bytesOrUrl);
      if (!u8 || u8.byteLength === 0) return false;
      cachedFontBytes = u8;
      return pushFontBytes(getMod(), u8);
    }
  };

  if (typeof window !== 'undefined') {
    if (typeof window.knId !== 'function') window.knId = () => 0;
    if (typeof window.knEl !== 'function') window.knEl = () => null;
    if (!opts.module) window.Module = window.Module || {};
  }
  const mod = getMod();
  if (mod) {
    if (opts.disableEngineAudio === true) mod.knSdkDisableAudio = true;
    if (typeof opts.serverUrl === 'string' && opts.serverUrl.length > 0) mod.knSdkServerUrl = opts.serverUrl;
    if (typeof opts.assetBase === 'string') {
      mod.knSdkAssetBase = opts.assetBase;
      if (opts.assetBase.length > 0) mod.krunkNativeAssetBase = opts.assetBase;
    }
    if (opts.assetManifest !== undefined && opts.assetManifest !== null) {
      const normalizedManifest = normalizeAssetManifest(opts.assetManifest);
      if (normalizedManifest) mod.knSdkAssetManifest = normalizedManifest;
    }
    if (opts.showBanner === true) mod.knSdkBanner = true;
    if (typeof opts.brandName === 'string') mod.knSdkBrandName = opts.brandName;
    if (typeof opts.scriptBrandName === 'string' && opts.scriptBrandName.length > 0) {
      mod.knSdkScriptBrandName = opts.scriptBrandName;
      if (typeof mod._kn_sdk_client_set_script_brand === 'function') {
        const ptr = allocUtf8(mod, opts.scriptBrandName);
        if (ptr) {
          try { mod._kn_sdk_client_set_script_brand(ptr); } finally { if (typeof mod._free === 'function') mod._free(ptr); }
        }
      }
    }
    if (opts.editorTheme) applyEditorTheme(mod, opts.editorTheme);
    if (opts.fontUrl && typeof fetch === 'function') {
      handle.loadFont(opts.fontUrl).catch(() => {});
    }
    wireModuleHooks(mod);
  }

  let jsUrl = opts.jsUrl;
  if (!jsUrl && !opts.module && typeof document !== 'undefined') {
    try {
      jsUrl = new URL('./dist/client.js', import.meta.url).href;
      if (mod && !opts.wasmUrl && typeof mod.locateFile !== 'function') {
        const defaultWasmUrl = new URL('./dist/client.wasm', import.meta.url).href;
        mod.locateFile = (path) => (path.endsWith('.wasm') ? defaultWasmUrl : path);
      }
    } catch {
      jsUrl = '';
    }
  }

  if (jsUrl && !opts.module && typeof document !== 'undefined') {
    return loadScript(jsUrl).then(() => {
      wireModuleHooks(getMod());
      return handle;
    });
  }
  return Promise.resolve(handle);
}

export { mount, ACCESSORY_SLOTS };
export default { mount, ACCESSORY_SLOTS };
