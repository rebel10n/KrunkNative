import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';
import { fileURLToPath } from 'node:url';
import { createServer } from './server.js';

const __filename = fileURLToPath(import.meta.url);

// ------------------------------------------------------------------ worker thread entrypoint

if (!isMainThread && workerData && workerData.__knMapWorker === true) {
  let server = null;
  let lastConfig = { ...workerData.config };
  let lastScript = {
    ksSource: workerData.ksSource ?? null,
    ksBytecode: workerData.ksBytecode ?? null,
    hmacKey: workerData.hmacKey ?? null,
  };
  const registeredWeapons = [];

  function bootServer(cfg, ksSource, ksBytecode, hmacKey) {
    if (server) {
      server.destroy();
      server = null;
    }
    const nextServer = createServer(cfg);
    try {
      for (const def of registeredWeapons) {
        nextServer.registerWeapon(def);
      }
      if (ksBytecode) {
        nextServer.ksLoadBytecode(ksBytecode, hmacKey ?? null);
      } else if (ksSource) {
        nextServer.ksEval(ksSource);
      }
    } catch (err) {
      nextServer.destroy();
      throw err;
    }
    server = nextServer;
  }

  bootServer(lastConfig, lastScript.ksSource, lastScript.ksBytecode, lastScript.hmacKey);

  parentPort.on('message', (msg) => {
    const { id, op, args } = msg;
    try {
      if (!server && op !== 'destroy' && op !== 'hotSwapMap') {
        throw new Error('Server has been destroyed');
      }
      let result;
      switch (op) {
        case 'step':
          server.step(args[0]);
          break;
        case 'connectClient':
          result = server.connectClient(args[0]);
          break;
        case 'disconnectClient':
          server.disconnectClient(args[0]);
          break;
        case 'pushRx':
          result = server.pushRx(args[0], args[1]);
          break;
        case 'popTx':
          result = server.popTx(args[0], args[1]);
          break;
        case 'drainEvents':
          result = server.drainEvents();
          break;
        case 'teleportPlayer':
          result = server.teleportPlayer(args[0], args[1], args[2], args[3], args[4], args[5]);
          break;
        case 'setPlayerFlags':
          result = server.setPlayerFlags(args[0], args[1]);
          break;
        case 'registerWeapon':
          result = server.registerWeapon(args[0]);
          if (result && args[0] && typeof args[0].id === 'number') {
            const idx = registeredWeapons.findIndex((w) => w.id === args[0].id);
            if (idx >= 0) registeredWeapons[idx] = args[0];
            else registeredWeapons.push(args[0]);
          }
          break;
        case 'ksEval':
          server.ksEval(args[0]);
          lastScript = { ksSource: args[0], ksBytecode: null, hmacKey: null };
          break;
        case 'ksLoadBytecode':
          server.ksLoadBytecode(args[0], args[1]);
          lastScript = { ksSource: null, ksBytecode: args[0], hmacKey: args[1] ?? null };
          break;
        case 'ksCall':
          result = server.ksCall(args[0], args[1]);
          break;
        case 'emitHostEvent':
          server.emitHostEvent(args[0], args[1], args[2]);
          break;
        case 'snapshot':
          result = server.snapshot();
          break;
        case 'playerCount':
          result = server.playerCount();
          break;
        case 'clientCount':
          result = server.clientCount();
          break;
        case 'hotSwapMap': {
          const [mapJson, opts = {}] = args;
          if (typeof mapJson !== 'string' || !mapJson.length) {
            throw new Error('hotSwapMap requires a non-empty mapJson string');
          }
          JSON.parse(mapJson);
          const prevConfig = lastConfig;
          const prevScript = lastScript;
          const nextConfig = {
            ...lastConfig,
            ...(opts.modeId !== undefined ? { modeId: opts.modeId } : {}),
            ...(opts.maxPlayers !== undefined ? { maxPlayers: opts.maxPlayers } : {}),
            ...(opts.tickRate !== undefined ? { tickRate: opts.tickRate } : {}),
            ...(opts.enableBots !== undefined ? { enableBots: opts.enableBots } : {}),
            mapJson,
          };
          const nextScript = {
            ksSource: opts.ksSource ?? null,
            ksBytecode: opts.ksBytecode ?? null,
            hmacKey: opts.hmacKey ?? null,
          };
          try {
            bootServer(nextConfig, nextScript.ksSource, nextScript.ksBytecode, nextScript.hmacKey);
            lastConfig = nextConfig;
            lastScript = nextScript;
          } catch (swapErr) {
            // Restore the previous server instance if the new map or script failed to load.
            try {
              bootServer(prevConfig, prevScript.ksSource, prevScript.ksBytecode, prevScript.hmacKey);
            } catch {
              // Previous server could not be restored; leave server null.
            }
            throw swapErr;
          }
          result = true;
          break;
        }
        case 'hotSwapScript': {
          const [scriptOrBytecode, hmacKey] = args;
          if (typeof scriptOrBytecode === 'string') {
            server.ksEval(scriptOrBytecode);
            lastScript = { ksSource: scriptOrBytecode, ksBytecode: null, hmacKey: null };
          } else {
            server.ksLoadBytecode(scriptOrBytecode, hmacKey ?? null);
            lastScript = { ksSource: null, ksBytecode: scriptOrBytecode, hmacKey: hmacKey ?? null };
          }
          result = true;
          break;
        }
        case 'destroy':
          if (server) {
            server.destroy();
            server = null;
          }
          result = true;
          break;
        default:
          throw new Error(`Unknown map-worker op: ${op}`);
      }
      parentPort.postMessage({ id, ok: true, result });
    } catch (err) {
      parentPort.postMessage({ id, ok: false, error: err && err.message ? err.message : String(err) });
    }
  });
}

