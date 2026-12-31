# KrunkNative post-H65 headless performance profile (2026-12-31)

## Summary

Headless GPU and CPU profile of `/home/dev/src/KrunkNative/cmake-build-release/client_bin` at commit `531d1da` (built `2026-12-31 21:21`, includes `H51a` `2ff6491`, `H51b` `34cca2d`, `H58` `e8cdf61`, and `H65` `531d1da`) across `00_burg`, `10_kanji`, `02_sandstorm`, and `03_subzero` for `rt=0`, `rt=1`, and `rt=2` at `RT_SCALE=0.5`.

All 12 runs used strict headless flags: `DISPLAY= WAYLAND_DISPLAY= KRUNKNATIVE_HEADLESS=1 KRUNKNATIVE_VSYNC=0 KRUNKNATIVE_FRAME_CAP=0 KRUNKNATIVE_RT_SCALE=0.5 KRUNKNATIVE_RT_PRESET=0 KRUNKNATIVE_GPU_TIMING=1 KRUNKNATIVE_RT_TIMING=1 KRUNKNATIVE_SCENE_STATS=1 KRUNKNATIVE_PROFILE=1 KRUNKNATIVE_RT=<0|1|2> ./cmake-build-release/client_bin --headless --offline --map assets/maps/official/<slug>.json`. Note that `KRUNKNATIVE_PROFILE=1` is not consumed by `client_bin`; per-pass GPU/CPU timing comes from `KRUNKNATIVE_GPU_TIMING=1` (`client/src/gpu_timer.c:43`), RT sub-pass GPU timing from `KRUNKNATIVE_RT_TIMING=1` (`client/src/rt/rt_pass.c:1893`), and draw counts from `KRUNKNATIVE_SCENE_STATS=1` (`client/src/scene.c:906`).

`00_burg`, `10_kanji`, and `02_sandstorm` ran with `timeout 10s`; `03_subzero` spent `5045-5057 ms` CPU in initial `pre` load and was re-run with `timeout 20s` to capture steady-state windows. First 2 timing windows were discarded as warmup (where >3 windows existed).

Raw logs: `/home/dev/.gemini/antigravity/brain/5fdecb68-bb30-41e4-8eac-2fc5fea05078/scratch/<map>_rt<0|1|2>.log`.

## Measurement anomaly: transient `post` pass GPU stall

Several runs recorded steady-state `post` GPU times of `8.5-27.1 ms` while `post` CPU stayed flat at `0.011-0.018 ms` and clean runs (`02_sandstorm rt=1/2`, `03_subzero rt=2`, and single clean windows on `00_burg rt=0`, `10_kanji rt=0/2`, `03_subzero rt=0/1`) recorded `post` at `1.404-2.076 ms`. For example, `00_burg rt=0` printed `post 1.478`, `post 1.534`, `post 6.959`, then `post 20.842-23.116 ms` with `cpu post 0.011-0.022 ms`. Meanwhile `sky`, `rt`, `world`, `page`, and all `[rt-timing]` sub-passes remained consistent across clean and stalled windows. The table below reports both clean-`post` GPU totals (where at least one `post < 3.0 ms` window exists) and raw all-steady `post` values.

## Top-level GPU and CPU frame times

