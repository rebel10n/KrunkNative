# KrunkNative headless performance profile (2026-12-30)

## Summary

Paired headless GPU and CPU frame-time audit of `cmake-build-release/client_bin` built at commit `e61ee698d408` (post-`01fc910`) on Linux x86_64. All 8 runs (4 maps x 2 RT modes) executed strictly headless (`DISPLAY` and `WAYLAND_DISPLAY` unset, `KRUNKNATIVE_HEADLESS=1`, `--headless`) on Mesa Intel Iris Xe Graphics (ADL GT2), GL 4.6 Core Profile, Mesa 26.0.6, 1280x720 pbuffer, uncapped (`KRUNKNATIVE_VSYNC=0`, `KRUNKNATIVE_FRAME_CAP=0`), `KRUNKNATIVE_RT_SCALE=0.5` (640x360 RT targets), `KRUNKNATIVE_RT_PRESET=0`, `rtTaa=1`, `rtBloom=1`, `rtDenoise=1`, `antiAlias=1`, `shadows=1`.

Key headline findings:

- Every single run (8/8) is CPU-bound: total CPU frame time exceeds total GPU frame time on every map in both `rtMode=1` and `rtMode=2` (e.g., `00_burg rt1`: CPU 32.359 ms vs GPU 24.385 ms; `10_kanji rt1`: CPU 37.410 ms vs GPU 29.038 ms; `02_sandstorm rt2`: CPU 26.125 ms vs GPU 15.637 ms).
- **#1 CPU bottleneck**: `world` (`scene_render`) on 6/8 runs: 16.062 ms (49.6%) on `00_burg rt1`, 19.385 ms (51.8%) on `10_kanji rt1`, 9.500 ms (35.3%) on `03_subzero rt1`, 18.909 ms (48.9%) on `00_burg rt2`, 19.121 ms (49.7%) on `10_kanji rt2`, and 8.972 ms (40.4%) on `03_subzero rt2`. On `02_sandstorm`, `page` (HTML UI overlay) exceeds `world`: 5.904 ms (39.7%) vs 4.943 ms (33.3%) in `rt1`, and 10.380 ms (39.7%) vs 8.918 ms (34.1%) in `rt2`.
- **#1 GPU bottleneck (`rtMode=1`, shipped user config)**: `world` (`scene_render`) on all 4 maps: 16.017 ms (65.7%) on `00_burg`, 17.706 ms (61.0%) on `10_kanji`, 4.811 ms (35.3%) on `03_subzero`, and 4.673 ms (43.4%) on `02_sandstorm`. Note that on `00_burg` and `10_kanji`, `world` GPU span closely tracks `world` CPU span (16.017 vs 16.062 ms and 17.706 vs 19.385 ms), indicating CPU draw-submission starvation inside `GL_TIMESTAMP` brackets rather than pure shader ALU saturation.
- **#1 GPU bottleneck (`rtMode=2`, full RT with GI)**: `rt` (`rt_frame`) on all 4 maps: 13.925 ms (45.4%) on `00_burg`, 21.630 ms (60.5%) on `10_kanji`, 9.508 ms (54.7%) on `03_subzero`, and 7.482 ms (47.8%) on `02_sandstorm`. Within `rt`, `gi` + `trace` dominate (85.6%-90.9% of RT time).
- **#2 CPU bottleneck (and #1 on `02_sandstorm`)**: `page` (HTML UI engine) consumes 5.904-10.380 ms CPU (21.8%-39.7% of total CPU frame) even when idle in the headless offline view.

## Environment and methodology

- Hardware: 12th Gen Intel Core i7-1265U (10 cores / 12 threads), 30 GiB RAM, Intel Alder Lake-UP3 GT2 Iris Xe Graphics (`/dev/dri/card1`).
- Software: Linux `6.19.10-300.fc44.x86_64`, Mesa 26.0.6, GL 4.6 (Core Profile).
- Binary: `/home/user/src/KrunkNative/cmake-build-release/client_bin` rebuilt at 2026-12-30T02:02:51Z from `e61ee698d408` (post-`01fc910`; the prior release binary from 2026-12-29T17:46:21Z pre-dated `01fc910`).
- Instrumentation: built-in non-blocking `GL_TIMESTAMP` ring timers (`GT_SLOTS=4` / `POST_TIMING_LAG=4`):
  - `KRUNKNATIVE_GPU_TIMING=1` (`client/src/gpu_timer.c`): `clear, pre, sky, rt, world, vfx, viewmodel, post, hud, preview, page`.
  - `KRUNKNATIVE_RT_TIMING=1` (`client/src/rt/rt_pass.c`): `upload, prepass, trace, reflect, gi, denoise, refl_dn, gi_dn, water, shafts`.
  - `KRUNKNATIVE_POST_TIMING=1` (`client/src/render_target.c`): `msaa, taa, bloom, up, final`.
