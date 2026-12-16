import assert from 'node:assert/strict';
import { createServer } from './server.js';
import { createMapWorkerManager } from './map-worker.js';
import { compileBytecode } from './ks.js';

const testMap = JSON.stringify({
  name: 'sdk_napi_arena',
  spawns: [[0, 10, 0], [40, 10, 0]],
  objects: [
    { p: [0, 0, 0], s: [200, 10, 200] },
  ],
});

let checks = 0;
function check(cond, msg) {
  checks++;
  assert.ok(cond, msg);
}

const server = createServer({
  mapJson: testMap,
  modeId: 0,
  maxPlayers: 16,
  tickRate: 60,
  enableBots: false,
});
check(server !== null && typeof server === 'object', 'createServer returned handle');

// Register custom hitscan + melee weapons
check(server.registerWeapon({
  id: 40,
  name: 'Boxing Gloves',
  kind: 'melee',
  damage: 35,
  headMultiplier: 1.5,
  pellets: 1,
  cooldownMs: 350,
  range: 18,
  coneRad: 0.7,
}) === true, 'registerWeapon melee succeeded');

check(server.registerWeapon({
  id: 41,
  name: 'Rail Carbine',
  kind: 'hitscan',
  damage: 45,
  headMultiplier: 2.0,
  pellets: 1,
  spreadRad: 0.002,
  magazineRounds: 12,
  reloadMs: 1400,
  cooldownMs: 200,
  range: 700,
}) === true, 'registerWeapon hitscan succeeded');

// Install damage filter
server.setDamageFilter((attackerUid, victimUid, weaponId) => {
  return attackerUid !== victimUid && weaponId >= 0;
});

// Connect two virtual clients
const fd1 = server.connectClient('127.0.0.1');
const fd2 = server.connectClient('127.0.0.2');
check(fd1 >= 0 && fd2 >= 0 && fd1 !== fd2, 'connectClient returned distinct fds');
check(server.clientCount() === 2, 'clientCount == 2');

// Pop initial outbound frames
const tx1 = server.popTx(fd1);
check(tx1 instanceof Uint8Array && tx1.byteLength > 0, 'popTx returned initial server frames');

// Drain join events
const joinEvents = server.drainEvents();
const joins = joinEvents.filter((e) => e.type === 'player_join');
check(joins.length === 2, 'drainEvents returned 2 player_join events');
check(server.drainEvents().length === 0, 'drainEvents emptied ring buffer');

// Step simulation 10 ticks at 60 Hz
for (let i = 0; i < 10; i++) {
  server.step(1 / 60);
}

// KrunkScript eval + GAME.HOST.emit + GAME.NETWORK.send + ksCall
server.ksEval(`
  public action start() {
    GAME.HOST.emit("arena.ready", "{\\"ok\\":true}");
  }
  public action ping(str msg) {
    GAME.HOST.emit("arena.pong", msg, 7);
    GAME.NETWORK.send("net.echo", "from_net");
  }
`);
check(server.ksCall('ping', '{"seq":42}') === true, 'ksCall ping succeeded');
check(server.ksCall('nonexistent') === false, 'ksCall missing action returns false');

const ksEvents = server.drainEvents().filter((e) => e.type === 'ks_host_event');
check(ksEvents.length === 3, `expected 3 ks_host_event entries, got ${ksEvents.length}`);

const dec = new TextDecoder();
const readyEv = ksEvents.find((e) => e.channel === 'arena.ready');
const pongEv = ksEvents.find((e) => e.channel === 'arena.pong');
const netEv = ksEvents.find((e) => e.channel === 'net.echo');
check(readyEv && dec.decode(readyEv.payload) === '{"ok":true}', 'GAME.HOST.emit in start() delivered');
check(pongEv && pongEv.uid === 7 && dec.decode(pongEv.payload) === '{"seq":42}', 'GAME.HOST.emit in ksCall() delivered with uid');
check(netEv && dec.decode(netEv.payload) === 'from_net', 'GAME.NETWORK.send fallback delivered');

// Custom host emit from JS
server.emitHostEvent(3, 'host.custom', 'hello_host');
const customEvs = server.drainEvents();
check(customEvs.length === 1 && customEvs[0].channel === 'host.custom' && dec.decode(customEvs[0].payload) === 'hello_host',
  'emitHostEvent delivered through ring buffer');

// Snapshot
const snap = server.snapshot();
check(typeof snap.now === 'number' && snap.now > 0, 'snapshot.now advanced');
check(snap.clients === 2, 'snapshot.clients == 2');
check(Array.isArray(snap.players), 'snapshot.players is array');

// Teleport / flags on unknown uid returns false cleanly
check(server.teleportPlayer(9999, 1, 2, 3, 0, 0) === false, 'teleportPlayer unknown uid returns false');
check(server.teleportPlayer(0, Number.NaN, 2, 3, 0, 0) === false, 'teleportPlayer NaN returns false');
check(server.setPlayerFlags(9999, { noclip: true, frozen: true }) === false, 'setPlayerFlags unknown uid returns false');

// Invalid damage filter throws without breaking server
let filterThrew = false;
try {
  server.setDamageFilter('not-a-fn');
} catch {
  filterThrew = true;
}
check(filterThrew, 'setDamageFilter rejects non-function');

