import { createRequire } from 'node:module';
import { execFileSync } from 'node:child_process';
import { existsSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = dirname(fileURLToPath(import.meta.url));
const require = createRequire(import.meta.url);

let cachedAddon = null;

function tryAutoBuild() {
  const nativeDir = resolve(__dirname, 'native');
  const nativeBuildDir = resolve(nativeDir, 'build');
  const knRoot = resolve(__dirname, '../../..');
  const picBuildDir = resolve(knRoot, 'build-sdk-pic');
  const picLib = resolve(picBuildDir, 'libkn_sdk_server.a');

  if (!existsSync(resolve(nativeDir, 'CMakeLists.txt'))) return null;

  try {
    if (!existsSync(picLib) && existsSync(resolve(knRoot, 'CMakeLists.txt'))) {
      execFileSync('cmake', [
        '-S', knRoot,
        '-B', picBuildDir,
        '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_POSITION_INDEPENDENT_CODE=ON',
      ], { stdio: 'pipe' });
      execFileSync('cmake', [
        '--build', picBuildDir,
        '--target', 'kn_sdk_server',
        '-j',
      ], { stdio: 'pipe' });
    }
    if (!existsSync(picLib)) return null;

    execFileSync('cmake', [
      '-S', nativeDir,
      '-B', nativeBuildDir,
      '-DCMAKE_BUILD_TYPE=Release',
      `-DKN_BUILD_DIR=${picBuildDir}`,
    ], { stdio: 'pipe' });
    execFileSync('cmake', ['--build', nativeBuildDir, '-j'], { stdio: 'pipe' });

    const built = resolve(nativeBuildDir, 'kn_sdk_addon.node');
    return existsSync(built) ? built : null;
  } catch {
    return null;
  }
}

export function resolveAddonPath() {
  const candidates = [];
  if (process.env.KRUNKNATIVE_ADDON_PATH) {
    candidates.push(process.env.KRUNKNATIVE_ADDON_PATH);
  }
  const prebuildTag = `${process.platform}-${process.arch}`;
  candidates.push(
    resolve(__dirname, `prebuilds/${prebuildTag}/kn_sdk_addon.node`),
    resolve(__dirname, 'native/kn_sdk_addon.node'),
    resolve(__dirname, 'native/build/kn_sdk_addon.node'),
    resolve(__dirname, 'kn_sdk_addon.node'),
  );

  for (const p of candidates) {
    if (existsSync(p)) return p;
  }

  const built = tryAutoBuild();
  if (built) return built;

  throw new Error(
    `Could not locate or build kn_sdk_addon.node. Checked: ${candidates.join(', ')}. ` +
    'Ensure cmake is installed or set KRUNKNATIVE_ADDON_PATH.'
  );
}

function loadAddon() {
  if (cachedAddon) return cachedAddon;
  cachedAddon = require(resolveAddonPath());
  return cachedAddon;
}

export function createServer(config) {
  const addon = loadAddon();
  const handle = addon.createServer(config);
  const listeners = [];
  let destroyed = false;

  function dispatchIfListening() {
    if (destroyed || listeners.length === 0) return;
    const events = addon.drainEvents(handle);
    for (const ev of events) {
      for (const cb of listeners) cb(ev);
    }
  }

  const api = {
    step(dtSeconds) {
      addon.step(handle, dtSeconds);
      dispatchIfListening();
    },
    connectClient(remoteIp = '127.0.0.1') {
      const fd = addon.connectClient(handle, remoteIp);
      dispatchIfListening();
      return fd;
    },
    disconnectClient(fd) {
      addon.disconnectClient(handle, fd);
    },
    pushRx(fd, data) {
      return addon.pushRx(handle, fd, data);
    },
    popTx(fd, maxBytes) {
      return maxBytes === undefined ? addon.popTx(handle, fd) : addon.popTx(handle, fd, maxBytes);
    },
    drainEvents() {
      return addon.drainEvents(handle);
    },
    onEvent(cb) {
      if (typeof cb === 'function') listeners.push(cb);
    },
    setDamageFilter(cb) {
      addon.setDamageFilter(handle, cb ?? null);
    },
    teleportPlayer(uid, x, y, z, yaw, pitch) {
      return addon.teleportPlayer(handle, uid, x, y, z, yaw, pitch);
    },
    setPlayerFlags(uid, flags) {
      return addon.setPlayerFlags(handle, uid, flags);
    },
    registerWeapon(def) {
      return addon.registerWeapon(handle, def);
    },
    ksEval(source) {
      addon.ksEval(handle, source);
      dispatchIfListening();
    },
    ksLoadBytecode(buf, hmacKey) {
      const key = typeof hmacKey === 'string' ? Buffer.from(hmacKey, 'utf8') : hmacKey;
      if (key === undefined || key === null) addon.ksLoadBytecode(handle, buf);
      else addon.ksLoadBytecode(handle, buf, key);
      dispatchIfListening();
    },
    ksCall(fnName, payloadJson) {
      const ok = payloadJson === undefined ? addon.ksCall(handle, fnName) : addon.ksCall(handle, fnName, payloadJson);
      dispatchIfListening();
      return ok;
    },
    emitHostEvent(uid, channel, payload) {
      addon.emitHostEvent(handle, uid, channel, payload);
      dispatchIfListening();
    },
    snapshot() {
      return JSON.parse(addon.snapshotJson(handle));
    },
    playerCount() {
      return addon.playerCount(handle);
    },
    clientCount() {
      return addon.clientCount(handle);
    },
    destroy() {
      if (destroyed) return;
      destroyed = true;
      listeners.length = 0;
      addon.destroy(handle);
    },
  };

  // Compatibility aliases matching original server.d.ts method names
  api.clientConnect = api.connectClient;
  api.clientDisconnect = api.disconnectClient;
  api.clientPushRx = api.pushRx;
  api.clientPopTx = api.popTx;
  api.getSnapshot = api.snapshot;

  return api;
}