- Protocol: sequential runs (`timeout 22s`) rotating `rt1`/`rt2` order across maps (`00_burg`, `10_kanji`, `03_subzero`, `02_sandstorm`). First 3 timer windows (~3s+) discarded for warmup and shader prewarm; steady-state pass times computed as frame-count-weighted averages across the remaining windows.
- Driver script: `/home/user/.gemini/antigravity/brain/9638fed8-7e67-4036-801c-1faa7d5ca474/scratch/run_perf_audit.py`. Raw output: `/home/user/.gemini/antigravity/brain/9638fed8-7e67-4036-801c-1faa7d5ca474/scratch/perf_results.json`.

Measurement caveats:

- `pre` (static shadow map) reads 0.010-0.014 ms GPU in steady state because `client/src/shadow.c` only re-renders on `shadow.dirty` or when `shadowsDynamic` is enabled (it is off in the default config).
- `viewmodel` reads 0.027-0.067 ms GPU and 0.014-0.097 ms CPU because the headless spawn/menu state does not draw the active first-person weapon model in these captures.
- `reflect` and `refl_dn` read 0.00 ms in `rtMode=2` because `rtPreset=0` at spawn view produced no active reflection trace work in those runs.
- Because GL_TIMESTAMP measures elapsed GPU timeline between two CPU-submitted marks, a CPU-starved `scene_render` loop stretches the `world` GPU timestamp interval when the GPU finishes earlier draws while waiting on the CPU for later `glDrawElements` calls.

## Scene complexity

| Map | Mode | Instances | BLAS | Triangles | TLAS nodes | Steady GPU frames |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `00_burg` | `rt1` | 1517 | 78 | 4585 | 2491 | 358 |
| `00_burg` | `rt2` | 1515 | 76 | 3769 | 2485 | 166 |
| `10_kanji` | `rt1` | 1877 | 78 | 6760 | 3189 | 391 |
| `10_kanji` | `rt2` | 1874 | 76 | 4882 | 3177 | 378 |
| `03_subzero` | `rt1` | 1127 | 89 | 2004 | 1821 | 61 |
| `03_subzero` | `rt2` | 1128 | 90 | 2660 | 1821 | 114 |
| `02_sandstorm` | `rt1` | 1104 | 71 | 2590 | 1903 | 240 |
| `02_sandstorm` | `rt2` | 1103 | 71 | 2590 | 1895 | 161 |

Note: instance/triangle counts differ slightly between paired runs because dynamic/bot positions at the moment of the first RT scene build vary slightly.

## Top-level GPU pass breakdown (ms and % of GPU frame)

### `rtMode=1` (shadows + AO, scale 0.5)

| Pass | `00_burg` | `10_kanji` | `03_subzero` | `02_sandstorm` |
| --- | ---: | ---: | ---: | ---: |
| `clear` | 0.014 (0.1%) | 0.013 (0.0%) | 0.012 (0.1%) | 0.011 (0.1%) |
| `pre` (shadow cached) | 0.014 (0.1%) | 0.012 (0.0%) | 0.012 (0.1%) | 0.010 (0.1%) |
| `sky` | 0.849 (3.5%) | 0.770 (2.7%) | 0.682 (5.0%) | 0.600 (5.6%) |
| `rt` | 3.764 (15.4%) | 7.287 (25.1%) | 3.980 (29.2%) | 2.700 (25.1%) |
| `world` (gbuffer/main) | **16.017 (65.7%)** | **17.706 (61.0%)** | **4.811 (35.3%)** | **4.673 (43.4%)** |
| `vfx` | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) |
| `viewmodel` | 0.027 (0.1%) | 0.056 (0.2%) | 0.062 (0.5%) | 0.067 (0.6%) |
| `post` | 1.961 (8.0%) | 1.854 (6.4%) | 1.726 (12.7%) | 1.650 (15.3%) |
| `hud` | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) |
| `preview` | 0.227 (0.9%) | 0.224 (0.8%) | 0.205 (1.5%) | 0.197 (1.8%) |
| `page` (UI) | 1.509 (6.2%) | 1.114 (3.8%) | 2.131 (15.6%) | 0.850 (7.9%) |
| **Total GPU** | **24.385 (41.0 FPS)** | **29.038 (34.4 FPS)** | **13.622 (73.4 FPS)** | **10.761 (92.9 FPS)** |

