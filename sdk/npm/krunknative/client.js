'use strict';

// Browser embed runtime wrapper for KrunkNative WASM (KN_SDK_EMBED=1).
// Coordinates host-owned <canvas>, pointer lock, input focus handoff, settings,
// custom transport injection, and custom model/event registration.

function mount(canvas, opts) {
  if (!canvas) return Promise.reject(new Error('krunknative/client: canvas is required'));
  const settings = Object.assign({
    fov: 90,
    weaponFov: 70,
    sensitivityX: 1,
    sensitivityY: 1,
    aimSensitivity: 1,
    invertY: false,
    renderScale: 1,
    graphicsPreset: 'high',
    shadows: true,
    antialias: true,
    masterVolume: 0.7,
    sfxVolume: 1,
    showViewmodel: true,
    leftHanded: false
  }, (opts && opts.settings) || {});

  let focusMode = 'canvas';
  let activeTransport = (opts && opts.transport) || null;
  const plListeners = new Set();
  const evListeners = new Set();
  const models = new Map();
  const viewmodels = new Map();

  const onPlChange = () => {
    const locked = (document.pointerLockElement || document.webkitPointerLockElement) === canvas;
    for (const fn of plListeners) fn(locked);
  };
  document.addEventListener('pointerlockchange', onPlChange);
  document.addEventListener('webkitpointerlockchange', onPlChange);

  const handle = {
    unmount() {
      document.removeEventListener('pointerlockchange', onPlChange);
      document.removeEventListener('webkitpointerlockchange', onPlChange);
      if (activeTransport && typeof activeTransport.close === 'function') activeTransport.close();
      plListeners.clear();
      evListeners.clear();
    },
    setInputFocus(mode) {
      focusMode = mode === 'ui' ? 'ui' : 'canvas';
      if (focusMode === 'ui' && (document.pointerLockElement || document.webkitPointerLockElement) === canvas) {
        if (document.exitPointerLock) document.exitPointerLock();
      }
      if (typeof window !== 'undefined' && window.Module) {
        window.Module.knSdkFocus = focusMode;
      }
    },
    setPointerLock(locked) {
      if (locked) {
        if (canvas.requestPointerLock) canvas.requestPointerLock();
      } else if ((document.pointerLockElement || document.webkitPointerLockElement) === canvas) {
        if (document.exitPointerLock) document.exitPointerLock();
      }
    },
    onPointerLockChange(cb) {
      plListeners.add(cb);
      return () => plListeners.delete(cb);
    },
    setSettings(partial) {
      Object.assign(settings, partial || {});
      if (typeof window !== 'undefined' && window.Module) {
        window.Module.knSdkSettings = Object.assign({}, settings);
      }
    },
    getSettings() {
      return Object.assign({}, settings);
    },
    connect(transport, target) {
      if (activeTransport && typeof activeTransport.close === 'function') activeTransport.close();
      activeTransport = transport;
      if (typeof window !== 'undefined' && window.Module) {
        window.Module.knSdkTransport = transport;
        window.Module.knSdkTarget = target || '';
      }
    },
    registerClassModel(key, bytes, modelOpts) {
      models.set(key, { bytes, opts: modelOpts || {} });
      if (typeof window !== 'undefined' && window.Module) {
        window.Module.knSdkClassModels = models;
      }
    },
    registerViewmodel(weaponKey, bytes, modelOpts) {
      viewmodels.set(weaponKey, { bytes, opts: modelOpts || {} });
      if (typeof window !== 'undefined' && window.Module) {
        window.Module.knSdkViewmodels = viewmodels;
      }
    },
    onCustomEvent(cb) {
      evListeners.add(cb);
      return () => evListeners.delete(cb);
    },
    sendCustomEvent(opcode, payload) {
      for (const fn of evListeners) fn(opcode, payload);
    }
  };

  return Promise.resolve(handle);
}

module.exports = { mount };
