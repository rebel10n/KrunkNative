export type KsSide = 'client' | 'server' | 'shared';

export interface KsCompileBytecodeOptions {
  side?: KsSide;
  hmacKey?: Uint8Array | Buffer | string;
  scrambleSeed?: number;
}

export interface KsVerifyResult {
  ok: boolean;
  error?: string;
}

export function compileBytecode(source: string, opts?: KsCompileBytecodeOptions): Buffer;
export function verifyBytecode(
  bytecode: Uint8Array | Buffer | ArrayBuffer,
  hmacKey?: Uint8Array | Buffer | string,
): KsVerifyResult;
export function loadBytecode(
  server: { ksLoadBytecode(buf: Uint8Array, hmacKey?: Uint8Array): void },
  bytecode: Uint8Array | Buffer,
  hmacKey?: Uint8Array | Buffer | string,
): void;
