# krunknative

Embeddable KrunkNative game engine SDK for Node.js and browsers.

## Subpath exports

- `krunknative/server`: Native N-API v8 authoritative server (`createServer`, `step`, `connectClient`, `pushRx`, `popTx`, `drainEvents`, `setDamageFilter`, `teleportPlayer`, `setPlayerFlags`, `registerWeapon`, `ksEval`, `ksLoadBytecode`, `ksCall`, `snapshot`). Ships with prebuilt native binaries in `prebuilds/` and zero CMake glue for consumers.
- `krunknative/map-worker`: Node `worker_threads` manager (`createMapWorkerManager`, `spawnMapWorker`) running isolated concurrent `KnSdkServer` instances in-process with live `hotSwapMap` and `hotSwapScript`.
- `krunknative/ks`: Secure `KNBC` v1 KrunkScript binary bytecode compiler and verifier (`compileBytecode`, `verifyBytecode`, `loadBytecode`) with HMAC-SHA256 signing and optional opcode/constant scrambling.
- `krunknative/client`: Browser WebGL2/WASM embed runtime (`mount`, `ACCESSORY_SLOTS`) with bundled `dist/client.js` and `dist/client.wasm`, pluggable `NetDgramBackend`, focus/pointer-lock/settings bridges, and runtime in-memory GLB/OBJ `registerClassModel`, `registerViewmodel`, and 5-slot `setPlayerAccessory`.
- `krunknative/wire`: Zero-JSON `KNW1` binary worker framing (`encodeFrame`, `decodeFrame`, `createPeer`).