| Map | Mode | Steady n | Clean GPU ms (FPS) | Raw GPU ms | `post` ms (clean / raw) | `rt` ms | `world` ms | `sky` ms | `page` ms | CPU ms (FPS) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `00_burg` | `rt=0` | 296 | **5.699** (175.5) | 23.549 | 1.534 / 18.463 | 0.289 | 2.944 | 0.124 | 1.679 | **1.499** (667.2) |
| `00_burg` | `rt=1` | 210 | n/a (all stalled) | 33.680 | n/a / 22.146 | 3.696 | 4.791 | 1.190 | 1.771 | **2.840** (352.1) |
| `00_burg` | `rt=2` | 161 | n/a (all stalled) | 37.682 | n/a / 20.102 | 9.138 | 5.586 | 1.189 | 1.569 | **1.849** (540.9) |
| `10_kanji` | `rt=0` | 395 | **7.061** (141.6) | 17.809 | 1.642 / 12.187 | 0.294 | 3.478 | 0.130 | 1.675 | **1.283** (779.4) |
| `10_kanji` | `rt=1` | 172 | n/a (all stalled) | 41.251 | n/a / 27.136 | 4.149 | 6.713 | 1.268 | 1.881 | **2.063** (484.6) |
| `10_kanji` | `rt=2` | 165 | **21.443** (46.6) | 30.443 | 1.955 / 9.775 | 10.669 | 7.099 | 1.261 | 1.566 | **1.550** (645.0) |
| `02_sandstorm` | `rt=0` | 251 | n/a (all stalled) | 28.352 | n/a / 24.135 | 0.241 | 2.046 | 0.129 | 1.747 | **0.877** (1140.4) |
| `02_sandstorm` | `rt=1` | 489 | **12.362** (80.9) | 12.337 | 1.679 / 1.680 | 2.338 | 5.506 | 1.192 | 1.579 | **0.801** (1248.9) |
| `02_sandstorm` | `rt=2` | 398 | **17.777** (56.3) | 17.738 | 1.688 / 1.689 | 7.227 | 5.983 | 1.193 | 1.588 | **1.134** (882.1) |
| `03_subzero` | `rt=0` | 568 | **4.881** (204.9) | 12.356 | 1.404 / 8.537 | 0.204 | 1.782 | 0.128 | 1.671 | **0.915** (1092.9) |
| `03_subzero` | `rt=1` | 233 | **12.732** (78.5) | 26.179 | 2.076 / 15.321 | 3.288 | 4.767 | 1.185 | 1.561 | **1.071** (933.7) |
| `03_subzero` | `rt=2` | 428 | **16.557** (60.4) | 16.483 | 1.746 / 1.748 | 7.011 | 4.902 | 1.192 | 1.582 | **1.632** (612.7) |

## RT GPU sub-pass breakdown (`[rt-timing]`, `RT_SCALE=0.5`, 640x360)

| Map | Mode | n | Total ms | `upload` | `prepass` | `trace` | `gi` | `denoise` | `gi_dn` | `trace` share | `denoise+gi_dn` share |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `00_burg` | `rt=1` | 223 | **3.627** | 0.010 | 0.284 | **2.006** | 0.000 | **1.326** | 0.000 | 55.3% | 36.6% |
| `00_burg` | `rt=2` | 187 | **9.213** | 0.016 | 0.278 | **4.654** | 1.849 | **1.704** | 0.712 | 50.5% | 26.2% |
| `10_kanji` | `rt=1` | 171 | **4.151** | 0.010 | 0.302 | **2.593** | 0.000 | **1.245** | 0.000 | 62.5% | 30.0% |
| `10_kanji` | `rt=2` | 187 | **10.626** | 0.010 | 0.276 | **6.282** | 1.831 | **1.566** | 0.662 | 59.1% | 21.0% |
| `02_sandstorm` | `rt=1` | 487 | **2.365** | 0.009 | 0.261 | 0.806 | 0.000 | **1.288** | 0.000 | 34.1% | **54.5%** |
| `02_sandstorm` | `rt=2` | 397 | **7.225** | 0.010 | 0.251 | **3.196** | 1.218 | **1.775** | 0.775 | 44.2% | **35.3%** |
| `03_subzero` | `rt=1` | 275 | **3.277** | 0.067 | 0.216 | **1.838** | 0.000 | **1.155** | 0.000 | 56.1% | 35.2% |
| `03_subzero` | `rt=2` | 428 | **7.015** | 0.010 | 0.220 | **3.840** | 0.857 | **1.478** | 0.608 | 54.7% | 29.7% |

`reflect`, `refl_dn`, `water`, and `shafts` were `0.000 ms` on all 8 RT runs.

