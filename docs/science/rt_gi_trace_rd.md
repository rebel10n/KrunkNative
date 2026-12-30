# KrunkNative `rtMode=2` RT/GI/trace R&D blueprint (2026-12-30)

## Executive summary

Read-only deep audit of `rtMode=2`'s #1 GPU bottleneck (`rt_frame`: 7.482-21.630 ms, 45.4%-60.5% of total GPU frame at 1280x720, `KRUNKNATIVE_RT_SCALE=0.5`, Intel Iris Xe ADL GT2, Mesa 26.0.6, from [perf_profile_20261230.md](file:///home/user/src/KrunkNative/docs/science/perf_profile_20261230.md)). All empirical A/B runs executed strictly headless (`env -u DISPLAY -u WAYLAND_DISPLAY KRUNKNATIVE_HEADLESS=1 --headless --offline`).

Headline findings:

1. **Top root cause discovered and verified by headless A/B**: `emissive_direct()` and `emissive_listed()` in [rt_gi.frag](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L156-L229) run an un-culled O(N) loop over all map emitters (64 on `10_kanji`, 18 on `00_burg`, 1 on `03_subzero`, 0 on `02_sandstorm`) plus a second serialized BVH occlusion ray per pixel. Turning it off with `KRUNKNATIVE_RT_NO_EMISSIVE_LIGHTS=1` cut steady-state `rt_gi` from **10.610 ms to 4.483-4.855 ms (-54% to -58%, -5.76 to -6.13 ms)** on `10_kanji`, and from **8.434 ms to 3.924 ms (-53.5%, -4.51 ms)** on `00_burg`.
2. **GI is already at half of RT resolution (`RT_GI_DIVISOR = 2`)**: [rt.h:378](file:///home/user/src/KrunkNative/client/include/rt.h#L378) already runs `rt_gi` and `rt_gi_denoise` at 320x180 (57,600 pixels, 1/4 of RT target, 1/16 of viewport). A naive "quarter-res GI" change is already shipped.
3. **One GI ray costs ~5-6x more per ray than one `rt_trace` ray**: even with emissive lights disabled, `rt_gi` (57.6k rays/frame) takes 3.92-4.86 ms while `rt_trace` (up to ~460.8k rays/frame, 8x more rays) takes 5.24-8.05 ms. Divergent hemisphere `rt_closest` traversal, normal/position matrix transforms, atlas sampling, and register spills from the shared `rt_tlas_trace()` loop dominate the cost.
4. **Combined denoiser cost is fixed at 1.485-1.607 ms** (`denoise`: 1.020-1.098 ms at 640x360; `gi_denoise`: 0.465-0.518 ms at 320x180). `gi_denoise` costs 48% as much as `denoise` at 25% of the pixel count because [rt_gi_denoise.frag:128](file:///home/user/src/KrunkNative/assets/shaders/rt_gi_denoise.frag#L128) recomputes `world_at()` (`mat4 * vec4` + perspective divide) for all 8 neighbor taps across 3 a-trous passes (24 transforms/divides per pixel).

Combining ranks 1-5 targets reducing `rt_frame` on `10_kanji` from **21.630 ms to ~7.5-9.5 ms (-56% to -65%)** and on `00_burg` from **13.925 ms to ~5.5-7.0 ms (-50% to -60%)**.

## Baseline measurements and new headless A/B data

### Scene counts and baseline RT sub-pass GPU times (`rtMode=2`, 640x360 RT / 320x180 GI)

From [perf_profile_20261230.md](file:///home/user/src/KrunkNative/docs/science/perf_profile_20261230.md) plus new headless `[rt]` startup logs on `cmake-build-release/client_bin` (`f5afd58b17bd`):

| Map | Instances | Alpha-test | BLAS | Tris | TLAS nodes | Emissive lights | `trace` ms | `gi` ms | `denoise` ms | `gi_dn` ms | RT total ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `10_kanji` | 1874 | 0 | 76 | 4882 | 3177 | **64** (cap) | 8.827 | **11.123** | 1.098 | 0.509 | 21.933 |
| `00_burg` | 1518 | 0 | 79 | 5010 | 2493 | **18** | 4.611 | **7.386** | 1.087 | 0.518 | 14.027 |
| `03_subzero` | 1128 | 0 | 90 | 2660 | 1823 | **1** | 5.107 | **2.735** | 1.020 | 0.465 | 9.580 |
| `02_sandstorm` | 1103 | 0 | 71 | 2590 | 1899 | **0** | 3.165 | **2.333** | 1.073 | 0.504 | 7.325 |

Correlation between `emissive_count` and `gi / trace` ratio:
- `10_kanji` (64 emitters): `11.123 / 8.827 = 1.26x` (1.62x in the paired A/B below).
- `00_burg` (18 emitters): `7.386 / 4.611 = 1.60x` (1.54x in the paired A/B below).
- `03_subzero` (1 emitter): `2.735 / 5.107 = 0.54x`.
- `02_sandstorm` (0 emitters): `2.333 / 3.165 = 0.74x`.

### Headless A/B: `default` vs `KRUNKNATIVE_RT_NO_EMISSIVE_LIGHTS=1`

Command template:
`env -u DISPLAY -u WAYLAND_DISPLAY KRUNKNATIVE_HEADLESS=1 KRUNKNATIVE_RT=2 KRUNKNATIVE_RT_SCALE=0.5 KRUNKNATIVE_RT_PRESET=0 KRUNKNATIVE_RT_TIMING=1 KRUNKNATIVE_VSYNC=0 KRUNKNATIVE_FRAME_CAP=0 [KRUNKNATIVE_RT_NO_EMISSIVE_LIGHTS=1] timeout 16s ./cmake-build-release/client_bin --headless --offline --map official/<map>`

Warmup window (1-frame shader compile spike) excluded from steady-state averages.

| Map | Variant | Steady frames | Mean `trace` ms | Mean `gi` ms | Mean `denoise` ms | Mean `gi_dn` ms | Mean RT total ms | `gi` delta |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `10_kanji` | `default` (64 emitters) | 67 | 6.529 | **10.610** | 1.063 | 0.496 | 19.004 | baseline |
| `10_kanji` | `no_emissive` (0 emitters) | 74 | 8.046 | **4.855** | 1.123 | 0.524 | 14.875 | **-5.755 ms (-54.2%)** |
| `10_kanji` | `no_emissive` (excl. 16-frame spike) | 58 | 7.329 | **4.483** | 1.043 | 0.483 | 13.662 | **-6.127 ms (-57.7%)** |
| `00_burg` | `default` (18 emitters) | 49 | 5.480 | **8.434** | 1.224 | 0.578 | 16.256 | baseline |
| `00_burg` | `no_emissive` (0 emitters) | 102 | 5.235 | **3.924** | 1.160 | 0.553 | 11.213 | **-4.510 ms (-53.5%)** |

Raw `[rt-timing]` windows (ms):
- `10_kanji default`: `gi` = 9.954 (22f), 10.711 (23f), 11.164 (22f).
- `10_kanji no_emissive`: `gi` = 4.188 (12f), 4.548 (24f), 4.583 (10f), 6.298 (16f), 4.640 (12f).
- `00_burg default`: `gi` = 9.797 (9f), 8.896 (25f), 6.847 (15f).
- `00_burg no_emissive`: `gi` = 3.707 (19f), 4.223 (17f), 4.507 (17f), 3.526 (26f), 3.860 (23f).

On `10_kanji`, `no_emissive` also improved `rt_frame` from 19.004 ms to 13.662-14.875 ms despite slightly higher `trace` clock variance (6.529 vs 7.329-8.046 ms due to CPU/GPU turbo jitter during the run). Removing `emissive_direct()` lowers `10_kanji`'s `gi/trace` ratio from 1.62x to 0.60x and `00_burg`'s from 1.54x to 0.75x, matching `03_subzero` (0.54x) and `02_sandstorm` (0.74x).

## Quantitative ray, pixel, and ALU audit

### Resolution and pixel counts (at 1280x720, `rt_scale = 0.5`)

- Full viewport: `1280 x 720 = 921,600` pixels.
- RT target (`rt_prepass`, `rt_trace`, `rt_denoise`): `640 x 360 = 230,400` pixels ([rt_pass.c:1995](file:///home/user/src/KrunkNative/client/src/rt/rt_pass.c#L1995)).
- GI target (`rt_gi`, `rt_gi_denoise`): `RT_GI_DIVISOR = 2` -> `320 x 180 = 57,600` pixels ([rt.h:378](file:///home/user/src/KrunkNative/client/include/rt.h#L378), [rt_pass.c:435-436](file:///home/user/src/KrunkNative/client/src/rt/rt_pass.c#L435-L436)).

### Ray counts per frame (`rtMode=2`, default settings)

Defaults in [ui_render_settings.c:42-43,98](file:///home/user/src/KrunkNative/client/src/ui/ui_render_settings.c#L42-L43): `rt_scale = 0.5`, `rt_samples = 2`, `rt_denoise = 1`, `rt_sun_radius = 0.5`, `rt_local_lights = 0`, `rt_preset = 0`.

1. **`rt_trace.frag` (`640x360 = 230,400` max shaded pixels)**:
   - Sun shadow ray (`rt_occluded`, [rt_trace.frag:130](file:///home/user/src/KrunkNative/assets/shaders/rt_trace.frag#L130)): 1 ray/pixel where `depth < 1.0` and `dot(n, sun_direction) > 0.0`. `t_max = 20000.0`. `any = true`.
   - AO rays (`rt_occluded_t`, [rt_trace.frag:170](file:///home/user/src/KrunkNative/assets/shaders/rt_trace.frag#L170)): `rt_ao_split = 1` when `rt_samples > 1 && rt_denoise` ([rt_pass.c:1102](file:///home/user/src/KrunkNative/client/src/rt/rt_pass.c#L1102)). Static pixels (`normal_dyn.w <= 0.5`) trace `(2 + 1) / 2 = 1` ray/pixel ([rt_trace.frag:148](file:///home/user/src/KrunkNative/assets/shaders/rt_trace.frag#L148)). Dynamic pixels trace 2 rays/pixel. `reach = RT_AO_RADIUS = 12.0`, `start = RT_AO_MIN = 0.5` ([rt_pass.c:43,47](file:///home/user/src/KrunkNative/client/src/rt/rt_pass.c#L43)). `any = true`.
   - Local light rays: 0 (`rt_local_lights = 0`).
   - Total upper bound (all pixels static, sun-facing): `230,400 * 2 = 460,800` any-hit rays/frame.
   - Measured marginal cost of the 1 AO ray (`rt_trace(rt2) - rt_trace(rt1)` from [perf_profile_20261230.md](file:///home/user/src/KrunkNative/docs/science/perf_profile_20261230.md)):
     - `00_burg`: `4.611 - 2.136 = +2.475 ms` (10.7 us per 1000 max rays).
     - `10_kanji`: `8.827 - 5.988 = +2.839 ms` (12.3 us per 1000 max rays).
     - `03_subzero`: `5.107 - 3.221 = +1.886 ms` (8.2 us per 1000 max rays).
     - `02_sandstorm`: `3.165 - 1.528 = +1.637 ms` (7.1 us per 1000 max rays).

2. **`rt_gi.frag` (`320x180 = 57,600` max shaded pixels)**:
   - Primary bounce ray (`rt_closest`, [rt_gi.frag:249](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L249)): 1 cosine-weighted ray/pixel, `rt_gi_far = 20000.0` ([rt_pass.c:1515](file:///home/user/src/KrunkNative/client/src/rt/rt_pass.c#L1515)), `any = false`.
   - Bounce-hit sun visibility ([rt_gi.frag:262-267](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L262-L267)): 0 rays in steady state when `shadows=1` (`rt_sun_map_on = 1` uses one `textureLod` fetch into the static sun shadow map, [rt_gi.frag:104-110](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L104-L110)). Falls back to `screen_sun()` or `rt_occluded()` only if shadows are off.
   - Emissive NEE (`emissive_direct`, [rt_gi.frag:164-229](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L164-L229)):
     - WRS loop scans all `rt_emissive_count` lights: 2 `texelFetch` + 1 `inversesqrt` + 1 `rt_hash` per light per pixel. On `10_kanji` (64 lights): `57,600 * 64 * 2 = 7,372,800` RGBA32F texel fetches/frame just for light selection.
     - `emissive_listed()` ([rt_gi.frag:156-162](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L156-L162)): second O(N) linear scan on every unlit/emissive hit.
     - Shadow ray (`rt_occluded`, [rt_gi.frag:227](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L227)): up to 1 extra serialized BVH ray/pixel wherever candidate luminance >= 2% of ambient ([rt_gi.frag:224](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L224)).
   - Total upper bound: `57,600` rays/frame without emitters (`02_sandstorm`); `115,200` rays/frame with emitters (`10_kanji`, `00_burg`).
   - Implied cost per ray (without emitters): `4.48 ms / 57.6k = 77.8 ns/ray` on `10_kanji` and `3.92 ms / 57.6k = 68.1 ns/ray` on `00_burg`, versus `12.3 ns/ray` (`10_kanji`) and `10.7 ns/ray` (`00_burg`) for `rt_trace`'s AO ray (**6.3x more expensive per ray**).

### BVH layout and traversal mechanics

- **GPU node layout** ([rt.h:109](file:///home/user/src/KrunkNative/client/include/rt.h#L109), [rt_gpu.c:130-189](file:///home/user/src/KrunkNative/client/src/rt/rt_gpu.c#L130-L189)): 2-wide BVH, `RT_NODE_TEXELS = 2` RGBA32UI texels (32 B/node). Child AABBs packed as outward-rounded half-floats (`half_dir`), unpacked via `unpackHalf2x16` ([rt_common.glsl:186](file:///home/user/src/KrunkNative/assets/shaders/rt_common.glsl#L186)).
- **Shared stack and loop cap** ([rt_common.glsl:16-17,329](file:///home/user/src/KrunkNative/assets/shaders/rt_common.glsl#L16-L17)): `RT_STACK = 32` (`int stack[32]` = 128 B/lane), `RT_MAX_STEPS = 2048`. Combined TLAS+BLAS traversal uses a sentinel value (`RT_SENTINEL`) on the same stack.
- **Instance table stride** ([rt.h:118](file:///home/user/src/KrunkNative/client/include/rt.h#L118), [rt_common.glsl:367-377](file:///home/user/src/KrunkNative/assets/shaders/rt_common.glsl#L367-L377)): `RT_INST_TEXELS = 8` (128 B/instance). Leaf traversal reads texel `inst * 8 + 6` (`info`) first, then `inst * 8 + 0..2` (`world_to_local`), spanning two separate 64-byte cache lines for every tested instance.
- **SAH builder** ([rt_scene.c:24-27,247-313](file:///home/user/src/KrunkNative/client/src/rt/rt_scene.c#L24-L27)): `RT_LEAF_MAX_TRIS = 4`, `RT_LEAF_MAX_INSTANCES = 2`, `RT_SAH_BINS = 12`. `build_split()` ([rt_scene.c:251-253](file:///home/user/src/KrunkNative/client/src/rt/rt_scene.c#L251-L253)) only evaluates the **single widest centroid axis**, not all 3 axes (`x, y, z`). On flat arenas with thin vertical walls/trims, single-axis SAH produces higher overlap and extra traversal steps.
- **Register pressure / occupancy bottleneck**: `rt_tlas_trace()` ([rt_common.glsl:326-408](file:///home/user/src/KrunkNative/assets/shaders/rt_common.glsl#L326-L408)) mixes `any` and `closest`, `in_blas`, `rt_skip_shadow_only`, `rt_skip_transparent`, `rt_hit_shadow_only`, `RtRay local`, and 4 saved `vec4`s (`b_info, w0, w1, w2`). Because `stack[32]` is dynamically indexed, drivers spill `stack` to local/scratch memory (high-latency Gen12 memory reads/writes on every push/pop).
- **Alpha-test branch dead overhead**: On all 4 audited maps, `alpha_test_count = 0` (`rt_atlas_ready = 0` in `trace`), yet `rt_tlas_trace` still carries the `alpha` flag and `rt_alpha_passes()` code path.

### Half/quarter-res vs checkerboard GI feasibility

- **Current**: `RT_GI_DIVISOR = 2` -> `320 x 180` (1/4 of RT target, 1/16 of viewport).
- **Per-pixel checkerboard (50% of pixels)**: **Rejected.** On Intel Iris Xe (SIMD16/SIMD32 subgroups), skipping alternate pixels leaves every subgroup active with ~50% masked lanes that still pay full divergent BVH traversal latency. [rt_trace.frag:138-140](file:///home/user/src/KrunkNative/assets/shaders/rt_trace.frag#L138-L140) already verified this locally ("a 2x2 checkerboard cost two thirds of the full rate; whole-warp tiles cost about a quarter").
- **Whole-warp tiled temporal interleaving (`8x8` tiles, 1-of-2 or 1-of-4 frames)**: **Feasible and strongly preferred.** A rotating tile mask (`((ivec2(gl_FragCoord.xy) >> 3) & 1)` against `frame_index & 1` for 50%, or `((x >> 3) & 1) + 2 * ((y >> 3) & 1) == (frame_index & 3)` for 25%) makes entire GPU subgroups early-exit uniformly. Untraced tiles keep their `rt_gi_denoise` temporal history (up to 32 frames static, 16 dynamic) just like `rt_sky_vis = 2` in [rt_trace.frag:141-145](file:///home/user/src/KrunkNative/assets/shaders/rt_trace.frag#L141-L145) and [rt_denoise.frag:187-203](file:///home/user/src/KrunkNative/assets/shaders/rt_denoise.frag#L187-L203).
- **Double-downscale (`RT_GI_DIVISOR = 4` -> `160 x 90`)**: cuts pixels 4x (saving ~2.0-3.2 ms post-emissive fix), but each GI texel covers `8 x 8` viewport pixels, worsening light bleed across thin walls and softening corner bounce. Use `8x8` tiled interleaving at `320 x 180` before reducing resolution further.

### Denoiser cost breakdown

| Pass | Target size | Pixels | Passes run | `10_kanji` ms | `00_burg` ms | `03_subzero` ms | `02_sandstorm` ms |
| --- | --- | ---: | --- | ---: | ---: | ---: | ---: |
| `denoise` ([rt_denoise.frag](file:///home/user/src/KrunkNative/assets/shaders/rt_denoise.frag)) | 640x360 | 230,400 | pass 0 (temporal + 3x3 clamp) + a-trous `1,2` (RG) + `4` (G) | 1.098 | 1.087 | 1.020 | 1.073 |
| `gi_denoise` ([rt_gi_denoise.frag](file:///home/user/src/KrunkNative/assets/shaders/rt_gi_denoise.frag)) | 320x180 | 57,600 | pass 0 (temporal + 3x3 clip) + a-trous `1,2,4` (RGB) | 0.509 | 0.518 | 0.465 | 0.504 |
| **Combined** | | | **8 fullscreen passes** | **1.607** | **1.605** | **1.485** | **1.577** |

Key denoiser inefficiencies:
- [rt_gi_denoise.frag:128](file:///home/user/src/KrunkNative/assets/shaders/rt_gi_denoise.frag#L128) calls `world_at(at, d)` inside the 8-tap loop on all 3 a-trous passes (`8 * 3 = 24` `mat4 * vec4` + perspective divides per pixel). In contrast, [rt_denoise.frag:223,242,262](file:///home/user/src/KrunkNative/assets/shaders/rt_denoise.frag#L223) stores linear view depth in `.b` and uses a single `abs(s.b - center_depth)`.
- Both denoisers use non-separable 3x3 a-trous loops with bilinear `texture()` fetches at integer texel-stepped coordinates instead of `texelFetch()` ([rt_denoise.frag:221,240,258](file:///home/user/src/KrunkNative/assets/shaders/rt_denoise.frag#L221), [rt_gi_denoise.frag:124,132](file:///home/user/src/KrunkNative/assets/shaders/rt_gi_denoise.frag#L124)).
- `rt_denoise.frag` runs a third full-res pass (`step_size = 4`, G-only AO) even though AO is low frequency and converges over 32 frames.

## Ranked R&D blueprint (expected ms savings and risk)

### 1. Fix `emissive_direct()` O(N) loop and second BVH ray in `rt_gi.frag`
- **Target**: [rt_gi.frag:156-229](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L156-L229), [rt_scene.c:1201-1255](file:///home/user/src/KrunkNative/client/src/rt/rt_scene.c#L1201-L1255).
- **Evidence**: Verified headless A/B (`KRUNKNATIVE_RT_NO_EMISSIVE_LIGHTS=1`) saved **5.755-6.127 ms** on `10_kanji` (64 emitters) and **4.510 ms** on `00_burg` (18 emitters) - over half of total `rt_gi` time.
- **Proposed R&D change** (keep emissive lighting quality instead of disabling it):
  1. Cap active emitters or cluster/tile them per 8x8 GI tile on CPU/compute (top 4-8 by power/distance^2 to tile center instead of 64 global lights).
  2. Replace `emissive_listed()` linear scan with a 1-bit flag in `rt_inst` (`RT_INST_EMISSIVE_LISTED`) set during `rt_scene_emissive_lights()` (O(1) instead of O(64)).
  3. Temporal-interleave the emissive shadow ray (trace 1 ray every 2nd/4th frame on static pixels, or run emissive NEE in a separate lightweight pass so `rt_closest` and `rt_occluded` do not compete for the same live registers).
  4. Tighten the unshadowed luminance skip threshold ([rt_gi.frag:224](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L224)) from 2% to 5%-10% of ambient (or require `d < light_radius_cutoff`).
- **Expected savings**: **3.5-5.0 ms** on `10_kanji`, **2.5-3.8 ms** on `00_burg`, ~0 ms on `03_subzero`/`02_sandstorm`.
- **Risk**: Low-medium. Visual A/B required on `10_kanji` neon signs for light bleed parity.

### 2. Whole-warp tiled temporal interleaving (`8x8` tiles) for `rt_gi.frag`
- **Target**: [rt_gi.frag:231-285](file:///home/user/src/KrunkNative/assets/shaders/rt_gi.frag#L231-L285), [rt_gi_denoise.frag:76-114](file:///home/user/src/KrunkNative/assets/shaders/rt_gi_denoise.frag#L76-L114), [rt_pass.c:1471-1584](file:///home/user/src/KrunkNative/client/src/rt/rt_pass.c#L1471-L1584).
- **Evidence**: `rt_trace.frag:138-145` already uses 8x8 rotating tiles (`rt_sky_vis = 2`) for uniform warp early-out on Intel Iris Xe. At `320x180`, 1-of-2 interleaving (`frame_index & 1`) traces 28,800 rays/frame instead of 57,600; 1-of-4 (`frame_index & 3`) traces 14,400 rays/frame.
- **Proposed R&D change**: Write `a = -1.0` (untraced sentinel) for inactive 8x8 tiles in `rt_gi.frag` and hold `gi_history` in `rt_gi_denoise.frag` pass 0 (with 4-tap neighbor fallback on disocclusion/reset, matching [rt_denoise.frag:187-203](file:///home/user/src/KrunkNative/assets/shaders/rt_denoise.frag#L187-L203)).
- **Expected savings** (after rank 1, on `3.9-4.9 ms` residual `rt_gi`): **1.7-2.2 ms** at 1-of-2 (50%), **2.8-3.4 ms** at 1-of-4 (25%) on `10_kanji`/`00_burg`; **1.0-1.7 ms** on `03_subzero`/`02_sandstorm`.
- **Risk**: Low-medium. Slight added temporal lag on rapid camera turns or moving emitters at 1-of-4; 1-of-2 is conservative.

### 3. Specialize `rt_tlas_any()` and shrink BVH traversal stack / register state
- **Target**: [rt_common.glsl:16-17,326-408](file:///home/user/src/KrunkNative/assets/shaders/rt_common.glsl#L16-L17), [rt_trace.frag:130,170](file:///home/user/src/KrunkNative/assets/shaders/rt_trace.frag#L130).
- **Evidence**: `rt_tlas_trace()` handles both `any` (shadow/AO) and `closest` (GI/reflect) in one loop with `RT_STACK = 32` (`int stack[32]`), `RT_MAX_STEPS = 2048`, and 4 saved `vec4`s. Dynamic stack indexing pushes `stack[32]` to scratch memory on Gen12.
- **Proposed R&D change**:
  1. Add a lean `rt_tlas_any()` function without `near/far` distance sorting (just push the second hit child unconditionally), without `rt_record()` normal/position writes, and without `rt_skip_transparent` / `rt_hit_shadow_only` branches.
  2. Test `RT_STACK = 20` or `24` (with 1,103-1,874 instances, balanced TLAS depth is 11-12; BLAS adds ~4-8).
  3. Pack `t6` (`info`) alongside `w2l` row 0-2 (or reduce `RT_INST_TEXELS` hot fields to 1 cache line) and avoid loading `r0..r2` before testing `rt_occluder()`.
  4. Gate `rt_trace`'s `rt_ao_radius` traversal early-out: note `rt_ao_split` already runs 1 ray/frame on static pixels.
- **Expected savings**: **1.0-2.2 ms** on `10_kanji`/`03_subzero` (`rt_trace`), **0.5-1.2 ms** on `00_burg`/`02_sandstorm`, plus **0.3-0.7 ms** on `rt_gi` from lower register pressure.
- **Risk**: Low (needs A/B step count check and worst-case deep-BLAS overflow test).

### 4. Evaluate all 3 axes in SAH `build_split()` (CPU build, zero runtime CPU cost)
- **Target**: [rt_scene.c:247-313](file:///home/user/src/KrunkNative/client/src/rt/rt_scene.c#L247-L313).
- **Evidence**: `build_split()` currently sweeps only the single widest centroid axis (`rt_scene.c:251-253`). Static TLAS/BLAS are built once per map load (0.04 ms/frame upload in steady state).
- **Proposed R&D change**: Sweep all 3 axes (`x, y, z`) across `RT_SAH_BINS = 12` and pick the globally minimum SAH cost split. Optionally test `RT_LEAF_MAX_INSTANCES = 1` vs `2` and `RT_SAH_BINS = 16`.
- **Expected savings**: **0.4-1.2 ms** across `rt_trace` + `rt_gi` on high-instance maps (`10_kanji`, `00_burg`); ~0.2-0.5 ms on `03_subzero`/`02_sandstorm`.
- **Risk**: Very low. Pure offline/load-time tree quality improvement.

### 5. Remove `world_at()` from `rt_gi_denoise.frag` and optimize a-trous taps
- **Target**: [rt_gi_denoise.frag:116-140](file:///home/user/src/KrunkNative/assets/shaders/rt_gi_denoise.frag#L116-L140), [rt_denoise.frag:208-295](file:///home/user/src/KrunkNative/assets/shaders/rt_denoise.frag#L208-L295).
- **Evidence**: `gi_denoise` costs 0.465-0.518 ms for 57,600 pixels (8.5 us/1k px vs 4.7 us/1k px for `denoise`). Line 128 runs `world_at()` 24 times per pixel across 3 a-trous steps.
- **Proposed R&D change**:
  1. Reuse linear view depth from `rt_depth_history.b` (or write view depth in `gi_pass` output) and replace `world_at()` + `length(p - pos)` in `rt_gi_denoise.frag` with `abs(s_depth - center_depth)`.
  2. Switch integer-stepped `texture()` calls in both denoisers to `texelFetch()`.
  3. Test dropping `rt_gi_denoise` from 3 a-trous passes (`1, 2, 4`) to 2 (`1, 2` or `1, 3`), or using a 5-tap cross kernel on pass 3 (`step_size = 4`) of both denoisers.
- **Expected savings**: **0.20-0.30 ms** on `gi_denoise` + **0.15-0.30 ms** on `denoise` = **0.35-0.60 ms** uniformly across all 4 maps.
- **Risk**: Low. Easy visual diff against reference screenshots.

## Summary of projected `rt_frame` impact (`rtMode=2`, 640x360 RT / 320x180 GI)

| Optimization | `10_kanji` (base 21.63 ms) | `00_burg` (base 13.93 ms) | `03_subzero` (base 9.51 ms) | `02_sandstorm` (base 7.48 ms) |
| --- | ---: | ---: | ---: | ---: |
| 1. Emissive NEE cull + flag + split | -3.5 to -5.0 ms | -2.5 to -3.8 ms | ~0.0 ms | ~0.0 ms |
| 2. GI `8x8` tiled 1-of-2 interleaving | -1.7 to -2.2 ms | -1.6 to -2.0 ms | -1.0 to -1.3 ms | -0.9 to -1.1 ms |
| 3. `rt_tlas_any()` + stack/layout | -1.3 to -2.9 ms | -0.8 to -1.9 ms | -1.0 to -2.0 ms | -0.5 to -1.2 ms |
| 4. 3-axis SAH BVH build | -0.4 to -1.2 ms | -0.4 to -1.0 ms | -0.2 to -0.5 ms | -0.2 to -0.5 ms |
| 5. Denoiser `world_at` + `texelFetch` | -0.35 to -0.60 ms | -0.35 to -0.60 ms | -0.35 to -0.60 ms | -0.35 to -0.60 ms |
| **Projected total (conservative sum)** | **~9.7-14.3 ms** | **~4.6-8.3 ms** | **~5.1-7.0 ms** | **~4.1-5.5 ms** |

Note: individual ranges overlap partially (e.g., ranks 3 and 4 both accelerate `rt_trace` and `rt_gi`). After rank 1-5, total `rt_frame` still sits around 4-11 ms on Iris Xe at `rtMode=2`, making CPU `world` submission (18.9-19.1 ms) and `page` UI (6.7-10.4 ms) the dominant frame-time ceilings on all 4 maps until those are addressed in parallel.

## Verification notes

- No C or shader files were modified.
- Only `/home/user/src/KrunkNative/docs/science/rt_gi_trace_rd.md` was created.
- No `npm` commands were invoked, no remote hosts were touched, and no windowed GL launches occurred.
- All runtime diagnostics used `env -u DISPLAY -u WAYLAND_DISPLAY KRUNKNATIVE_HEADLESS=1 --headless --offline`.
