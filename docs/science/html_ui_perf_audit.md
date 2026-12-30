# HTML UI (`page`) CPU performance audit (2026-12-30)

## Summary

Deep CPU and display-list audit of the #2 CPU bottleneck in `docs/science/perf_profile_20261230.md` (`page`: 5.904 to 10.380 ms CPU, 21.8% to 39.7% of total CPU frame; 0.841 to 2.131 ms GPU). All profiling runs executed strictly headless (`DISPLAY` and `WAYLAND_DISPLAY` unset, `KRUNKNATIVE_HEADLESS=1`, `--headless --offline`, `KRUNKNATIVE_RT_MODE=1`, `KRUNKNATIVE_RT_SCALE=0.5`, `KRUNKNATIVE_RT_PRESET=0`, `KRUNKNATIVE_VSYNC=0`, `KRUNKNATIVE_FRAME_CAP=0`) using `cmake-build-release/client_bin` built at commit `e61ee698d408` on Intel Alder Lake Iris Xe Graphics (Mesa 26.0.6, GL 4.6 Core Profile, 1280x720 pbuffer) with `KRUNKNATIVE_HTML_PROFILE=1`, `KRUNKNATIVE_GPU_TIMING=1`, and `KRUNKNATIVE_HTML_DUMP_DL=1`.

Headline findings:

1. **Continuous `font-size` animation forces full `layout_run` + `paint_build` on 92% to 100% of frames**: `ui/css/main.css:2069-2085` defines `@keyframes grow` animating `#instructions` from `font-size: 44px; opacity: 0.3` to `font-size: 36px` infinitely. On every animation tick (60 Hz), `anim_dirty_cb()` (`client/src/html/engine/engine.c:1375-1388`) writes a new fractional `font-size`, triggering `LAYOUT_RESTYLE_LAYOUT` -> `g->need_layout = 1` -> `layout_run()` -> unconditional `g->need_paint = 1` (`engine.c:1606`). Result: 82 to 83 layouts per 85 to 89 frames on `02_sandstorm` and 40/35 to 75/69 on `00_burg`, with 0 box-tree rebuilds in 5 of 6 steady-state `00_burg` windows.
2. **Fractional `font-size` animation thrashes the glyph atlas and triggers synchronous GL uploads + double paint passes**: `text_glyph_quad()` (`client/src/html/engine/text.c:1433-1505`) quantizes glyph cache keys at 1/64 px (`lroundf(device_size * 64.0f)`). Animating `font-size` continuously across ~8 CSS px (~4.6 device px at 0.579 UI scale) produces hundreds of distinct glyph sizes across 4 subpixel phases, missing `atlas_find()` every frame, calling `FT_Load_Glyph()` + `FT_Render_Glyph()`, 4 synchronous `glGetIntegerv()` queries, and `glTexSubImage2D()` per glyph (`text.c:1495-1505`). When the 2048x2048 atlas reaches `TEXT_ATLAS_REBUILD_FILL` (0.9, `text.c:53`), `atlas_reset()` increments `ts->generation` (`text.c:1349`), which calls `paint_invalidate_all(ctx)` (`paint.c:3004-3009`) and forces `paint_build()` to record the entire display list twice in one frame (`paint.c:3050-3056`).
3. **`submit` (`glb_submit`) dominates `page` CPU time (56% to 68%) via per-batch `glBufferData()` churn**: For only 241 to 253 display-list items and 68 to 77 draw calls, `submit` consumes 3.992 to 4.200 ms avg on `02_sandstorm` and 2.842 to 8.664 ms avg on `00_burg` (while GPU `page` time is only 0.847 to 2.026 ms). `flush()` (`client/src/html/engine/gl_backend.c:334-337`) calls `glBufferData()` twice per batch (VBO + IBO = 136 to 154 buffer allocations/copies per frame). `glb_begin()` (`gl_backend.c:2419-2422`) adds 4 synchronous GL state queries every frame.
4. **Heavy `TEXT_SHADOW` emission inside a tiny display list**: A 241-item display list on `02_sandstorm` contains 63 `TEXT_SHADOW` items (26% of all items) and 59 `GLYPHS` items (24%). Each zero-blur shadow layer (`ui/css/main.css:442-475, 885, 1062` multi-layer outlines) invokes `run_quads()` separately in `paint.c:1424-1432` (122 `run_quads()` calls per paint), multiplying vertex/index upload volume.
5. **No offscreen FBO cache for static or unchanged UI frames**: `html_ui_backend_render()` (`engine.c:2893-2905`) runs `glb_begin()` / `glb_submit()` / `glb_end()` unconditionally every frame, even when `!g->need_paint && !g->need_layout`.

## Measured stage breakdown (`KRUNKNATIVE_HTML_PROFILE=1`)