### RT scene stats

- `00_burg` (`rt=2`): 1518 instances (0 alpha-tested), 79 BLAS, 6537 triangles, 2451 TLAS nodes, 849 materials
- `10_kanji` (`rt=2`): 1878 instances (0 alpha-tested), 79 BLAS, 24676 triangles, 3173 TLAS nodes, 1194 materials
- `02_sandstorm` (`rt=2`): 1273 instances (36 alpha-tested), 78 BLAS, 13255 triangles, 2161 TLAS nodes, 526 materials
- `03_subzero` (`rt=2`): 1130 instances (0 alpha-tested), 92 BLAS, 13996 triangles, 1765 TLAS nodes, 589 materials

## CPU per-pass breakdown and draw counts

Every run is now firmly GPU-bound (CPU total `0.801-2.840 ms`, down from `10.548-25.422 ms` at `H50`).

| Map | Mode | CPU total | `world` | `rt` | `pre` | `preview` | `page` | `vfx` | `hud` | `draws` | `inst_calls` | `inst_objs` | `single_draws` (% of `draws`) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `00_burg` | `rt=0` | 1.499 | 0.433 | 0.356 | 0.191 | 0.105 | 0.099 | 0.250 | 0.037 | 339.0 | 99.1 | 758.1 | 239.9 (**70.8%**) |
| `00_burg` | `rt=1` | 2.840 | 0.724 | 0.819 | 0.245 | 0.186 | 0.171 | 0.610 | 0.047 | 269.3 | 82.7 | 524.7 | 186.7 (**69.3%**) |
| `00_burg` | `rt=2` | 1.849 | 0.520 | 0.479 | 0.208 | 0.152 | 0.107 | 0.313 | 0.039 | 340.3 | 101.7 | 768.7 | 238.7 (**70.1%**) |
| `10_kanji` | `rt=0` | 1.283 | 0.413 | 0.304 | 0.122 | 0.085 | 0.085 | 0.217 | 0.034 | 330.3 | 120.7 | 840.2 | 209.7 (**63.5%**) |
| `10_kanji` | `rt=1` | 2.063 | 0.828 | 0.523 | 0.176 | 0.183 | 0.135 | 0.127 | 0.051 | 286.7 | 102.3 | 666.7 | 184.3 (**64.3%**) |
| `10_kanji` | `rt=2` | 1.550 | 0.666 | 0.397 | 0.110 | 0.123 | 0.094 | 0.097 | 0.037 | 277.0 | 100.0 | 637.3 | 177.0 (**63.9%**) |
| `02_sandstorm` | `rt=0` | 0.877 | 0.183 | 0.134 | 0.177 | 0.105 | 0.098 | 0.116 | 0.037 | 101.3 | 19.0 | 54.3 | 82.3 (**81.2%**) |
| `02_sandstorm` | `rt=1` | 0.801 | 0.317 | 0.158 | 0.090 | 0.084 | 0.077 | 0.022 | 0.028 | 99.1 | 19.2 | 54.8 | 79.9 (**80.6%**) |
| `02_sandstorm` | `rt=2` | 1.134 | 0.403 | 0.243 | 0.136 | 0.140 | 0.113 | 0.026 | 0.041 | 97.5 | 19.0 | 54.0 | 78.5 (**80.5%**) |
| `03_subzero` | `rt=0` | 0.915 | 0.229 | 0.122 | 0.085 | 0.076 | 0.189 | 0.158 | 0.032 | 216.5 | 36.1 | 134.0 | 180.4 (**83.3%**) |
| `03_subzero` | `rt=1` | 1.071 | 0.449 | 0.214 | 0.093 | 0.108 | 0.094 | 0.047 | 0.041 | 215.7 | 36.0 | 128.0 | 179.7 (**83.3%**) |
| `03_subzero` | `rt=2` | 1.632 | 0.614 | 0.314 | 0.103 | 0.123 | 0.354 | 0.048 | 0.042 | 211.1 | 35.1 | 128.9 | 176.0 (**83.4%**) |

