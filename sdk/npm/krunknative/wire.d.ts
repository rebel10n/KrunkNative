export interface KnWireFrame<T = unknown> {
  opcode: number;
  flags: number;
  hasId: boolean;
  reqId: number;
  payload: Uint8Array;
  value: T;
}

export interface KnWirePostOptions {
  reqId?: number;
  raw?: boolean;
  targetOrigin?: string;
}

export interface KnWirePeer {
  send(opcode: number, payload: unknown, opts?: KnWirePostOptions): boolean;
  call<T = unknown>(opcode: number, payload: unknown, opts?: KnWirePostOptions): Promise<KnWireFrame<T>>;
  close(): void;
}

export declare const OP: Record<string, number>;
export declare function encodeFrame(opcode: number, payload: unknown, opts?: KnWirePostOptions): Uint8Array;
export declare function decodeFrame<T = unknown>(data: ArrayBuffer | Uint8Array, opts?: { raw?: boolean }): KnWireFrame<T> | null;
export declare function isFrame(data: unknown): boolean;
export declare function post(target: unknown, opcode: number, payload: unknown, opts?: KnWirePostOptions): boolean;
export declare function createPeer(port: unknown, handlers?: Record<number, (val: unknown, frame: KnWireFrame) => unknown>): KnWirePeer;