All values are steady-state 2.0 s windows after warmup/map load. Format: `avg/max ms (call count)`.

### `02_sandstorm` (`rtMode=1`, 1280x720)

| Window | Frames (fps) | GPU `page` (ms) | CPU `page` (ms) | `restyle` (cascade / post) | `layout` (rebuilds) | `paint` | `submit` | DL items / draws |
| --- | ---: | ---: | ---: | --- | --- | --- | --- | --- |
| W1 | 85 (42.2) | 0.989 | 6.287 | 0.963/12.581 (23, 23 elems) (0.166 / 0.797) | 0.425/3.858 (83, 3 reb) | 2.448/16.637 (75) | 3.992/20.498 (85) | 253 / 77 |
| W2 | 89 (43.9) | 0.847 | 5.662 | 0.577/2.488 (12, 12 elems) (0.170 / 0.406) | 0.550/5.743 (82, 1 reb) | 2.906/21.002 (82) | 4.200/21.416 (89) | 241 / 68 |

### `00_burg` (`rtMode=1`, 1280x720)

| Window | Frames (fps) | GPU `page` (ms) | CPU `page` (ms) | `restyle` (cascade / post) | `layout` (rebuilds) | `paint` | `submit` | DL items / draws |
| --- | ---: | ---: | ---: | --- | --- | --- | --- | --- |
| W1 | 48 (23.7) | 1.587 | 8.228 | 0.833/7.216 (20, 20 elems) (0.567 / 0.266) | 1.035/8.556 (53, 0 reb) | 3.134/33.464 (48) | 3.432/15.825 (48) | 253 / 77 |
| W2 | 68 (33.4) | 1.522 | 6.239 | 0.517/2.463 (21, 21 elems) (0.269 / 0.247) | 1.060/7.040 (69, 0 reb) | 2.103/7.367 (68) | 2.842/9.684 (68) | 253 / 77 |
| W3 | 66 (32.6) | 1.605 | 5.284 | 0.486/2.030 (20, 20 elems) (0.164 / 0.322) | 0.541/4.709 (71, 0 reb) | 1.942/8.736 (66) | 3.970/18.083 (66) | 253 / 77 |
| W4 | 69 (34.1) | 1.720 | 6.367 | 0.636/2.839 (20, 20 elems) (0.319 / 0.317) | 0.497/4.351 (75, 0 reb) | 1.685/7.654 (69) | 4.173/22.848 (69) | 253 / 77 |
| W5 | 71 (35.3) | 1.912 | 11.592 | 0.815/2.826 (20, 20 elems) (0.291 / 0.524) | 0.450/3.118 (71, 0 reb) | 1.724/6.979 (70) | 4.229/14.593 (71) | 253 / 77 |
| W6 | 35 (17.4) | 1.848 | 14.571 | 1.713/6.688 (21, 21 elems) (0.331 / 1.382) | 0.440/3.568 (40, 0 reb) | 4.524/19.798 (35) | 8.664/29.874 (35) | 253 / 77 |
| W7 | 41 (20.1) | 1.430 | 15.473 | 1.428/3.773 (8, 8 elems) (0.993 / 0.435) | 0.551/3.246 (41, 1 reb) | 2.821/24.364 (41) | 8.099/45.067 (41) | 241 / 68 |

Stage share of `page` CPU time (amortized per frame on `02_sandstorm` W1/W2):

- `submit`: 3.992 to 4.200 ms (**60% to 74%** of `html_engine` time)
- `paint`: 2.160 to 2.677 ms (**32% to 44%**)
- `layout`: 0.415 to 0.507 ms (**6% to 8%**)
- `restyle`: 0.078 to 0.260 ms (**1% to 4%**)

## Display-list composition (`KRUNKNATIVE_HTML_DUMP_DL=1`)

From the last of 141 display lists dumped during a 20 s `02_sandstorm` run (241 items total):

| Op | Count | % of items | Notes |
| --- | ---: | ---: | --- |
| `TEXT_SHADOW` | 63 | 26.1% | Zero-blur multi-layer outline shadows (`paint.c:1424-1432`) |
| `GLYPHS` | 59 | 24.5% | Batched against glyph atlas (`tex 4`) |
| `PUSH_TRANSFORM` / `POP_TRANSFORM` | 33 / 33 | 27.4% | Nested UI scaling and positioning |
| `RECT` | 14 | 5.8% | Solid fills |
| `RRECT` | 12 | 5.0% | Rounded fills |
| `BORDER` | 11 | 4.6% | Element borders |
| `PUSH_CLIP_RECT` / `PUSH_CLIP_RRECT` / `POP_CLIP` | 4 / 1 / 5 | 4.1% | Clips |
| `IMAGE` | 4 | 1.7% | Note: item 163 had `tex 0` (64x64 placeholder) |
| `GRADIENT` | 2 | 0.8% | Gradient LUT quads |

