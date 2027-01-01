# Krunker Box Office

Krunker.io - except it's awesome. A rewrite of the game in native C using minimal libraries, focused on freedom and performance.

Krunker Box Office was formerly called KrunkNative. See [Naming](#naming).

![Krunker Box Office: the menu over Kanji](/doc/screenshots/menu.jpg)

| In game (Kanji) | Object Manager (F1) | Bot navmesh (`show_navmeshes`) |
|---|---|---|
| ![In game on Kanji](/doc/screenshots/ingame-kanji.jpg) | ![The Object Manager](/doc/screenshots/object-manager.jpg) | ![The navmesh overlay on Kanji](/doc/screenshots/navmesh.jpg) |

# Building

The client, server and tests build with CMake, driven by the Makefile (`make help`). Everything is C11 and vendored (GLFW, GLAD, FreeType, Lexbor, cJSON, replxx), including the in-house HTML/CSS engine that renders the menu and HUD; platform-specific instructions below.

## Windows

CMake + w64devkit/MinGW should work out of the box

## Linux

Install the compiler toolchain, CMake, Wayland/X11/OpenGL headers (for GLFW), OpenSSL, libcurl, and WebKitGTK:

### Fedora / RHEL / Rocky / Alma

```sh
sudo dnf install -y gcc gcc-c++ cmake ninja-build make pkgconf-pkg-config python3 git \
  wayland-devel wayland-protocols-devel libX11-devel libXcursor-devel libXinerama-devel \
  libXrandr-devel libXi-devel libxkbcommon-devel libxcb-devel libglvnd-devel \
  mesa-libGL-devel mesa-libEGL-devel openssl-devel libcurl-devel webkit2gtk4.1-devel
```

### Debian / Ubuntu / Mint / Pop!_OS

```sh
sudo apt update && sudo apt install -y build-essential cmake ninja-build pkg-config python3 git \
  libwayland-dev wayland-protocols libx11-dev libxcursor-dev libxinerama-dev \
  libxrandr-dev libxi-dev libxkbcommon-dev libxcb-present-dev libgl1-mesa-dev \
  libegl-dev libssl-dev libcurl4-openssl-dev libwebkit2gtk-4.1-dev
```

### Arch / Manjaro / EndeavourOS / CachyOS

```sh
sudo pacman -S --needed base-devel cmake ninja pkgconf python git \
  wayland wayland-protocols libx11 libxcursor libxinerama libxrandr libxi \
  libxkbcommon libxcb mesa libglvnd openssl curl webkit2gtk-4.1
```

### openSUSE (Tumbleweed / Leap)

```sh
sudo zypper install -y gcc gcc-c++ cmake ninja make pkg-config python3 git \
  wayland-devel wayland-protocols-devel libX11-devel libXcursor-devel libXinerama-devel \
  libXrandr-devel libXi-devel libxkbcommon-devel libxcb-devel Mesa-libGL-devel \
  Mesa-libEGL-devel libopenssl-devel libcurl-devel webkit2gtk3-devel
```

### Alpine Linux

```sh
sudo apk add build-base cmake ninja pkgconf python3 git \
  wayland-dev wayland-protocols libx11-dev libxcursor-dev libxinerama-dev \
  libxrandr-dev libxi-dev libxkbcommon-dev libxcb-dev mesa-dev openssl-dev \
  curl-dev webkit2gtk-4.1-dev
```

### Void Linux

```sh
sudo xbps-install -Sy base-devel cmake ninja pkg-config python3 git \
  wayland-devel wayland-protocols libX11-devel libXcursor-devel libXinerama-devel \
  libXrandr-devel libXi-devel libxkbcommon-devel libxcb-devel MesaLib-devel \
  openssl-devel libcurl-devel webkit2gtk41-devel
```

### Gentoo

```sh
sudo emerge --noreplace dev-build/cmake dev-build/ninja dev-util/pkgconf dev-lang/python \
  dev-vcs/git dev-libs/wayland dev-libs/wayland-protocols x11-libs/libX11 \
  x11-libs/libXcursor x11-libs/libXinerama x11-libs/libXrandr x11-libs/libXi \
  x11-libs/libxkbcommon x11-libs/libxcb media-libs/mesa dev-libs/openssl \
  net-misc/curl net-libs/webkit-gtk
```

### NixOS

```sh
nix-shell -p gcc cmake ninja gnumake pkg-config python3 git \
  wayland wayland-protocols xorg.libX11 xorg.libXcursor xorg.libXinerama \
  xorg.libXrandr xorg.libXi libxkbcommon xorg.libxcb libGL libGLU openssl curl webkitgtk_4_1
```

Optional dependencies:

- `webkit2gtk` enables the native krunker.io captcha webview (`KN_WEBVIEW=AUTO` detects it). Omit the package or pass `CMAKE_FLAGS=-DKN_WEBVIEW=OFF` to build without it.
- `ccache` and `mold` are optional and auto-detected (`KRUNKNATIVE_FAST_BUILD=ON`) for faster rebuilds.

### Build on Linux

```sh
make release                                                 # optimized client, server, and tests
make                                                         # debug build
cmake --preset release && cmake --build --preset release -j$(nproc)  # direct CMake release build
make run-release ARGS=--offline                              # run release client offline
make server-release                                          # build dedicated server only
make test                                                    # run unit tests
```

## macOS: ANGLE / Metal

Apple's OpenGL is deprecated and stuck at 4.1, so on macOS the client renders through **Metal via [ANGLE](https://chromium.googlesource.com/angle/angle)**. ANGLE is Chromium's OpenGL ES implementation (`libEGL.dylib` + `libGLESv2.dylib`), and Safari and Chrome use it to run WebGL on Metal. The client asks it for an OpenGL ES 3.0 context, which is the same GL subset the web build already uses (`KN_GLES`, see below). There is no separate Metal renderer.

```sh
xcode-select --install          # Command Line Tools are enough (full Xcode works too)
brew install cmake ninja
make angle                      # pinned ANGLE -> ~/.cache/krunknative/angle (ANGLE_DIR=...), ~9 GB checkout, ~30-60 min once
make release                    # KRUNKNATIVE_GL_BACKEND=auto picks ANGLE from ANGLE_DIR
```

- `tools/angle/build-angle.sh <dir>` builds the ANGLE commit pinned in the script (depot_tools + gclient + gn, with the Metal and OpenGL backends) into `<dir>/lib` and `<dir>/include`. CI never builds ANGLE. The dispatch-only `angle` workflow (`.github/workflows/angle.yml`) runs this script once per pin and arch, and publishes the result as the release asset `angle-<commit12>-macos-<arch>.tar.gz`, with its sha256 recorded in `tools/angle/angle.lock`. The Build workflow's macOS ANGLE jobs only download and verify it, with `tools/angle/fetch-angle.sh macos-<arch> <dir>`, which also works locally in place of `make angle`. A job is skipped when the lock has no asset for its arch.
- The build copies `libEGL.dylib`/`libGLESv2.dylib` next to `client_bin`, which loads them through an `@executable_path` rpath. Ship them in the same directory as the binary.
- At startup the client logs `[gl] ANGLE backend: metal` and `GL_RENDERER ANGLE (Apple, ANGLE Metal Renderer: ...)`. If there is no Metal device (a VM, for example), it falls back to ANGLE's OpenGL backend. `KRUNKNATIVE_ANGLE_BACKEND=metal|opengl|vulkan|swiftshader` forces a backend. `swiftshader` is CPU Vulkan, headless only, and needs ANGLE built with `--swiftshader`.
- `KRUNKNATIVE_HEADLESS=1` also works on macOS in ANGLE builds: GLFW runs on its null platform and the client renders into an ANGLE EGL pbuffer, with no window.
- Fallback: `make release CMAKE_FLAGS=-DKRUNKNATIVE_GL_BACKEND=desktop` builds against Apple's OpenGL 4.1 core instead. A macOS configure without an ANGLE build also falls back to it, with a warning.

### The GL subset (`KN_GLES`)

`client/include/gl.h` is the only GL include and has three flavours:

| Flavour | When | GL | Loader |
|---|---|---|---|
| desktop | Linux/Windows default, `KRUNKNATIVE_GL_BACKEND=desktop` | OpenGL 4.5 core (4.1 on macOS) | `client/lib/glad` |
| ANGLE | macOS default, `KRUNKNATIVE_GL_BACKEND=angle` | OpenGL ES 3.0 on ANGLE | `client/lib/glad_gles` |
| web | Emscripten | WebGL2 (OpenGL ES 3.0) | none |

`KN_GLES` is defined for the ANGLE and web flavours. Renderer code may only use calls that exist in **both** OpenGL 4.5 core and OpenGL ES 3.0. That rules out direct state access, `glPolygonMode`, `glGetTexImage`, `glDrawBuffer`, `glMapBuffer` and `GL_CLAMP_TO_BORDER`. Read back with `glReadPixels(GL_RGBA, GL_UNSIGNED_BYTE)`, and use sized internal formats (`GL_R8` with `GL_RED`, ...). A desktop-only call needs an `#ifndef KN_GLES` guard. An ANGLE build compiles against the GLES 3.0 headers, so a desktop-only symbol fails to compile there. Shaders stay `#version 450 core` on disk but must be valid GLSL ES 3.00; `shader.c` rewrites the version line to `#version 300 es` with default precisions whenever `KN_GLES` is set.

To exercise the ANGLE path on Linux, point `ANGLE_DIR` at an ANGLE build. That can be `make angle` (Vulkan + OpenGL backends), or any `libEGL.so`/`libGLESv2.so` pair that exports its symbols (CEF ships one) plus ANGLE's `include/`:

```sh
cmake -S . -B /tmp/kn-angle -G Ninja -DKRUNKNATIVE_GL_BACKEND=angle -DANGLE_DIR=$HOME/.cache/krunknative/angle
cmake --build /tmp/kn-angle --target client_bin
env -u DISPLAY KRUNKNATIVE_HEADLESS=1 KRUNKNATIVE_SCREENSHOT=/tmp/angle.png /tmp/kn-angle/client_bin --offline assets/maps/official/10_kanji.json
```

# Running

If you wish to run Krunker Box Office, you must first add game assets, please read [the assets readme](/assets/README.md) for more information. The client looks for the `assets` folder in the same directory in release mode, or in the parent directory in development mode (when the binary is inside the `cmake-build-release` or `cmake-build-debug` folder).

Everything goes through the Makefile (`make help` lists all targets; CMake does
the actual compiling, presets are in `CMakePresets.json`). By default the client
connects to a native TCP server on `127.0.0.1:21015`. Start the bridge or server
first, then launch the client:

```sh
make            # debug client, server and tests (HTML engine on)
make run        # debug client
make server     # debug server
make release    # release binaries (make run-release / server-release)
make test       # shared movement/collision test
```

To play offline (single player: the client runs the game itself, no server), pass `--offline`:

```sh
make run ARGS=--offline MAP=kanji
```

## Hosting a server

The client does not host games. To host, run the dedicated server, `server_bin`,
the same way you would run a CS:Source dedicated server:

```sh
make server-dist                 # dist/server/: server_bin + maps + cfg/server.cfg
cd dist/server
$EDITOR cfg/server.cfg           # hostname, port, mapcycle, mode, maxplayers, sv_password, rcon_password, ...
./server_bin                     # no flags needed; type "help" in its console
```

Players join through the server list, or directly with `client_bin --connect HOST:PORT`.
Useful keys in `server.cfg` (see `config/server.cfg.example`):

- `online_mode 1`: verify signed-in players' accounts with the central auth service, so their
  progress is saved; guests still join and play unsaved, as on every Krunker server.
- `coordinator_url`: join a community network that keeps accounts, skins and stats.
- `finder_url`: opt in to the public server list.

To run a whole network (coordinators plus many servers) from one file, use
`make network` (`services/scripts/kn-network`). The details are in
[doc/backend.md](doc/backend.md), sections 8.7 to 8.11.

## Packet Logging

Set `KRUNKNATIVE_PACKET_LOG=1` before launching the client to print decoded, color-coded client packets. Incoming packets are marked `<=` in orange, and outgoing packets are marked `=>` in green.

Linux:

```sh
KRUNKNATIVE_PACKET_LOG=1 ./cmake-build-debug/client_bin
```

Windows PowerShell:

```powershell
$env:KRUNKNATIVE_PACKET_LOG = "1"; .\cmake-build-debug\client.exe
```

Leave `KRUNKNATIVE_PACKET_LOG` unset, or set it to `0`, to disable packet logging.

## Other debug switches

| Variable | Effect |
|---|---|
| `KRUNKNATIVE_UI_DIR=<dir>` | load the HTML menu from another directory instead of `ui/` |
| `KRUNKNATIVE_HTML_PROFILE=1` | print per-stage HTML engine timings (restyle/layout/paint/submit) every ~2 s |
| `KRUNKNATIVE_HTML_VERBOSE=1` | log HTML engine loads, failures and first-layout stats |
| `KRUNKNATIVE_HTML_DUMP_DL=1` | print the engine's display list once per paint build |
| `KRUNKNATIVE_HTML_DISPLAY_HZ=<hz>` | override the refresh rate that caps the page's animation ticks |
| `KRUNKNATIVE_HTML_HINTING=none\|slight\|full` | FreeType hinting of page text (default none) |
| `KRUNKNATIVE_HTML_TEXT_GAMMA=<gamma>:<contrast>` | text gamma/contrast (default 2.2:0.5) |
| `KRUNKNATIVE_AUTOPLAY=1` | enter the game as soon as the page and map are ready |
| `KRUNKNATIVE_PREVIEW_TEST=1` | force a fixed class-preview rectangle while the menu is open |
| `KRUNKNATIVE_PREVIEW_DUMP=<file.ppm>` | dump the class preview's render target (the canvas's bitmap, over black) |
| `KRUNKNATIVE_PREVIEW_WORLD=1` | also place a third-person copy of the preview model in the world scene |