## Delta vs `H50` (`perf_profile_post_h36_20261230.md`)

- `10_kanji rt=2` GPU `rt` total: `17.103 -> 10.626 ms` (**-37.9%**); `gi`: `6.249 -> 1.831 ms` (**-70.7%**); `trace`: `8.779 -> 6.282 ms` (**-28.4%**).
- `00_burg rt=2` GPU `rt` total: `13.231 -> 9.213 ms` (**-30.4%**); `gi`: `5.589 -> 1.849 ms` (**-66.9%**); `trace`: `5.400 -> 4.654 ms` (**-13.8%**).
- `10_kanji rt=2` CPU `world`: `13.205 -> 0.666 ms` (**-95.0%**); CPU total: `24.009 -> 1.550 ms` (**-93.5%**).
- `00_burg rt=2` CPU `world`: `7.468 -> 0.520 ms` (**-93.0%**); CPU total: `14.788 -> 1.849 ms` (**-87.5%**).
- Regression / unoptimized growth: `gi_dn` rose from `0.454-0.504 ms` (`H50`) to `0.608-0.775 ms` (`H65`), and `denoise` rose from `0.769-1.283 ms` (`H50`) to `1.155-1.775 ms` (`H65`).

## Top bottlenecks (`file:line`)

### #1 GPU bottleneck: `trace` (`3.196-6.282 ms` at `rt=2`, `0.806-2.593 ms` at `rt=1`)
- `assets/shaders/rt_trace.frag:122` and `assets/shaders/rt_trace.frag:151-155`: `rt_sun_split` (H58) skips static sun rays when `((x>>3)+(y>>3))&1 != frame_index&1`, while `rt_ao_split` (when `g_rays == 1`) skips static AO rays on the inverted condition `== frame_index&1`. Every 8x8 GPU warp therefore still executes BVH traversal on every frame.
- `assets/shaders/rt_trace.frag:80-104`: `surface_normal()` performs 4 `rt_depth` fetches and up to 4 `world_at()` mat4 multiplies on every non-sky pixel unconditionally, including pixels skipped by `rt_sun_split`/`rt_ao_split` or facing away from the sun (`dot(n, sun_direction) <= 0.0`).

### #2 GPU bottleneck: `denoise` (`1.155-1.775 ms`) + `gi_dn` (`0.608-0.775 ms`)
- `assets/shaders/rt_denoise.frag:155-171`: `pass == 0` executes the full 3x3 neighborhood loop (8 `rt_depth` + 8 `rt_input` texture fetches) even when `current.r < 0.0` (H58 skipped sun tile) or `current.g < 0.0` (skipped AO tile).
- `client/src/rt/rt_pass.c:1194-1212`: `denoise()` dispatches 3 fullscreen 5x5 a-trous passes (`step_size=1, 2` R+G, `step_size=4` G-only when `RT_EFFECT_AO` is set).
- `assets/shaders/rt_denoise.frag:207-298`: `pass == 1` uses float `uv` `texture()` on `rt_input` and `rt_normal` plus `exp()` for every tap (16 fetches/pixel/pass, 48 fetches/pixel across 3 passes), with no early depth rejection before reading `rt_normal` (unlike `assets/shaders/rt_gi_denoise.frag:157-194`, which uses `texelFetch` and cached 1-channel `rt_depth`).
- `assets/shaders/rt_gi_denoise.frag:96-111` and `124-152`: `pass == 0` still executes 3x3 `texelFetch` + `texture(rt_depth)` loops on active border pixels and a 3x3 + 4-tap fallback on skipped disoccluded tiles.

### Secondary GPU cost: `world` (`rt=0 -> rt=1/2` jump) and `sky`
- `world` GPU jumps from `1.782-3.478 ms` (`rt=0`) to `4.767-7.099 ms` (`rt=1/2`), a `+2.5` to `+3.9 ms` fragment shading delta.
- `sky` GPU jumps from `0.124-0.132 ms` (`rt=0`) to `1.184-1.268 ms` (`rt=1/2`), a fixed `+1.06 ms` physical sky cost.

