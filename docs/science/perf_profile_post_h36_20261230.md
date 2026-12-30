# KrunkNative post-H36 headless performance profile (2026-12-30)

## Summary

Paired headless GPU and CPU profile of `/home/user/src/KrunkNative/cmake-build-release/client_bin` at commit `2528e5e` (built `2026-12-30 05:32 -0500`, includes `H11`, `H16`, `H20`, `H22`, `H24`, `H25`, `H29`, `H30`, `H33`, `H36`) compared directly against the `H04` baseline (`perf_profile_20261230.md`, commit `e61ee69`).

All 4 runs (`00_burg`, `10_kanji` x `KRUNKNATIVE_RT=1/2`) ran strictly headless (`DISPLAY=`, `WAYLAND_DISPLAY=`, `KRUNKNATIVE_HEADLESS=1`, `--headless --offline --map assets/maps/official/<slug>.json`) on Mesa Intel Iris Xe Graphics (ADL GT2), GL 4.6 Core Profile, Mesa 26.0.6, 1280x720 pbuffer, `KRUNKNATIVE_VSYNC=0`, `KRUNKNATIVE_FRAME_CAP=0`, `KRUNKNATIVE_RT_SCALE=0.5`, `KRUNKNATIVE_RT_PRESET=0`, discarding the first 3 warmup timer windows.

## Before (`H04`, `e61ee69`) vs after (`H50`, `2528e5e`)

| Map & mode | `H04` GPU (ms / FPS) | `H50` GPU (ms / FPS) | GPU delta | `H04` CPU (ms / FPS) | `H50` CPU (ms / FPS) | CPU delta | Bottleneck shift |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `00_burg rt1` | 24.385 / 41.0 | **11.961 / 83.6** | **-51.0% (2.04x)** | 32.359 / 30.9 | **10.548 / 94.8** | **-67.4% (3.07x)** | CPU -> **GPU** |
| `00_burg rt2` | 30.692 / 32.6 | **22.777 / 43.9** | **-25.8% (1.35x)** | 38.700 / 25.8 | **14.788 / 67.6** | **-61.8% (2.62x)** | CPU -> **GPU** |
| `10_kanji rt1` | 29.038 / 34.4 | **17.975 / 55.6** | **-38.1% (1.62x)** | 37.410 / 26.7 | **25.422 / 39.3** | **-32.0% (1.47x)** | still CPU |
| `10_kanji rt2` | 35.723 / 28.0 | **30.849 / 32.4** | **-13.6% (1.16x)** | 38.509 / 26.0 | **24.009 / 41.7** | **-37.7% (1.60x)** | CPU -> **GPU** |

Note: an earlier isolated `00_burg rt1` run (`1,107` steady frames) hit **`10.627 ms` GPU (`94.1 FPS`) / `7.752 ms` CPU (`129.0 FPS`)**.

## Key per-pass reductions (`H04 -> H50`)

- **`page` CPU (HTML UI engine):**
  - `00_burg rt1`: `7.533 -> 0.508 ms` (**`-93.3%`, `14.8x`**)
  - `00_burg rt2`: `8.922 -> 0.598 ms` (**`-93.3%`, `14.9x`**)
  - `10_kanji rt1`: `8.163 -> 1.113 ms` (**`-86.4%`, `7.3x`**)
  - `10_kanji rt2`: `9.609 -> 0.866 ms` (**`-91.0%`, `11.1x`**)
- **`world` CPU (`scene_render`):**
  - `00_burg rt1`: `16.062 -> 5.373 ms` (**`-66.5%`**)
  - `00_burg rt2`: `18.909 -> 7.468 ms` (**`-60.5%`**)
  - `10_kanji rt1`: `19.385 -> 14.874 ms` (**`-23.3%`**)
  - `10_kanji rt2`: `19.121 -> 13.205 ms` (**`-30.9%`**)
- **`rt` `gi` GPU (`rtMode=2`):**
  - `00_burg rt2`: `7.386 -> 5.589 ms` (**`-24.3%`**)
  - `10_kanji rt2`: `11.123 -> 6.249 ms` (**`-43.8%`**)

## New #1 bottlenecks (`H50`)

| Pass | `00_burg rt1` (n=900) | `00_burg rt2` (n=454) | `10_kanji rt1` (n=311) | `10_kanji rt2` (n=309) |
| --- | ---: | ---: | ---: | ---: |
| GPU `world` | **5.320 ms (44.5%)** | 5.889 ms (25.9%) | **10.187 ms (56.7%)** | 9.889 ms (32.1%) |
| GPU `rt` total | 3.098 ms (25.9%) | **13.231 ms (58.1%)** | 4.464 ms (24.8%) | **17.103 ms (55.4%)** |
| - `trace` | 1.735 ms | **5.400 ms** | 3.353 ms | **8.779 ms** |
| - `gi` | 0.001 ms | **5.589 ms** | 0.001 ms | **6.249 ms** |
| - `denoise` | 0.895 ms | 1.283 ms | 0.769 ms | 1.197 ms |
| - `gi_dn` | 0.001 ms | 0.504 ms | 0.001 ms | 0.454 ms |
| GPU `post` | 1.616 ms (13.5%) | 1.667 ms (7.3%) | 1.489 ms (8.3%) | 1.724 ms (5.6%) |
| GPU `page` | 0.980 ms (8.2%) | 1.012 ms (4.4%) | 0.909 ms (5.1%) | 1.053 ms (3.4%) |
| CPU `world` | **5.373 ms (50.9%)** | **7.468 ms (50.5%)** | **14.874 ms (58.5%)** | **13.205 ms (55.0%)** |
| CPU `rt` | 2.594 ms (24.6%) | 3.854 ms (26.1%) | 5.725 ms (22.5%) | 6.196 ms (25.8%) |
| CPU `preview` | 0.940 ms (8.9%) | 1.253 ms (8.5%) | 2.111 ms (8.3%) | 2.118 ms (8.8%) |
| CPU `page` | 0.508 ms (4.8%) | 0.598 ms (4.0%) | 1.113 ms (4.4%) | 0.866 ms (3.6%) |

Note: `post` `final` printed a single corrupted GL_TIMESTAMP wrap value in `00_burg rt1` (`20564932077.63 ms`); `gpu_ms` (`11.961 ms`) and `post` total (`1.616 ms`, `taa=0.698`, `bloom=0.598`) are unaffected.

## Next optimization targets (`H51`)

1. **`10_kanji` CPU `world` (`13.205-14.874 ms`, 55-58% of CPU frame):** remaining 248-324 instanced draw groups + state churn on `10_kanji`.
2. **`rtMode=2` GPU `trace` (`5.400-8.779 ms`) + `gi` (`5.589-6.249 ms`):** now 83-88% of `rt` time and >55% of total GPU frame in `rtMode=2`.
3. **GPU `post` (`1.489-1.724 ms`, `taa` 0.64-0.73 + `bloom` 0.56-0.65) and CPU `preview` (`0.940-2.118 ms`):** `preview` (`#classPreviewCanvas`) now costs **2x more CPU than the entire HTML UI page** (`page` `0.508-1.113 ms`) and is a prime candidate for dirty-rate/throttle gating.