### `rtMode=2` (shadows + AO + reflections + GI, scale 0.5)

| Pass | `00_burg` | `10_kanji` | `03_subzero` | `02_sandstorm` |
| --- | ---: | ---: | ---: | ---: |
| `clear` | 0.010 (0.0%) | 0.011 (0.0%) | 0.010 (0.1%) | 0.010 (0.1%) |
| `pre` (shadow cached) | 0.010 (0.0%) | 0.011 (0.0%) | 0.011 (0.1%) | 0.010 (0.1%) |
| `sky` | 0.560 (1.8%) | 0.686 (1.9%) | 0.596 (3.4%) | 0.565 (3.6%) |
| `rt` | **13.925 (45.4%)** | **21.630 (60.5%)** | **9.508 (54.7%)** | **7.482 (47.8%)** |
| `world` (gbuffer/main) | 13.033 (42.5%) | 10.500 (29.4%) | 4.563 (26.3%) | 5.033 (32.2%) |
| `vfx` | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) |
| `viewmodel` | 0.028 (0.1%) | 0.044 (0.1%) | 0.061 (0.4%) | 0.056 (0.4%) |
| `post` | 1.614 (5.3%) | 1.693 (4.7%) | 1.556 (9.0%) | 1.463 (9.4%) |
| `hud` | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) | 0.001 (0.0%) |
| `preview` | 0.221 (0.7%) | 0.202 (0.6%) | 0.186 (1.1%) | 0.175 (1.1%) |
| `page` (UI) | 1.290 (4.2%) | 0.945 (2.6%) | 0.879 (5.1%) | 0.841 (5.4%) |
| **Total GPU** | **30.692 (32.6 FPS)** | **35.723 (28.0 FPS)** | **17.373 (57.6 FPS)** | **15.637 (64.0 FPS)** |

## Top-level CPU pass breakdown (ms and % of CPU frame)

### `rtMode=1`

| Pass | `00_burg` | `10_kanji` | `03_subzero` | `02_sandstorm` |
| --- | ---: | ---: | ---: | ---: |
| `pre` | 1.324 (4.1%) | 0.728 (1.9%) | 0.832 (3.1%) | 0.589 (4.0%) |
| `sky` | 0.099 (0.3%) | 0.113 (0.3%) | 0.089 (0.3%) | 0.071 (0.5%) |
| `rt` | 4.631 (14.3%) | 6.574 (17.6%) | 2.909 (10.8%) | 1.442 (9.7%) |
| `world` | **16.062 (49.6%)** | **19.385 (51.8%)** | **9.500 (35.3%)** | 4.943 (33.3%) |
| `vfx` | 0.076 (0.2%) | 0.081 (0.2%) | 0.287 (1.1%) | 0.047 (0.3%) |
| `viewmodel` | 0.019 (0.1%) | 0.018 (0.0%) | 0.015 (0.1%) | 0.025 (0.2%) |
| `post` | 0.579 (1.8%) | 0.530 (1.4%) | 0.491 (1.8%) | 0.567 (3.8%) |
| `hud` | 0.142 (0.4%) | 0.162 (0.4%) | 0.130 (0.5%) | 0.123 (0.8%) |
| `preview` | 1.886 (5.8%) | 1.639 (4.4%) | 4.764 (17.7%) | 1.135 (7.6%) |
| `page` (UI) | 7.533 (23.3%) | 8.163 (21.8%) | 7.909 (29.4%) | **5.904 (39.7%)** |
| **Total CPU** | **32.359 (30.9 FPS)** | **37.410 (26.7 FPS)** | **26.934 (37.1 FPS)** | **14.854 (67.3 FPS)** |

### `rtMode=2`

