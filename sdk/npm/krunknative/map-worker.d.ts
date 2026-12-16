import type {
  KnSdkEvent,
  KnSdkPlayerFlags,
  KnSdkServerConfig,
  KnSdkSnapshot,
  KnSdkWeaponDef,
} from './server.js';

export interface MapWorkerOptions {
  config: KnSdkServerConfig;
  ksSource?: string;
  ksBytecode?: Uint8Array;
  hmacKey?: Uint8Array | null;
}

export interface HotSwapMapOptions {
  modeId?: number;
  maxPlayers?: number;
  tickRate?: number;
  enableBots?: boolean;
  ksSource?: string;
  ksBytecode?: Uint8Array;
  hmacKey?: Uint8Array | null;
}

export interface MapWorkerHandle {
  step(dtSeconds: number): Promise<void>;
  connectClient(remoteIp?: string): Promise<number>;
  disconnectClient(fd: number): Promise<void>;
  pushRx(fd: number, data: Uint8Array): Promise<boolean>;
  popTx(fd: number, maxBytes?: number): Promise<Uint8Array | null>;
  drainEvents(): Promise<KnSdkEvent[]>;
  teleportPlayer(uid: number, x: number, y: number, z: number, yaw: number, pitch: number): Promise<boolean>;
  setPlayerFlags(uid: number, flags: KnSdkPlayerFlags | number): Promise<boolean>;
  registerWeapon(def: KnSdkWeaponDef): Promise<boolean>;
  ksEval(source: string): Promise<void>;
  ksLoadBytecode(buf: Uint8Array, hmacKey?: Uint8Array | null): Promise<void>;
  ksCall(fnName: string, payloadJson?: string): Promise<boolean>;
  emitHostEvent(uid: number, channel: string, payload?: string | Uint8Array): Promise<void>;
  snapshot(): Promise<KnSdkSnapshot>;
  playerCount(): Promise<number>;
  clientCount(): Promise<number>;
  hotSwapMap(mapJson: string, opts?: HotSwapMapOptions): Promise<boolean>;
  hotSwapScript(scriptOrBytecode: string | Uint8Array, hmacKey?: Uint8Array | null): Promise<boolean>;
  terminate(): Promise<void>;
}

export interface MapWorkerManager {
  spawn(id: string, options: MapWorkerOptions): MapWorkerHandle;
  get(id: string): MapWorkerHandle | null;
  list(): string[];
  stop(id: string): Promise<boolean>;
  stopAll(): Promise<void>;
}

export declare function spawnMapWorker(options: MapWorkerOptions): MapWorkerHandle;
export declare function createMapWorkerManager(): MapWorkerManager;
