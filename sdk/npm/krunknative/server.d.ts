export type KnSdkEvent =
  | { type: 'player_join'; uid: number; clientFd: number; name: string }
  | { type: 'player_leave'; uid: number; clientFd: number; name: string }
  | { type: 'player_damage'; attackerUid: number; victimUid: number; weaponId: number; damage: number; headshot: boolean; remainingHp: number }
  | { type: 'player_kill'; killerUid: number; victimUid: number; weaponId: number; headshot: boolean }
  | { type: 'trigger_enter' | 'trigger_exit' | 'interact'; uid: number; objectIndex: number; triggerId: number; tag: string }
  | { type: 'round_end'; winnerUid: number; winningTeam: number; modeId: number }
  | { type: 'ks_host_event'; uid: number; channel: string; payload: Uint8Array };

export type KnSdkDamageFilter = (attackerUid: number, victimUid: number, weaponId: number) => boolean;

export interface KnSdkWeaponDef {
  id: number;
  name: string;
  kind: 'hitscan' | 'melee' | 'projectile';
  damage: number;
  headMultiplier?: number;
  pellets?: number;
  spreadRad?: number;
  magazineRounds?: number;
  reloadMs?: number;
  cooldownMs?: number;
  range?: number;
  damageDrop?: number;
  coneRad?: number;
}

export interface KnSdkPlayerFlags {
  noclip?: boolean;
  frozen?: boolean;
  lockShooting?: boolean;
  lockMelee?: boolean;
}

export interface KnSdkServerConfig {
  mapJson: string;
  modeId?: number;
  maxPlayers?: number;
  tickRate?: number;
  enableBots?: boolean;
}

export interface KnSdkSnapshot {
  now: number;
  clients: number;
  players: Array<{
    uid: number;
    name: string;
    active: boolean;
    hp: number;
    pos: [number, number, number];
    dir: [number, number];
  }>;
}

export interface KnSdkServer {
  step(dtSeconds: number): void;
  clientConnect(remoteIp?: string): number;
  clientDisconnect(fd: number): void;
  clientPushRx(fd: number, data: Uint8Array): boolean;
  clientPopTx(fd: number, maxBytes?: number): Uint8Array | null;
  onEvent(cb: (ev: KnSdkEvent) => void): void;
  setDamageFilter(cb: KnSdkDamageFilter | null): void;
  teleportPlayer(uid: number, x: number, y: number, z: number, yaw: number, pitch: number): boolean;
  setPlayerFlags(uid: number, flags: KnSdkPlayerFlags): boolean;
  registerWeapon(def: KnSdkWeaponDef): boolean;
  ksEval(source: string): void;
  ksCall(fnName: string, payloadJson?: string): boolean;
  getSnapshot(): KnSdkSnapshot;
  destroy(): void;
}

export declare function createServer(config: KnSdkServerConfig): KnSdkServer;