Diffing two consecutive dumped display lists (`blocks[-2]` vs `blocks[-1]`):

```
diff @55:
  A: 54 PUSH_TRANSFORM [1.000 0.000 0.000 1.000 -173.4 -25.0]
  B: 54 PUSH_TRANSFORM [1.000 0.000 0.000 1.000 -173.9 -25.0]
diff @56:
  A: 55 GLYPHS n 11 rgba(255,255,255,203) q0 -0.7,-5.7 27.6x46.6 tex 4
  B: 55 GLYPHS n 11 rgba(255,255,255,201) q0 -0.2,-5.7 27.6x46.6 tex 4
```

Only those 11 glyphs (`#instructions`, "CLICK TO PLAY") changed between frames (`alpha 203 -> 201`, horizontal shift `-173.4 -> -173.9` from `font-size` pulsing).

## Root-cause call chain

1. `ui/css/main.css:2069-2085`: `@keyframes grow` animates `font-size` from `44px` to `36px` continuously (`animation: grow 0.8s infinite alternate`).
2. `client/src/html/engine/engine.c:1375-1388`: `anim_dirty_cb()` applies the interpolated `font-size` directly and calls `restyle_to_layout()`, bypassing `engine_flush_style()`.
3. `client/src/html/engine/engine.c:1294-1297`: `account_layout_change()` sees `LAYOUT_RESTYLE_LAYOUT` and sets `g->need_layout = 1`.
4. `client/src/html/engine/engine.c:1585-1606`: `engine_flush_layout()` calls `layout_run()` and unconditionally sets `g->need_paint = 1`.
5. `client/src/html/engine/paint.c:3021-3056`: `paint_build_once()` runs `dirty_walk()` over the full box tree, invalidates the root stacking context hash, and calls `flatten_context()`.
6. `client/src/html/engine/paint.c:1407-1432`: `run_quads()` calls `text_glyph_quad()` for every glyph and again for every zero-blur `TEXT_SHADOW` layer.
7. `client/src/html/engine/text.c:1433-1505`: `size64 = lroundf(device_size * 64.0f)` causes cache misses on every fractional animated font size, triggering FreeType rasterization + 4 `glGetIntegerv()` calls + `glTexSubImage2D()` per glyph, and periodic `atlas_reset()` (`ts->generation++`, `text.c:1349`) which triggers `paint_invalidate_all()` (`paint.c:3004-3009`) and a full double paint pass (`paint.c:3053-3054`).
8. `client/src/html/engine/gl_backend.c:320-368`: `flush()` calls `glBufferData()` twice per batch (VBO + IBO = 136 to 154 allocations/copies per frame for 68 to 77 draws), driving 2.8 to 8.7 ms of Mesa CPU driver overhead.

## Ranked implementation blueprint

### 1. Replace per-batch `glBufferData()` with a streaming ring VBO/IBO (`client/src/html/engine/gl_backend.c:320-368`)
- **Change**: Allocate a persistent ring-buffered (or `glMapBufferRange` with `GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT`, wrapping with `GL_MAP_INVALIDATE_BUFFER_BIT`) VBO and IBO for all batches in a frame, instead of calling `glBufferData()` twice per `flush()`. Record `first_index` / `base_vertex` in `glDrawElementsBaseVertex` (or pre-offset indices) to cut 136 to 154 buffer allocations per frame down to 0 to 1 per frame on Intel Mesa.
- **Note**: The comment at `gl_backend.c:329-333` notes `glBufferData` was chosen for NVIDIA when reusing a single non-unsynchronized buffer with `glBufferSubData`. A multi-frame ring buffer (or persistent-mapped buffer on GL 4.4+) avoids both NVIDIA pipeline stalls and Mesa per-batch alloc/copy overhead. Gate with a runtime cap or `GL_ARB_buffer_storage` check so NVIDIA keeps zero stalls.
- **Expected gain**: 2.0 to 4.5 ms CPU per frame on `02_sandstorm` and `00_burg` (50% to 70% cut to `submit`), even while the display list is actively changing.
- **Risk**: Low. Keep GL state restoration in `glb_end()` identical.

### 2. Stop `#instructions` from animating `font-size` (`ui/css/main.css:2069-2085`)
- **Change**: Replace `font-size: 44px` inside `@keyframes grow` with `transform: translate(-50%, -50%) scale(1.222)` (matching `44 / 36`), keeping `opacity: 0.3`.
- **Expected gain**: Eliminates continuous `LAYOUT_RESTYLE_LAYOUT`, eliminates continuous FreeType glyph rasterization and `glTexSubImage2D` uploads, eliminates `atlas_reset()` double-paint spikes (16.6 to 33.5 ms max), and cuts `layout` + `paint` on idle menu frames by **1.5 to 3.5 ms CPU avg** (and 10 to 30 ms p99 spikes).
- **Risk**: Low. Visually identical pulsing text; verify with a screenshot diff.