// Weapon re-registration on same id reuses slot; invalid id returns false
for (let i = 0; i < 36; i++) {
  check(server.registerWeapon({ id: 40, name: `Gloves v${i}`, kind: 'melee', damage: 30 + i }) === true,
    'registerWeapon re-registering same id reuses slot');
}
check(server.registerWeapon({ id: -5, name: 'Bad' }) === false, 'registerWeapon negative id returns false');

// step(NaN) does not poison snapshot.now
server.step(Number.NaN);
check(Number.isFinite(server.snapshot().now), 'step(NaN) does not poison server clock');

// Disconnect and verify player_leave on next step
server.disconnectClient(fd1);
server.step(1 / 60);
const leaveEvents = server.drainEvents().filter((e) => e.type === 'player_leave');
check(leaveEvents.length === 1 && leaveEvents[0].clientFd === fd1, 'player_leave fired after disconnect');
check(server.clientCount() === 1, 'clientCount == 1 after disconnect');

// Clear damage filter and destroy
server.setDamageFilter(null);
server.destroy();
// Idempotent second destroy
server.destroy();

// Multi-worker isolation + hot-swap test via worker_threads
const mgr = createMapWorkerManager();
const wA = mgr.spawn('arena-a', {
  config: { mapJson: testMap, modeId: 0, maxPlayers: 8, tickRate: 60, enableBots: false },
  ksSource: 'public action start() { GAME.HOST.emit("worker", "A"); }',
});
const wB = mgr.spawn('arena-b', {
  config: { mapJson: testMap, modeId: 0, maxPlayers: 8, tickRate: 60, enableBots: false },
  ksSource: 'public action start() { GAME.HOST.emit("worker", "B"); }',
});

const [fdA1, fdA2, fdB1] = await Promise.all([
  wA.connectClient('127.0.0.1'),
  wA.connectClient('127.0.0.2'),
  wB.connectClient('127.0.0.3'),
]);
check(fdA1 >= 0 && fdA2 >= 0 && fdB1 >= 0, 'concurrent worker_threads connected clients');

await Promise.all([wA.step(1 / 60), wB.step(1 / 60)]);
const [snapA, snapB, evsA, evsB] = await Promise.all([
  wA.snapshot(),
  wB.snapshot(),
  wA.drainEvents(),
  wB.drainEvents(),
]);
check(snapA.clients === 2 && snapB.clients === 1, 'concurrent workers have isolated client counts');
const ksA = evsA.find((e) => e.type === 'ks_host_event' && e.channel === 'worker');
const ksB = evsB.find((e) => e.type === 'ks_host_event' && e.channel === 'worker');
check(ksA && dec.decode(ksA.payload) === 'A', 'worker A emitted isolated KS event');
check(ksB && dec.decode(ksB.payload) === 'B', 'worker B emitted isolated KS event');

// Live hot-swap map + script on worker A
const mapV2 = JSON.stringify({
  name: 'sdk_napi_arena_v2',
  spawns: [[10, 10, 10], [-10, 10, -10]],
  objects: [{ p: [0, 0, 0], s: [300, 10, 300] }],
});
await wA.hotSwapMap(mapV2, {
  ksSource: 'public action start() { GAME.HOST.emit("swap", "map_v2"); }',
});
const swapEvs = await wA.drainEvents();
const swapEv = swapEvs.find((e) => e.type === 'ks_host_event' && e.channel === 'swap');
check(swapEv && dec.decode(swapEv.payload) === 'map_v2', 'hotSwapMap reloaded map and KS script live');

await wA.hotSwapScript('public action start() { GAME.HOST.emit("swap", "script_v2"); }');
const scriptSwapEvs = await wA.drainEvents();
const scriptSwapEv = scriptSwapEvs.find((e) => e.type === 'ks_host_event' && e.channel === 'swap');
check(scriptSwapEv && dec.decode(scriptSwapEv.payload) === 'script_v2', 'hotSwapScript reloaded KS script live');

// Signed bytecode hot-swap with string hmacKey + invalid map rollback while client is connected
const bcKey = 'sdk-test-hmac-key';
const signedBc = compileBytecode('public action start() { GAME.HOST.emit("swap", "bc_v3"); }', {
  side: 'server',
  hmacKey: bcKey,
});
await wA.connectClient('127.0.0.9');
await wA.hotSwapMap(mapV2, { ksBytecode: signedBc, hmacKey: bcKey });
const bcSwapEvs = await wA.drainEvents();
const bcSwapEv = bcSwapEvs.find((e) => e.type === 'ks_host_event' && e.channel === 'swap');
check(bcSwapEv && dec.decode(bcSwapEv.payload) === 'bc_v3', 'hotSwapMap loaded signed bytecode with string hmacKey');

let badMapFailed = false;
try {
  await wA.hotSwapMap('{not valid json');
} catch {
  badMapFailed = true;
}
check(badMapFailed, 'hotSwapMap rejects invalid mapJson');
const afterRollbackSnap = await wA.snapshot();
check(typeof afterRollbackSnap.now === 'number', 'worker remains alive after failed hotSwapMap');

await mgr.stopAll();
check(mgr.list().length === 0, 'stopAll terminated all workers');

console.log(`test_server.mjs: ${checks} checks, 0 failures`);