| Pass | `00_burg` | `10_kanji` | `03_subzero` | `02_sandstorm` |
| --- | ---: | ---: | ---: | ---: |
| `pre` | 1.026 (2.7%) | 0.559 (1.5%) | 0.581 (2.6%) | 0.908 (3.5%) |
| `sky` | 0.118 (0.3%) | 0.084 (0.2%) | 0.164 (0.7%) | 0.109 (0.4%) |
| `rt` | 7.251 (18.7%) | 6.619 (17.2%) | 2.387 (10.8%) | 3.127 (12.0%) |
| `world` | **18.909 (48.9%)** | **19.121 (49.7%)** | **8.972 (40.4%)** | 8.918 (34.1%) |
| `vfx` | 0.145 (0.4%) | 0.048 (0.1%) | 0.039 (0.2%) | 0.083 (0.3%) |
| `viewmodel` | 0.015 (0.0%) | 0.026 (0.1%) | 0.097 (0.4%) | 0.014 (0.1%) |
| `post` | 0.541 (1.4%) | 0.585 (1.5%) | 0.644 (2.9%) | 0.399 (1.5%) |
| `hud` | 0.191 (0.5%) | 0.122 (0.3%) | 0.146 (0.7%) | 0.186 (0.7%) |
| `preview` | 1.574 (4.1%) | 1.727 (4.5%) | 2.433 (11.0%) | 1.993 (7.6%) |
| `page` (UI) | 8.922 (23.1%) | 9.609 (25.0%) | 6.720 (30.3%) | **10.380 (39.7%)** |
| **Total CPU** | **38.700 (25.8 FPS)** | **38.509 (26.0 FPS)** | **22.191 (45.1 FPS)** | **26.125 (38.3 FPS)** |

## RT sub-pass GPU breakdown (`KRUNKNATIVE_RT_TIMING=1`, ms)

| Sub-pass | `00_burg rt1` | `10_kanji rt1` | `03_subzero rt1` | `02_sandstorm rt1` | `00_burg rt2` | `10_kanji rt2` | `03_subzero rt2` | `02_sandstorm rt2` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `upload` | 0.039 | 0.036 | 0.038 | 0.034 | 0.042 | 0.045 | 0.039 | 0.029 |
| `prepass` | 0.481 | 0.367 | 0.263 | 0.236 | 0.379 | 0.327 | 0.210 | 0.218 |
| `trace` | 2.136 | 5.988 | 3.221 | 1.528 | 4.611 | 8.827 | 5.107 | 3.165 |
| `gi` | 0.000 | 0.000 | 0.000 | 0.000 | 7.386 | 11.123 | 2.735 | 2.333 |
| `denoise` | 1.116 | 0.905 | 0.953 | 0.899 | 1.087 | 1.098 | 1.020 | 1.073 |
| `gi_dn` | 0.000 | 0.000 | 0.000 | 0.000 | 0.518 | 0.509 | 0.465 | 0.504 |
| **RT total** | **3.779** | **7.302** | **4.481** | **2.704** | **14.027** | **21.933** | **9.580** | **7.325** |

## Post sub-pass GPU breakdown (`KRUNKNATIVE_POST_TIMING=1`, ms)

| Sub-pass | `00_burg rt1` | `10_kanji rt1` | `03_subzero rt1` | `02_sandstorm rt1` | `00_burg rt2` | `10_kanji rt2` | `03_subzero rt2` | `02_sandstorm rt2` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `taa` | 0.751 | 0.783 | 0.795 | 0.789 | 0.661 | 0.658 | 0.715 | 0.683 |
| `bloom` | 0.812 | 0.713 | 0.712 | 0.538 | 0.667 | 0.723 | 0.550 | 0.504 |
| `final` | 0.408 | 0.353 | 0.368 | 0.297 | 0.280 | 0.308 | 0.291 | 0.266 |
| **Post total** | **1.972** | **1.850** | **1.877** | **1.626** | **1.609** | **1.691** | **1.558** | **1.455** |

`msaa` and `up` are 0.00 ms at native `resolution=1.0`.

## Ranked optimization candidates (expected gain and risk)

### 1. Cut per-draw CPU cost inside `basic_material_update_uniforms()` (`client/src/materials/basic.c:624-960`)
- **Evidence**: `world` takes 16.062-19.385 ms CPU (48.9%-51.8% of total CPU frame) on `00_burg` and `10_kanji` (~1,515-1,877 instances, ~10-12 us per draw). Even after `01fc910`'s `basic_globals_lookup()` memoization, every single draw still executes `memset(&gkey, 0, sizeof(gkey))`, copies ~200 bytes of lighting state, calls `env_map_is_equirect()`, `env_map_has_dome()`, `rt_world_effects()`, `rt_cinematic()`, `rt_viewmodel_drawing()`, scans `g_globals_memo`, and calls ~20+ per-material `gl_uniform_1i`/`gl_uniform_1f` helpers plus `shadow_apply_mesh_uniforms()` and `rt_apply_mesh_uniforms()`.
- **Change**: Hoist the entire `BasicGlobalsKey` construction and lookup into `basic_material_begin_scene()` (once per program per scene instead of once per draw), skip redundant `gl_uniform_*` calls using a per-program dirty/last-material pointer fast path when `material` fields match the previous draw, and drop the redundant `glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh->geometry->ebo)` on VAO switch in `client/src/scene.c:568-571` (EBO binding is stored in the VAO in core profile).
- **Expected gain**: 4-8 ms CPU on `00_burg`/`10_kanji` (and 4-8 ms apparent `world` GPU span where the GPU is currently CPU-starved), 1.5-3 ms on `03_subzero`/`02_sandstorm`.
- **Risk**: Low. Pure state-caching refactor; verifiable via pixel-diff against headless captures.

