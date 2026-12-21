export type GraphicsPreset = 'low' | 'medium' | 'high' | 'ultra' | 'cinematic';
export type AccessorySlot = 'head' | 'back' | 'face' | 'hands' | 'aura' | 0 | 1 | 2 | 3 | 4;

export interface KnClientSettings {
  fov?: number;
  weaponFov?: number;
  sensitivityX?: number;
  sensitivityY?: number;
  aimSensitivity?: number;
  invertY?: boolean;
  renderScale?: number;
  preset?: GraphicsPreset;
  graphicsPreset?: GraphicsPreset;
  shadows?: boolean;
  antialias?: boolean;
  lighting?: 0 | 1 | 2;
  pbr?: boolean;
  bloom?: boolean;
  taa?: boolean;
  physicalSky?: boolean;
  volumetricShafts?: boolean;
  localLightShadows?: boolean;
  sharpen?: 0 | 1 | 2 | 3;
  rtMode?: 0 | 1 | 2 | 3;
  rtPreset?: 0 | 1;
  rtScale?: number;
  rtSamples?: number;
  rtDenoise?: boolean;
  masterVolume?: number;
  sfxVolume?: number;
  keybinds?: Record<string, string>;
  crosshair?: Record<string, unknown>;
  showViewmodel?: boolean;
  leftHanded?: boolean;
  hideDefaultHud?: boolean;
  hideCrosshair?: boolean;
  hideDefaultWeapon?: boolean;
  bhopMode?: 0 | 1 | 2 | 3 | 4 | 5;
  thirdPerson?: boolean;
  thirdPersonDist?: number;
  thirdPersonShoulder?: boolean;
  wallLean?: boolean;
  weaponBob?: number;
  weaponLean?: number;
  screenShake?: number | boolean;
  useDamageOverlay?: boolean;
  disableGamepad?: boolean;
  disableCons?: boolean;
  envMapIntensity?: number;
  bloomStrength?: number;
  exposure?: number;
  normalScale?: number;
  aoStrength?: number;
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
  yOffset?: number;
  rotY?: number;
  offX?: number;
  offY?: number;
  offZ?: number;
  attachPoint?: 'head' | 'back' | 'face' | 'hands' | 'aura';
}

export interface KnWorldMeshOpts {
  pos?: [number, number, number];
  rot?: [number, number, number];
  scale?: number | [number, number, number];
  castShadow?: boolean;
  receiveShadow?: boolean;
}

export interface KnEditorTheme {
  bg?: string;
  surface?: string;
  accent?: string;
  text?: string;
  border?: string;
}

export interface KnSpawnOptions {
  classIndex?: number;
}

export interface KnMountOptions {
  wasmUrl?: string;
  jsUrl?: string;
  serverUrl?: string;
  assetBase?: string;
  assetManifest?: string[] | Record<string, string | boolean>;
  showBanner?: boolean;
  brandName?: string;
  scriptBrandName?: string;
  fontUrl?: string;
  editorTheme?: KnEditorTheme;
  hideDefaultHud?: boolean;
  hideCrosshair?: boolean;
  hideDefaultWeapon?: boolean;
  disableEngineAudio?: boolean;
  module?: Record<string, unknown>;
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
  registerClassModel(key: string, bytes: Uint8Array | null, opts?: KnModelRegistrationOpts): boolean;
  registerViewmodel(weaponKey: string, bytes: Uint8Array | null, opts?: KnModelRegistrationOpts): boolean;
  registerWorldWeapon(weaponKey: string, bytes: Uint8Array | null, opts?: KnModelRegistrationOpts): boolean;
  setPlayerAccessory(playerUid: number, slot: AccessorySlot, bytes: Uint8Array | null, opts?: KnModelRegistrationOpts): boolean;
  registerWorldMesh(id: string, bytes: Uint8Array | ArrayBuffer, opts?: KnWorldMeshOpts): boolean;
  setWorldMeshTransform(id: string, transform: Pick<KnWorldMeshOpts, 'pos' | 'rot' | 'scale'>): boolean;
  removeWorldMesh(id: string): boolean;
  clearWorldMeshes(): void;
  onCustomEvent(cb: (channel: string, payload: Uint8Array) => void): () => void;
  onCustomEventFrame(cb: (frame: Uint8Array) => void): () => void;
  sendCustomEvent(channel: string, payload: Uint8Array): boolean;
  receiveCustomEventFrame(frame: Uint8Array): boolean;
  spawn(opts?: KnSpawnOptions): boolean;
  setSpectate(enabled: boolean): boolean;
  setEditorTheme(theme: KnEditorTheme): boolean;
  loadFont(bytesOrUrl: Uint8Array | ArrayBuffer | string): Promise<boolean>;
  setMaterialPbr(matName: string, params: {
    roughness?: number;
    metalness?: number;
    envIntensity?: number;
    normalScale?: number;
    aoStrength?: number;
    emissiveScale?: number;
  }): number;
  recaptureEnvProbe(pos?: [number, number, number]): boolean;
}

export declare const ACCESSORY_SLOTS: {
  readonly head: 0;
  readonly back: 1;
  readonly face: 2;
  readonly hands: 3;
  readonly aura: 4;
};

export declare function mount(canvas: HTMLCanvasElement, opts?: KnMountOptions): Promise<KnClientHandle>;