More engine knobs (text rendering, HUD demo) are listed in
[doc/html-ui-engine.md](/doc/html-ui-engine.md#debugging-knobs).

# Web build (Emscripten)

The client also compiles to WebAssembly/WebGL2 and runs in a browser.

Prerequisites: a working [emsdk](https://emscripten.org/docs/getting_started/downloads.html)
(CI pins Emscripten 6.0.12; run `emsdk install latest && emsdk activate latest`
and source `emsdk_env.sh` so `emcmake` is on your `PATH`), CMake and Node.

```sh
make web                   # EMSDK=/path/to/emsdk if it is not ~/emsdk or on PATH
```

This configures `cmake-build-web` with the `web` CMake preset (Emscripten
toolchain, Release) and assembles `dist/web/`: the `ui/` page tree,
`client.js`, `client.wasm`, `client.data` (the preloaded `ui/windows`
templates) and an `assets/` symlink. In the browser the page is the UI; the
same C UI logic as natively drives its DOM through `client/src/html/web_dom.c`,
and `ui/js/kn-shim.js` + `ui/js/loader.js` are the only scripts (web glue, no
UI logic). For a quick local look
`make web-serve` serves that directory with Python's `http.server`; to host it
together with the WebSocket bridge to a native server:

```sh
make bridge                # cd net-bridge && npm run web
```

Then open <http://localhost:8080>. The bridge serves `dist/web` over HTTP
(override the directory with `--serve-web <dir>` or `KRUNK_NATIVE_WEB_DIR`)
and upgrades WebSocket connections on `/native` into a raw TCP passthrough to
the native server on `127.0.0.1:21015` (`KRUNK_NATIVE_HOST` /
`KRUNK_NATIVE_PORT`). Every binary WebSocket frame is written to the TCP
socket as-is and every TCP chunk comes back as a binary frame, so the web
client speaks exactly the same framed protocol as the native one. Start
`make server` (or `make server-release`) first, or append `?offline=1`
to the page URL to play offline in the browser (the game runs in-process) with no
backend at all.

The bridge listens on `KRUNK_NATIVE_BRIDGE_HOST:KRUNK_NATIVE_BRIDGE_PORT`
(default `127.0.0.1:8080`). Set `KRUNK_NATIVE_WEB_COI=1` if the build uses
threads and needs `SharedArrayBuffer` (adds the COOP/COEP headers).

CI builds the web client on every push (`KrunkNative-web` artifact).

The playable deployment is **https://krunk.io**: the page on GitHub Pages (published by
deploy-kru.yml after the services; `make pages-github` stages it locally), the game content
from the asset origin the page picks at run time (`kn-config.json`: the Cloudflare Pages asset
CDN, two projects split by directory as `assets.krunk.io` / `assets1.krunk.io`, with kru's
`dl.krunk.io` as the fallback) and the services on the central
node (`deploy/pages/README.md`, `deploy/ansible/README.md`). The old `krunker.party` site
redirects there.

Google Analytics is configured by one setting, `KN_GA_ID` (a GA4 measurement id
`G-...`; empty or `off` disables it). The `ui/` pages never contain it (the native
engine renders them); `deploy/pages/ga.py` puts Google's gtag.js snippet right after
`<head>` of every page at web build/deploy time. The published site (`deploy/pages/site.sh`)
defaults to `G-6EGYKRF020` (krunk.io); `make web` is off unless asked
(`make web KN_GA_ID=G-...`, then `make web-serve` or `make bridge` serve it with the tag).

# HTML UI (in-house engine)

The menu and in-game HUD are Krunker v3.1.1's own HTML/CSS (`ui/index.html`),
rendered natively by Krunker Box Office's HTML/CSS engine: pure C11 on top of
[Lexbor](https://github.com/lexbor/lexbor) (HTML parsing, DOM, selectors) and
FreeType, drawn with OpenGL over the 3D scene (`client/src/html/engine/`). There
is no JavaScript in the native client: the engine ignores `<script>`, and the
behaviour Krunker's game JS gave the page is ported to C in `client/src/ui/`
(`menu_ui.c`, `ui_handlers.c`, `ui_settings.c`, `ui_windows.c`, `hud_ui.c`),
which drives the page through a small DOM-operations API
(`client/include/html_dom.h`). The contract, backends and debug knobs are
documented in [doc/html-ui-engine.md](/doc/html-ui-engine.md); the engine's
modules in [client/src/html/engine/README.md](/client/src/html/engine/README.md).

The engine is on by default. To build a minimal client without any HTML UI (the
built-in menu text and HUD are used instead):

```sh
make HTML_ENGINE=OFF       # or: cmake --preset debug -DKRUNKNATIVE_HTML_ENGINE=OFF
```

UI tooling:

```sh
make ui-test ARGS=lexbor-probe   # engine driver: probes, render-page, bench, dump-boxes (ARGS=help)
make uidiff                      # render tools/uidiff scenarios with client_bin and pixel-diff them
                                 # against the Krunker references (needs Xvfb + ImageMagick)
make ui-import                   # regenerate ui/ (fonts, windows, icon ligatures) from the Krunker reference
make smoke-native smoke-web      # headless screenshots of both clients in /tmp
```

# UI

`ui/` is a trimmed copy of the Krunker v3.1.1 menu (HTML, CSS, fonts and
images; no game JavaScript) plus the window templates in `ui/windows/` and
the web-only glue `js/kn-shim.js` and `js/loader.js`. It is ordinary source:
edit it directly. [ui/README.md](/ui/README.md) records what was imported and
how.

## Benchmarks

Measured on 2026-12-27 on `host-bench` (`AMD Ryzen 9 7950X`, `NVIDIA GeForce RTX 2070 SUPER 8 GiB`, driver `620.85.02`, Fedora 44, medians of 3 rotated 6 s rounds). Full tables, multi-map scaling, software CPU profiles, and caveats are in [BENCHMARKS.md](BENCHMARKS.md).

| Metric (`1080p`, RTX 2070 SUPER) | KrunkNative | Krunker Rust Desktop | rays-nova |
| --- | --- | --- | --- |
| Avg / 1% Low FPS | 79.60 / 41.90 | **506.58** / **233.92** | 75.45 / 13.90 |
| p50 / p99 frame time (ms) | 10.93 / 23.87 | **1.86** / **4.28** | 10.82 / 71.94 |
| Cold startup to first frame (ms) | **242.78** | 630.23 | 6,741.08 |
| Peak RSS (MiB) | 336.34 | **291.04** | 2,469.88 |
| CPU core-s / FPS per core-s | **6.19** / **12.86** | 89.28 / 5.67 | 51.96 / 1.44 |
| Main binary / install dir (MiB) | **23.67** / **47** | 50.54 / 66 | 131.43 / 189 |

Note: workloads differ across clients (`KrunkNative` renders `offline_map:00_burg`, `Krunker Rust Desktop` renders `live_menu_scene`, and `rays-nova` renders `live_krunker_io_menu`).

![Average FPS across RTX 2070 SUPER resolutions and software CPU profiles](doc/bench/fps_resolutions_and_chromebook.svg)

![Memory, cold startup, and binary/install footprint](doc/bench/memory_startup_footprint.svg)

## Acknowledgements

- OpenGL - graphics backend
- GLFW - cross-platform OpenGL helper
- GLAD - OpenGL loader
- FreeType - font rasterizer
- Lexbor - HTML/CSS parser and DOM used by the HTML engine
- STB Image - single-header image loading library
- tinyobjloader-c - single-header OBJ loading library
- verstable - single-header hash table library
- cJSON - lightweight JSON parser
- pcg_basic - pseudorandom number generator

# Naming

The repository, the binaries' file names (`client_bin`, `server_bin`), the `KRUNKNATIVE_*` environment variables and the `kn_*` targets keep the KrunkNative name. The client's launcher is `BoxOffice` and its release packages are `BoxOffice-<platform>.tar.gz` / `.zip` (flat: the launcher at the top, the game in `runtime/`). The app icons are krunker.io's current ones, pinned in `tools/branding/branding.lock` (`make branding`).

# FRVR Slander (we ❤️ Yendis)

![Brian](/doc/brianGOD.png)

Apparently we're less clever than FRVR, we could NEVER be creators...  
![You were never a creator](/doc/email.png)

We tried to negotiate with Brian to work for FRVR and give them every script/exploit we had for ~$10k (shared across ~10 people)  
![Negotiations](/doc/negotiations.png)  
![Negotiations](/doc/negotiations_brian.png)
