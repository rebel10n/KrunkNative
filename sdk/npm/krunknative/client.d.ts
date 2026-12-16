export type GraphicsPreset = 'low' | 'medium' | 'high' | 'ultra';

export interface KnClientSettings {
  fov?: number;
  weaponFov?: number;
  sensitivityX?: number;
  sensitivityY?: number;
  aimSensitivity?: number;
  invertY?: boolean;
  renderScale?: number;
  graphicsPreset?: GraphicsPreset;
  shadows?: boolean;
  antialias?: boolean;
  masterVolume?: number;
  sfxVolume?: number;
  keybinds?: Record<string, string>;
  crosshair?: Record<string, unknown>;
  showViewmodel?: boolean;
  leftHanded?: boolean;
}

export interface KnClientTransport {
  open(target: string, callbacks: { onOpen: () => void; onDatagram: (data: Uint8Array) => void; onClose: () => void; onFail: (reason: string) => void }): void;
  send(data: Uint8Array): void;
  close(): void;
}

export interface KnModelRegistrationOpts {
  format?: 'glb' | 'gltf' | 'obj';
  textureUrl?: string;
  scale?: number;
  attachPoint?: 'head' | 'back' | 'face' | 'hands' | 'aura';
}

export interface KnMountOptions {
  wasmUrl: string;
  jsUrl: string;
  assetBase?: string;
  settings?: KnClientSettings;
  transport?: KnClientTransport;
}

export interface KnClientHandle {
  unmount(): void;
  setInputFocus(mode: 'canvas' | 'ui'): void;
  setPointerLock(locked: boolean): void;
  onPointerLockChange(cb: (locked: boolean) => void): () => void;
  setSettings(partial: Partial<KnClientSettings>): void;
  getSettings(): KnClientSettings;
  connect(transport: KnClientTransport, target?: string): void;
  registerClassModel(key: string, bytes: Uint8Array, opts?: KnModelRegistrationOpts): void;
  registerViewmodel(weaponKey: string, bytes: Uint8Array, opts?: KnModelRegistrationOpts): void;
  onCustomEvent(cb: (opcode: number, payload: Uint8Array) => void): () => void;
  sendCustomEvent(opcode: number, payload: Uint8Array): void;
}

export declare function mount(canvas: HTMLCanvasElement, opts: KnMountOptions): Promise<KnClientHandle>;
