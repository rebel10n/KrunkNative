import { createRequire } from 'node:module';
import { resolveAddonPath } from './server.js';

const require = createRequire(import.meta.url);
let cachedAddon = null;

function getAddon() {
  if (!cachedAddon) cachedAddon = require(resolveAddonPath());
  return cachedAddon;
}

/**
 * Compile KrunkScript source into a KNBC v1 binary bytecode container.
 * @param {string} source
 * @param {{ side?: 'client' | 'server' | 'shared', hmacKey?: Uint8Array | Buffer | string, scrambleSeed?: number }} [opts]
 * @returns {Buffer}
 */
export function compileBytecode(source, opts = {}) {
  const addon = getAddon();
  const normalized = { ...opts };
  if (typeof normalized.hmacKey === 'string') {
    normalized.hmacKey = Buffer.from(normalized.hmacKey, 'utf8');
  }
  return addon.ksCompileBytecode(source, normalized);
}

/**
 * Verify a KNBC v1 binary bytecode container (HMAC-SHA256 + 2-pass structural validation).
 * @param {Uint8Array | Buffer | ArrayBuffer} bytecode
 * @param {Uint8Array | Buffer | string} [hmacKey]
 * @returns {{ ok: boolean, error?: string }}
 */
export function verifyBytecode(bytecode, hmacKey) {
  const addon = getAddon();
  const key = typeof hmacKey === 'string' ? Buffer.from(hmacKey, 'utf8') : hmacKey;
  return addon.ksVerifyBytecode(bytecode, key);
}

/**
 * Verify and load KNBC v1 bytecode into a live KrunkNativeServer instance.
 * @param {{ ksLoadBytecode: (buf: Uint8Array, hmacKey?: Uint8Array) => void }} server
 * @param {Uint8Array | Buffer} bytecode
 * @param {Uint8Array | Buffer | string} [hmacKey]
 */
export function loadBytecode(server, bytecode, hmacKey) {
  const key = typeof hmacKey === 'string' ? Buffer.from(hmacKey, 'utf8') : hmacKey;
  server.ksLoadBytecode(bytecode, key);
}