// ------------------------------------------------------------------ host-side worker handle

export function spawnMapWorker(options) {
  const { config, ksSource, ksBytecode, hmacKey } = options;
  const worker = new Worker(__filename, {
    workerData: {
      __knMapWorker: true,
      config,
      ksSource: ksSource ?? null,
      ksBytecode: ksBytecode ?? null,
      hmacKey: hmacKey ?? null,
    },
  });

  let nextId = 1;
  const pending = new Map();
  let terminated = false;
  let exitError = null;

  worker.on('message', (msg) => {
    const entry = pending.get(msg.id);
    if (!entry) return;
    pending.delete(msg.id);
    if (msg.ok) entry.resolve(msg.result);
    else entry.reject(new Error(msg.error || 'map-worker error'));
  });

  worker.on('error', (err) => {
    exitError = err;
    terminated = true;
    for (const entry of pending.values()) entry.reject(err);
    pending.clear();
  });

  worker.on('exit', (code) => {
    const wasTerminated = terminated;
    terminated = true;
    if (!wasTerminated) {
      const err = exitError || new Error(`map-worker exited unexpectedly with code ${code}`);
      exitError = err;
      for (const entry of pending.values()) entry.reject(err);
      pending.clear();
    }
  });

  function rpc(op, ...args) {
    if (terminated) return Promise.reject(exitError || new Error('map-worker has been terminated'));
    return new Promise((resolve, reject) => {
      const id = nextId++;
      pending.set(id, { resolve, reject });
      worker.postMessage({ id, op, args });
    });
  }

  return {
    step: (dtSeconds) => rpc('step', dtSeconds),
    connectClient: (remoteIp = '127.0.0.1') => rpc('connectClient', remoteIp),
    disconnectClient: (fd) => rpc('disconnectClient', fd),
    pushRx: (fd, data) => rpc('pushRx', fd, data),
    popTx: (fd, maxBytes) => rpc('popTx', fd, maxBytes),
    drainEvents: () => rpc('drainEvents'),
    teleportPlayer: (uid, x, y, z, yaw, pitch) => rpc('teleportPlayer', uid, x, y, z, yaw, pitch),
    setPlayerFlags: (uid, flags) => rpc('setPlayerFlags', uid, flags),
    registerWeapon: (def) => rpc('registerWeapon', def),
    ksEval: (source) => rpc('ksEval', source),
    ksLoadBytecode: (buf, key) => rpc('ksLoadBytecode', buf, key ?? null),
    ksCall: (fnName, payloadJson) => rpc('ksCall', fnName, payloadJson),
    emitHostEvent: (uid, channel, payload) => rpc('emitHostEvent', uid, channel, payload),
    snapshot: () => rpc('snapshot'),
    playerCount: () => rpc('playerCount'),
    clientCount: () => rpc('clientCount'),
    hotSwapMap: (mapJson, opts) => rpc('hotSwapMap', mapJson, opts),
    hotSwapScript: (scriptOrBytecode, key) => rpc('hotSwapScript', scriptOrBytecode, key ?? null),
    async terminate() {
      if (terminated) return;
      try {
        await rpc('destroy');
      } catch {
        // Ignore if worker already exited
      }
      terminated = true;
      await worker.terminate();
    },
  };
}

export function createMapWorkerManager() {
  const workers = new Map();

  return {
    spawn(id, options) {
      if (workers.has(id)) {
        throw new Error(`Map worker "${id}" already exists`);
      }
      const handle = spawnMapWorker(options);
      workers.set(id, handle);
      return handle;
    },
    get(id) {
      return workers.get(id) ?? null;
    },
    list() {
      return Array.from(workers.keys());
    },
    async stop(id) {
      const handle = workers.get(id);
      if (!handle) return false;
      workers.delete(id);
      await handle.terminate();
      return true;
    },
    async stopAll() {
      const all = Array.from(workers.values());
      workers.clear();
      await Promise.all(all.map((w) => w.terminate()));
    },
  };
}