### 2. Batch/instance static map cubes in `scene_render()` (`client/src/scene.c:556-625`)
- **Evidence**: `00_burg` (1,517 instances) and `10_kanji` (1,877 instances) issue >1,000 separate `glDrawElements` calls per frame for identical `g_cube_geometry` meshes, driving both Mesa CPU submission overhead and `world` GPU stretch. Going from 1,104 instances (`02_sandstorm`) to 1,877 (`10_kanji`, 1.70x) raises `world` CPU from 4.943 ms to 19.385 ms (3.92x).
- **Change**: Group visible opaque static map cubes sharing `(program, vao, texture, normal_texture)` into an instanced draw buffer (`glDrawElementsInstanced` with a per-instance SSBO/UBO or vertex attrib divisor holding `transform`, `color`, `uv_size`, `tex_transform`).
- **Expected gain**: 6-12 ms CPU and 3-6 ms GPU on `00_burg`/`10_kanji` (`rtMode=1` and `rtMode=2`); reduces draw calls by 5x-10x.
- **Risk**: Medium. Needs careful handling of `rt_bevel_faces`, per-object `paint`/`wear`, and `alpha_test` materials (keep non-standard materials on the existing path).

### 3. Skip/cache unchanged HTML UI `page` layout and paint (`client/src/html/`)
- **Evidence**: `page` takes 5.904-10.380 ms CPU (21.8%-39.7% of total CPU frame) and 0.841-2.131 ms GPU across all 8 runs, even while the page is static. On `02_sandstorm`, `page` is the #1 CPU cost in both modes.
- **Change**: Track DOM/style/animation dirtiness per frame and cache the rendered HTML UI texture in an offscreen FBO, compositing a single fullscreen quad when nothing changed.
- **Expected gain**: 4-8 ms CPU and 0.6-1.5 ms GPU across all 4 maps (especially noticeable on lower-geometry maps like `02_sandstorm` and `03_subzero`).
- **Risk**: Low-medium. Must invalidate cleanly on input events, active CSS animations, HUD/nametag updates, or viewport resize.

### 4. Quarter-res or checkerboard `rt_gi` + `rt_trace` optimization (`assets/shaders/rt_gi.frag`, `assets/shaders/rt_trace.frag`)
- **Evidence**: In `rtMode=2`, `rt` jumps to 7.482-21.630 ms GPU (45.4%-60.5% of GPU frame), with `gi` alone costing 7.386 ms on `00_burg` and 11.123 ms on `10_kanji` (24.1%-31.1% of total GPU frame). `trace` adds 4.611-8.827 ms GPU (15.0%-29.4%).
- **Change**: Trace `rt_gi` at half-of-RT resolution (0.25x viewport, i.e., 320x180 at 1280x720) with bilateral upsample in `rt_gi_denoise`, or alternate-frame checkerboard 50% of pixels using the existing velocity reprojection history. For `rt_trace`, test reducing BVH traversal stack depth / early-out threshold on Intel Iris Xe.
- **Expected gain**: 3-7 ms GPU on `00_burg`/`10_kanji` in `rtMode=2` (40%-60% cut to `gi` and `trace`). Minimal impact on `rtMode=1` except for `trace` (1-2 ms on `10_kanji`).
- **Risk**: Medium. Needs visual A/B verification for boiling/lag on fast camera turns and thin geometry.

### 5. Post-process `bloom` and `taa` bandwidth trim (`client/src/render_target.c`)
- **Evidence**: `post` costs 1.455-1.972 ms GPU across all runs: `taa` 0.658-0.795 ms, `bloom` 0.504-0.812 ms, `final` 0.266-0.408 ms. On `02_sandstorm rt1`, `post` is 15.3% of the GPU frame.
- **Change**: Drop `BLOOM_LEVELS` from 6 to 4 or start bloom downsample at 1/4 res instead of 1/2 res; evaluate bilinear 4-tap neighborhood clamp in `rt_taa.frag` vs current 5-tap.
- **Expected gain**: 0.3-0.6 ms GPU uniformly across all maps.
- **Risk**: Low. Slight bloom softness adjustment, easy to verify visually.