### 3. Quantize glyph atlas cache keys or skip atlas rebuild on animated sizes (`client/src/html/engine/text.c:1433-1436, 1495-1505`)
- **Change**:
  - Snap `size64` to coarser buckets when above a threshold (e.g., quarter-pixel `roundf(device_size * 4.0f) * 16` or half-pixel), or quantize animated font sizes to 0.5 px in `text_glyph_quad()` while scaling the emitted quad geometry to the exact `device_size`.
  - Remove the 4 per-glyph `glGetIntegerv()` calls at `text.c:1495-1499` by tracking active texture / binding / unpack state or batching dirty glyph uploads once per `paint_build()` instead of once per glyph.
- **Expected gain**: Prevents future glyph-atlas thrash from any other CSS `font-size` animation (kill popups, timers, toast banners) and cuts per-new-glyph upload stalls.
- **Risk**: Low-medium. Slight sub-pixel softness difference only during active `font-size` animations; static text unchanged.

### 4. Offscreen FBO cache for unchanged page frames (`client/src/html/engine/engine.c:2861-2905`)
- **Change**: Maintain a `fb_w x fb_h` premultiplied RGBA8 offscreen FBO in `Engine` (or `GlBackend`). When `g->need_paint == 0`, `g->need_layout == 0`, no animated GIF advanced (`image_cache_frame`), no `<video>` is playing, and no external `<canvas>` (`engine_canvas_gl`) is visible, skip `glb_submit(&g->dl)` entirely and composite the cached FBO as a single fullscreen quad (1 draw call, 0 `glBufferData()`).
- **Invalidation**: Mark `g->fbo_dirty = 1` on any `g->need_paint`, `g->need_rebuild`, resize/DPR change, `engine_canvas_gl()` update, active video frame, or animated GIF tick.
- **Expected gain**: On static gameplay/menu frames, cuts `submit` from **3.0 to 8.7 ms CPU** and **0.85 to 2.03 ms GPU** down to **< 0.1 ms CPU / < 0.1 ms GPU** (1 fullscreen blit). Even when a small element updates, pairing with item 2 keeps most frames cacheable or cheap.
- **Risk**: Medium. Must invalidate cleanly on external `<canvas>` textures (`#classPreviewCanvas`, `spin_wheel`), `<video>`, GIFs, and viewport resizes. Keep `HTML_LAYER_TOP` (developer console / overlays) composited after the FBO blit.

### 5. Reuse main glyph quads for zero-blur `TEXT_SHADOW` layers (`client/src/html/engine/paint.c:1416-1432`)
- **Change**: In `paint.c:1424-1432`, zero-blur `TEXT_SHADOW` layers currently call `run_quads()` once per shadow layer (63 extra `run_quads()` calls per paint on the 241-item display list). Reuse `quads` with `(dx, dy)` offset (as the blurred path at line 1434 already does) when pixel snapping allows, or batch identical-offset shadow passes.
- **Expected gain**: Cuts ~50% of `run_quads()` CPU work and arena allocation inside `paint_build()` (~0.2 to 0.6 ms CPU on shadow-heavy menus/HUDs).
- **Risk**: Low. Minor sub-pixel phase shift for non-integer shadow offsets; integer offsets (`-1px`, `1px`, `2px`) are exact.

### 6. Cache `glb_begin()` GL state queries (`client/src/html/engine/gl_backend.c:2419-2422`)
- **Change**: Pass `window_fbo`, `cull_was_on`, `blend_eq_rgb`, and `blend_eq_a` from the client's known GL state (or avoid redundant `glGetIntegerv` / `glIsEnabled` when running in the default pass after `main.c:2947`).
- **Expected gain**: 0.05 to 0.2 ms CPU per frame (removes 4 synchronous driver state reads per page pass).
- **Risk**: Low.

## Combined expected impact

- Items 1 + 2 alone (lowest risk, highest ROI): **3.5 to 6.5 ms CPU** saved on `02_sandstorm` and `00_burg` (cutting `page` from 5.9 to 10.4 ms down to ~1.5 to 3.0 ms CPU), eliminating the 16 to 33 ms atlas-rebuild paint spikes.
- Adding item 4 (FBO cache) during static gameplay/menu frames: **< 0.2 ms CPU / < 0.1 ms GPU** for the entire `page` pass.
- Items 3, 5, and 6 harden animation, shadow, and GL state paths for dynamic HUD states.