### #1 CPU bottleneck: `world` (`0.183-0.828 ms`) and `rt` (`0.122-0.819 ms`)
- `client/src/scene.c:702-748` and `client/src/materials/basic.c:1602-1657`: `single_draws` remain `63.5%-83.4%` of all `scene_render` draw calls. `basic_material_instancing_key()` hashes ~35 struct fields with FNV-1a byte-by-byte on every visible opaque mesh every frame.
- `client/src/rt/rt_pass.c:982-1065`: `prepass()` runs `qsort` over visible instances and issues one uninstanced `glDrawElements` per instance with 2 `glUniformMatrix4fv` uploads and a `memcpy` per draw.

## Proposed follow-up hypotheses

### H70: `rt_denoise.frag` `texelFetch` + depth-first reject + 2-pass spatial schedule
- **Target**: `assets/shaders/rt_denoise.frag:125-298`, `client/src/rt/rt_pass.c:1194-1212`, `assets/shaders/rt_gi_denoise.frag:62-204`.
- **Change**: Short-circuit the 3x3 temporal clamp loop in `rt_denoise.frag` `pass == 0` for skipped H58/H65 channels that already hold valid history; convert `pass == 1` to integer `texelFetch` with `rt_depth` linearization (mirroring `rt_gi_denoise.frag:157-194`) and depth-reject before fetching `rt_normal` or `rt_input`; evaluate dropping the third `step_size=4` AO-only pass (or switching it to a 5-tap cross kernel).
- **Expected impact**: `-0.5 to -0.9 ms` GPU on `rt=1` and `rt=2` (`denoise` is currently `54.5%` of `rt` GPU time on `02_sandstorm rt=1` and `1.478-1.775 ms` across all maps at `rt=2`).

### H71: Co-phase `rt_sun_split` and `rt_ao_split` 8x8 tile parity in `rt_trace.frag`
- **Target**: `assets/shaders/rt_trace.frag:80-165`, `client/src/rt/rt_pass.c:1100-1112`.
- **Change**: Switch `rt_ao_split` (`rt_trace.frag:151-155`) to the **same** 8x8 tile parity as `rt_sun_split` (`rt_trace.frag:122`) so half of all static 8x8 GPU warps exit before any BVH traversal each frame instead of alternating sun-only vs AO-only across every warp. Defer `surface_normal()` reconstruction (`rt_trace.frag:80-104`) until after the tile-skip check.
- **Expected impact**: `-1.2 to -2.5 ms` GPU on `rt=2` (`10_kanji` `6.282 ms`, `00_burg` `4.654 ms`, `03_subzero` `3.840 ms`, `02_sandstorm` `3.196 ms`). Verify temporal stability on disoccluded edges with `KRUNKNATIVE_RT_SUN_FULL` / `KRUNKNATIVE_RT_AO_FULL` A/B.

### H72: Cache `basic_material_instancing_key` hash + instance `rt_pass.c:prepass()`
- **Target**: `client/src/materials/basic.c:1602-1657`, `client/src/scene.c:702-748`, `client/src/rt/rt_pass.c:982-1065`.
- **Change**: Cache the FNV-1a instancing key per `BasicMaterial` (invalidated when material properties change) to stop per-frame byte hashing in `scene_render()`; audit why `63.5%-83.4%` of draws remain `single_draws`; batch static opaque cubes in `rt_pass.c:prepass()` using `glDrawElementsInstancedBaseInstance` so the 3-MRT prepass drops per-instance `glUniformMatrix4fv` and `glDrawElements` overhead.
- **Expected impact**: `-0.15 to -0.35 ms` CPU across `world` + `rt`, and `-0.08 to -0.15 ms` GPU on `prepass` (`0.216-0.302 ms`).
