cmake_minimum_required(VERSION 3.10)
project(KrunkNative)

set(CMAKE_C_STANDARD 11)

# Faster rebuilds: a compiler cache (ccache, else sccache) and the mold linker when they are
# installed, unless the configure already chose a launcher / linker. A cached compile is a
# copy, so a fresh build dir or a second checkout rebuilds in seconds. The web build (emcc),
# Apple (ld64) and Windows targets keep their own toolchains. -DKRUNKNATIVE_FAST_BUILD=OFF opts out.
option(KRUNKNATIVE_FAST_BUILD "Use ccache/sccache and the mold linker when available" ON)
if (KRUNKNATIVE_FAST_BUILD AND NOT EMSCRIPTEN)
    if (NOT CMAKE_C_COMPILER_LAUNCHER)
        find_program(KN_COMPILER_CACHE NAMES ccache sccache)
        if (KN_COMPILER_CACHE)
            set(CMAKE_C_COMPILER_LAUNCHER ${KN_COMPILER_CACHE})
            set(CMAKE_CXX_COMPILER_LAUNCHER ${KN_COMPILER_CACHE})
        endif ()
    endif ()
    if (NOT CMAKE_LINKER_TYPE AND NOT APPLE AND NOT WIN32 AND NOT CMAKE_VERSION VERSION_LESS 3.29)
        find_program(KN_MOLD mold)
        if (KN_MOLD)
            set(CMAKE_LINKER_TYPE MOLD)
        endif ()
    endif ()
endif ()

if (NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
endif ()

# HTML UI. The in-house HTML/CSS engine (client/src/html/engine + client/lib/lexbor +
# FreeType; client/src/html/engine/README.md, doc/html-ui-engine.md) renders ui/index.html
# natively, driven by the C UI logic in client/src/ui (menu_ui.c, hud_ui.c, ...) through
# the DOM-ops API (client/include/html_dom.h). No JavaScript runs in the native client.
# OFF builds a minimal client without any HTML UI (client/src/html/stub.c: the DOM ops
# are no-ops and html_ui_available() is 0). The web build ignores the option: the
# browser renders the same page and client/src/html/web_dom.c implements the DOM ops.
option(KRUNKNATIVE_HTML_ENGINE "Build the in-house HTML/CSS UI engine (OFF: no HTML UI)" ON)

# Product flavor (shared/include/flavor.h): the compile-time DEFAULT flavor of server_bin / client_bin.
# base (the default) builds the base game unchanged and defines nothing extra; strike makes the
# binaries default to Krunker Strike branding. Either way the runtime flag (server --flavor /
# client --flavor / KN_FLAVOR) overrides it. Used by shared/src/flavor.c (KN_FLAVOR_DEFAULT).
set(KRUNKNATIVE_FLAVOR base CACHE STRING "Default product flavor: base | strike")
set_property(CACHE KRUNKNATIVE_FLAVOR PROPERTY STRINGS base strike)
if (KRUNKNATIVE_FLAVOR STREQUAL "strike")
    add_compile_definitions(KN_FLAVOR_DEFAULT=1)
elseif (NOT KRUNKNATIVE_FLAVOR STREQUAL "base")
    message(FATAL_ERROR "KRUNKNATIVE_FLAVOR must be 'base' or 'strike', got '${KRUNKNATIVE_FLAVOR}'")
endif ()

# Adds client/src/html/<file> sources to a target together with the include paths they
# need. With ENGINE, KRUNKNATIVE_HTML_ENGINE=1 is defined for the whole target: the
# engine backend (or web_dom.c on the web) is compiled in instead of stub.c.
function(krunknative_add_html_sources target)
    cmake_parse_arguments(ARG "ENGINE" "" "SOURCES" ${ARGN})
    foreach (src IN LISTS ARG_SOURCES)
        target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/client/src/html/${src}")
    endforeach ()
    if (ARG_ENGINE)
        target_compile_definitions(${target} PRIVATE KRUNKNATIVE_HTML_ENGINE=1)
    endif ()
    target_include_directories(${target} PRIVATE "${CMAKE_SOURCE_DIR}/client/include" "${CMAKE_SOURCE_DIR}/client/src/html")
endfunction ()

# The engine proper: client/src/html/engine/*.c (native only).
# CONFIGURE_DEPENDS: every build tree (native, web, worktrees) picks up a new or removed .c / .h at its next build
# without a manual reconfigure (CMake re-checks the globs; CMake >= 3.12, older ignores the keyword with a warning).
file(GLOB HTML_ENGINE_SOURCES CONFIGURE_DEPENDS client/src/html/engine/*.c)
file(GLOB HTML_ENGINE_HEADERS CONFIGURE_DEPENDS client/src/html/engine/*.h)

include_directories(shared/include)
# The debug output level (shared/include/klog.h): client sources that several targets compile use
# KN_LOG_DEBUG1 / KN_LOG_VERBOSE2, so every executable of this directory links kn_klog (end of file).
add_library(kn_klog STATIC shared/src/klog.c shared/include/klog.h)

file(GLOB_RECURSE SHARED_SOURCES CONFIGURE_DEPENDS shared/src/*.c)
file(GLOB_RECURSE SHARED_HEADERS CONFIGURE_DEPENDS shared/include/*.h)
list(FILTER SHARED_SOURCES EXCLUDE REGEX "/asm/.*_test\\.c$")

# x86-64 GNU GAS kernels (non-Emscripten ELF builds).
set(KN_X86_64_ASM_ENABLED OFF)
if (NOT EMSCRIPTEN AND NOT WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    enable_language(ASM)
    set(KN_X86_64_ASM_ENABLED ON)
    list(APPEND SHARED_SOURCES
        ${CMAKE_SOURCE_DIR}/shared/src/asm/kn_math_x86_64.S
        ${CMAKE_SOURCE_DIR}/shared/src/asm/kn_physics_x86_64.S
        ${CMAKE_SOURCE_DIR}/shared/src/asm/kn_net_dsp_x86_64.S
        ${CMAKE_SOURCE_DIR}/shared/src/asm/kn_k2b2_x86_64.S)
endif ()

# Build version (shared/include/build_info.h): cmake/kn_version.cmake writes
# generated/kn_version.h (git describe, commit, commit time, build time) at configure time and
# at every build; only shared/src/build_info.c reads it, in library kn_build_info, which the
# client, server_bin and kn_brain link. CI builds without git pass the KRUNKNATIVE_VERSION_*
# values (a non-empty value wins over git).
set(KRUNKNATIVE_VERSION_DESCRIBE "" CACHE STRING "Build version override (git describe)")
set(KRUNKNATIVE_VERSION_COMMIT "" CACHE STRING "Build commit override (hex)")
set(KRUNKNATIVE_VERSION_COMMIT_TIME "" CACHE STRING "Build commit time override (unix seconds)")
set(KRUNKNATIVE_VERSION_BUILD_TIME "" CACHE STRING "Build time override (ISO-8601 UTC)")
set(KN_VERSION_HEADER "${CMAKE_BINARY_DIR}/generated/kn_version.h")
set(KN_VERSION_ARGS
    "-DKN_SRC_DIR=${CMAKE_SOURCE_DIR}" "-DKN_OUT=${KN_VERSION_HEADER}"
    "-DKN_OVR_DESCRIBE=${KRUNKNATIVE_VERSION_DESCRIBE}" "-DKN_OVR_COMMIT=${KRUNKNATIVE_VERSION_COMMIT}"
    "-DKN_OVR_COMMIT_TIME=${KRUNKNATIVE_VERSION_COMMIT_TIME}" "-DKN_OVR_BUILD_TIME=${KRUNKNATIVE_VERSION_BUILD_TIME}")
execute_process(COMMAND "${CMAKE_COMMAND}" ${KN_VERSION_ARGS} -P "${CMAKE_SOURCE_DIR}/cmake/kn_version.cmake")
add_custom_target(kn_version
    COMMAND "${CMAKE_COMMAND}" ${KN_VERSION_ARGS} -P "${CMAKE_SOURCE_DIR}/cmake/kn_version.cmake"
    BYPRODUCTS "${KN_VERSION_HEADER}"
    COMMENT "Build version (kn_version.h)"
    VERBATIM)
list(FILTER SHARED_SOURCES EXCLUDE REGEX "/shared/src/build_info\\.c$")
add_library(kn_build_info STATIC shared/src/build_info.c shared/include/build_info.h)
target_include_directories(kn_build_info PRIVATE "${CMAKE_BINARY_DIR}/generated" shared/lib/cJSON)
add_dependencies(kn_build_info kn_version)

set(CLIENT_BINARY client_bin)
option(KN_SDK_EMBED "Build lean canvas-only client embed runtime (suppresses built-in Krunker menu and social overlays)" OFF)
file(GLOB_RECURSE CLIENT_SOURCES CONFIGURE_DEPENDS client/src/*.c)
file(GLOB_RECURSE CLIENT_HEADERS CONFIGURE_DEPENDS client/include/*.h)
list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/asm/.*_test\\.c$")

# client/src/html is added per target below (engine, web_dom.c or stub.c); the C UI
# logic in client/src/ui is part of every client build.
list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/html/")
option(KN_PANEL_WASM "Build OffscreenCanvas Web Worker KrunkNative C renderer WASM (kn_panel_renderer.{js,wasm})" OFF)
if (KN_PANEL_WASM)
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/main\\.c$")
else ()
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/panel_wasm\\.c$")
endif ()

# Network transport: TCP on a background thread natively, WebSocket on the web.
if (EMSCRIPTEN)
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/net/net\\.c$")
else ()
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/net/net_web\\.c$")
endif ()
# Official-server CHEAT_CHECK eval (client/src/net/krunker_cheat.c): the page's own eval on
# the web, the vendored QuickJS sandbox (krunker_cheat_qjs.c + kn_quickjs below) natively.
if (EMSCRIPTEN)
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/net/krunker_cheat_qjs\\.c$")
endif ()

if (KN_SDK_EMBED)
    # Lean SDK embed: strip Krunker skin tables, standalone viewer, map editor,
    # FBX loader, alt vault, official krunker.io protocol, and built-in Krunker/Strike/v10
    # menu/social/market/store UIs. Core 3D rendering, PBR/RT/bloom/sky/shadow,
    # GLB/OBJ loaders, audio, voice, net_web/net_wt, KrunkScript client runtime,
    # and sdk/src/kn_sdk_client.c stay intact.
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/viewer/")
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/fbx_gltf\\.c$")
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/editor/")
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/alt/")
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/net/krunker_.*\\.c$")
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/net/(kn_captcha|kn_captcha_game|strike_director|video_ad)\\.c$")
    list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/ui/(social_ui|social_list|v10_.*|strike_.*|store_ui|account_ui|servers_ui|rent_servers_ui|dedicated_server_ui|host_flow_ui|ui_host_config|menu_ui|clan_ui|clan_discord|turf_ui|ranked_ui|comp_ui|ui_loadout|mods_ui|ui_mods|ui_scenario|shader_graph_ui|object_manager_ui|om_build|ui_console|trade_ui|market_bulk|market_trade_list|kio_.*|economy_.*|junk_shop_ui|shop_counts|spin_wheel|bundle_offers|double_xp_offer|community_maps|community_maps_core|creation_vote|download_ui|update_ui|match_history|paint_picker|style_picker|skin_paint|class_preview|kn_ad|kn_ad_flow|kn_webview|krunker_.*|qr_code|build_ui|end_share|end_share_html|hud_ui|hud_endscreen_v10|hud_map|hud_modes|hud_objectives|hud_popups|hud_replay|hud_social|hud_spectate|hud_stalker|hud_v10|hud_v7modes|hud_votekick|hud_zombies|ui_mobile|ui_handlers|ui_dialog|ui_notify|ui_tooltip|ui_vgrid|ui_windows|ui_interact|ui_bhop|ui_mod_keys|remote_images|seek_.*|quick_play_retry|s2c_ui|overlay|end_cells|vic_title|web_push|disconnect_report|join_errors|streamer|kid_settings|chat_filter|image_collection|cpu_canvas|win_geom)\\.c$")
endif ()

# Native captcha webview (client/include/kn_webview.h, client/src/ui/kn_webview.c): krunker.io's
# Cloudflare Turnstile shown in the game UI (or a window) for the player to solve (doc/v10/official-captcha.md).
# KN_WEBVIEW = AUTO (default: on when the platform's backend is there), ON (required) or OFF. Linux: WebKitGTK
# (pkg-config webkit2gtk-4.1). macOS: WKWebView (client/src/ui/kn_webview_macos.m, ARC; kn_webview.c joins the
# client for its pure helpers). Windows: WebView2 (the Edge runtime; its SDK header and loader from
# tools/webview2/fetch_webview2.py in KN_WEBVIEW2_DIR). Client_bin only (never server/ or shared/).
# kn_webview.c is then built as its own library so the toolkit's include paths stay out of the rest of
# the client; without a backend (the web build, OFF, not found) the same file compiles to its stub
# inside the client and no security check is shown (the join ends with its sentence).
set(KN_WEBVIEW AUTO CACHE STRING "Native captcha webview: AUTO = on when the platform's backend is found (WebKitGTK on Linux, WebView2 SDK on Windows), ON, OFF")
set(KN_WEBVIEW_GTK OFF)
set(KN_WEBVIEW_WK OFF)
set(KN_WEBVIEW_WV2 OFF)
string(TOUPPER "${KN_WEBVIEW}" KN_WEBVIEW_MODE)
if (KN_WEBVIEW_MODE MATCHES "^(OFF|0|FALSE|NO|N)$")
    message(STATUS "Webview: KN_WEBVIEW is OFF; the captcha has no challenge webview")
elseif (CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT EMSCRIPTEN)
    # macOS: WKWebView needs no toolkit to find; the Objective-C file is compiled with ARC.
    enable_language(OBJC)
    set(KN_WEBVIEW_WK ON)
    # the WKWebView backend is a section of kn_webview.c (KN_WV_WK): that file is Objective-C with ARC here
    set_source_files_properties(client/src/ui/kn_webview.c PROPERTIES LANGUAGE OBJC COMPILE_OPTIONS "-fobjc-arc")
    message(STATUS "Webview: WKWebView (KN_WEBVIEW): krunker.io's captcha in the game UI")
elseif (EMSCRIPTEN)
    # the web build has no webview (the browser's own page is the client)
elseif (CMAKE_SYSTEM_NAME STREQUAL "Windows")
    # WebView2 (Edge's runtime) through its C interface: the SDK's WebView2.h and WebView2Loader.dll,
    # pinned in tools/webview2/webview2.lock (make webview2 installs them; the default directory is
    # ~/.cache/krunknative/webview2). The loader is loaded at run time; no runtime makes the backend unavailable.
    if (DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
        set(_kn_wv2_home "$ENV{HOME}")
    else ()
        set(_kn_wv2_home "$ENV{USERPROFILE}")
    endif ()
    set(KN_WEBVIEW2_DIR "${_kn_wv2_home}/.cache/krunknative/webview2" CACHE PATH "WebView2 SDK for the captcha webview: include/WebView2.h and x64/WebView2Loader.dll (make webview2)")
    if (EXISTS "${KN_WEBVIEW2_DIR}/include/WebView2.h" AND EXISTS "${KN_WEBVIEW2_DIR}/x64/WebView2Loader.dll" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(KN_WEBVIEW_WV2 ON)
        list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/ui/kn_webview\\.c$")
        message(STATUS "Webview: WebView2 SDK in ${KN_WEBVIEW2_DIR} (KN_WEBVIEW): krunker.io's captcha in the game UI")
    elseif (KN_WEBVIEW_MODE MATCHES "^(ON|1|TRUE|YES|Y)$")
        message(FATAL_ERROR "KN_WEBVIEW=ON needs the WebView2 SDK in ${KN_WEBVIEW2_DIR} (make webview2; 64-bit)")
    else ()
        message(STATUS "Webview: no WebView2 SDK in ${KN_WEBVIEW2_DIR} (make webview2): the captcha has no challenge webview")
    endif ()
elseif (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(STATUS "Webview: no backend on ${CMAKE_SYSTEM_NAME} yet; the captcha has no challenge webview")
else ()
    find_package(PkgConfig QUIET)
    if (PKG_CONFIG_FOUND)
        pkg_check_modules(KN_WEBKITGTK QUIET IMPORTED_TARGET webkit2gtk-4.1)
    endif ()
    if (KN_WEBKITGTK_FOUND)
        set(KN_WEBVIEW_GTK ON)
        list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/client/src/ui/kn_webview\\.c$")
        message(STATUS "Webview: WebKitGTK ${KN_WEBKITGTK_VERSION} (KN_WEBVIEW): krunker.io's captcha in a window")
    elseif (KN_WEBVIEW_MODE MATCHES "^(ON|1|TRUE|YES|Y)$")
        message(FATAL_ERROR "KN_WEBVIEW=ON needs webkit2gtk-4.1 (pkg-config webkit2gtk-4.1)")
    else ()
        message(STATUS "Webview: webkit2gtk-4.1 not found; the captcha has no challenge webview (no challenge is shown)")
    endif ()
endif ()

set(SERVER_BINARY server_bin)
file(GLOB_RECURSE SERVER_SOURCES CONFIGURE_DEPENDS server/src/*.c)
file(GLOB_RECURSE SERVER_HEADERS CONFIGURE_DEPENDS server/include/*.h)
list(FILTER SERVER_SOURCES EXCLUDE REGEX "/asm/.*_test\\.c$")
list(FILTER SERVER_SOURCES EXCLUDE REGEX "/server/src/asm/kn_server_wasm_entry\\.c$")

# Server core (server/include/server.h): connections, packet dispatch, broadcast, the tick
# step, accounts and config. server_bin links it with its network frontend (the rest of
# server/src: TCP/UDP sockets, rcon, brain link, finder, CLI); the client links it as the
# offline sandbox server (server/src/sandbox.c) with the no-network backend below. No GL,
# sockets or threads of its own.
set(SERVER_CORE_SOURCES
    server/src/net.c
    server/src/accounts.c
    server/src/config.c
    server/src/log.c
    server/src/events.c
    server/src/server_core.c
    server/src/sandbox.c
    server/src/ks_server_host.c
    server/src/ks_storage.c
    server/src/bot_banter.c       # bot chat via kn_brain (templates only without a brain link: the offline sandbox)
    server/src/votekick.c
    server/src/demo_rec.c         # the K.P.D demo recorder (doc/v10/replays.md): off in the sandbox (no brain, no demo_dir)
    server/src/trade.c            # the live trade of Trade mode (doc/v10/trade.md): sessions, packets, the brain ops
    server/src/trade_session.c    # ... its state machine (pure, unit-tested by trade_test)
    server/src/published_maps.c   # published:<creator>/<name> maps: v10's checks + the cache (the fetch is brain.c's)
    server/src/game_captcha.c     # the in-game captcha (v10.0.3 "cpt"): asked only with a brain link that enforces it
    server/src/brain_events.c     # v10.0.3 warsClan, map prize wheel spins, unb / lotWin, monetized studio games (kn_brain)
    server/src/live_events_server.c # v10.0.3 live events: eventIndex, forceEvent, limitedTimeMode, the event reward
    server/src/skin_counters_server.c # v10.0.4 counter skins: countSkinStat on the authority, the SKINS' counter bases
)
# What the core needs from the backend link in a build without it (the client): brain.c
# compiled without knsvc is the standalone stub; sandbox_backend.c stands in for the
# central auth and rcon hooks.
set(SERVER_CORE_STANDALONE_SOURCES
    server/src/brain.c
    server/src/director_gate.c  # Krunker Strike director tickets: the stub (disabled) without knsvc
    server/src/sandbox_backend.c
)
list(REMOVE_ITEM SERVER_SOURCES ${CMAKE_SOURCE_DIR}/server/src/sandbox_backend.c)
# kn_rentd (the rented servers' supervisor, doc/v10/rented-servers.md) is its own program
list(REMOVE_ITEM SERVER_SOURCES ${CMAKE_SOURCE_DIR}/server/src/rentd.c ${CMAKE_SOURCE_DIR}/server/src/rentd_core.c)
foreach (src IN LISTS SERVER_CORE_SOURCES)
    list(REMOVE_ITEM SERVER_SOURCES ${CMAKE_SOURCE_DIR}/${src})
endforeach ()

# libopus (client/lib/opus, client/lib/opus/KRUNKNATIVE.md): voice chat's codec, compiled into
# every client (native and web) so that no package can ship without it. Static, float API,
# no DNN features (DRED / OSCE / deep PLC), no programs or tests; the server never links it.
macro(krunknative_add_opus)
    set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
    set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
    set(OPUS_DRED OFF CACHE BOOL "" FORCE)
    set(OPUS_OSCE OFF CACHE BOOL "" FORCE)
    set(OPUS_DEEP_PLC OFF CACHE BOOL "" FORCE)
    if (EMSCRIPTEN)
        set(OPUS_DISABLE_INTRINSICS ON CACHE BOOL "" FORCE) # no SSE/NEON in wasm32 (portable C)
        set(OPUS_STACK_PROTECTOR OFF CACHE BOOL "" FORCE)
        set(OPUS_FORTIFY_SOURCE OFF CACHE BOOL "" FORCE)
    endif ()
    if (MINGW)
        # MinGW has no libssp in the static -static builds (tools/release/build-client.sh)
        set(OPUS_STACK_PROTECTOR OFF CACHE BOOL "" FORCE)
        set(OPUS_FORTIFY_SOURCE OFF CACHE BOOL "" FORCE)
    endif ()
    # the root include_directories(shared/include) would shadow celt's own headers (shared's
    # modes.h for celt/modes.h): opus compiles with its own include paths only
    get_directory_property(KN_OPUS_SAVED_INCLUDES INCLUDE_DIRECTORIES)
    set_directory_properties(PROPERTIES INCLUDE_DIRECTORIES "")
    add_subdirectory(client/lib/opus EXCLUDE_FROM_ALL)
    set_directory_properties(PROPERTIES INCLUDE_DIRECTORIES "${KN_OPUS_SAVED_INCLUDES}")
    # opus builds -O2 even in Debug trees: unoptimised it is several times slower (its own warning)
    if (NOT MSVC)
        target_compile_options(opus PRIVATE -O2)
    endif ()
endmacro()

if (EMSCRIPTEN)
    # ------------------------------------------------------------------
    # Web build (emcmake cmake ...): client only, output dist/web/client.js
    # + client.wasm. Server, replxx, GLAD and the native test are skipped;
    # GLFW and WebGL2 come from the emscripten ports (-sUSE_GLFW=3).
    #
    # FreeType: the vendored client/lib/freetype tree compiles cleanly with
    # emcc once its optional system dependencies (zlib/bzip2/png/harfbuzz/
    # brotli) are disabled, so the same sources are used natively and on the
    # web and no -sUSE_FREETYPE port is required.
    # ------------------------------------------------------------------
    set(FT_DISABLE_ZLIB TRUE CACHE BOOL "" FORCE)
    set(FT_DISABLE_BZIP2 TRUE CACHE BOOL "" FORCE)
    set(FT_DISABLE_PNG TRUE CACHE BOOL "" FORCE)
    set(FT_DISABLE_HARFBUZZ TRUE CACHE BOOL "" FORCE)
    set(FT_DISABLE_BROTLI TRUE CACHE BOOL "" FORCE)

    add_subdirectory(client/lib/freetype)
    add_subdirectory(shared/lib/cJSON)
    add_subdirectory(shared/lib/pcg_basic)

    set(CMAKE_EXECUTABLE_SUFFIX ".js")
    # -DWEB_DIST_DIR=<dir> assembles the site elsewhere (parallel/test builds)
    if(NOT WEB_DIST_DIR)
        set(WEB_DIST_DIR ${CMAKE_SOURCE_DIR}/dist/web)
    endif()

    if (KN_PANEL_WASM)
        add_executable(kn_panel_renderer ${CLIENT_HEADERS} ${CLIENT_SOURCES} ${SHARED_HEADERS} ${SHARED_SOURCES}
            sdk/include/kn_sdk_client.h sdk/src/kn_sdk_client.c
            sdk/src/kn_sdk_embed_stubs.c)
        target_compile_definitions(kn_panel_renderer PRIVATE KRUNKNATIVE_CLIENT KN_SDK_EMBED=1 KN_PANEL_WASM=1)
        set(KN_EMBED_SHADERS_C "${CMAKE_CURRENT_BINARY_DIR}/kn_embed_shaders.c")
        file(GLOB_RECURSE KN_EMBED_SHADER_DEPS CONFIGURE_DEPENDS
            "${CMAKE_SOURCE_DIR}/assets/shaders/*.vert"
            "${CMAKE_SOURCE_DIR}/assets/shaders/*.frag"
            "${CMAKE_SOURCE_DIR}/assets/shaders/*.glsl")
        add_custom_command(
            OUTPUT "${KN_EMBED_SHADERS_C}"
            COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/gen_embed_shaders.py"
                    "${CMAKE_SOURCE_DIR}/assets/shaders" "${KN_EMBED_SHADERS_C}"
            DEPENDS "${CMAKE_SOURCE_DIR}/tools/gen_embed_shaders.py" ${KN_EMBED_SHADER_DEPS}
            COMMENT "Generating embedded GLSL shader table"
            VERBATIM)
        target_sources(kn_panel_renderer PRIVATE "${KN_EMBED_SHADERS_C}")
        target_include_directories(kn_panel_renderer PRIVATE client/include server/include sdk/include)
        target_link_libraries(kn_panel_renderer PRIVATE freetype cJSON pcg_basic kn_build_info m)
        krunknative_add_opus()
        target_link_libraries(kn_panel_renderer PRIVATE opus)
        target_compile_definitions(kn_panel_renderer PRIVATE KRUNKNATIVE_HAVE_OPUS=1)
        add_subdirectory(client/lib/lexbor EXCLUDE_FROM_ALL)
        krunknative_add_html_sources(kn_panel_renderer ENGINE SOURCES html_ui.c html_dom_core.c web_dom.c)
        krunknative_add_html_sources(kn_panel_renderer SOURCES engine/webp.c)
        target_compile_options(kn_panel_renderer PRIVATE -Oz)
        target_link_options(kn_panel_renderer PRIVATE
            -Oz
            -sUSE_WEBGL2=1
            -sMIN_WEBGL_VERSION=2
            -sMAX_WEBGL_VERSION=2
            -sALLOW_MEMORY_GROWTH=1
            -sSTACK_SIZE=8388608
            -sFORCE_FILESYSTEM=1
            -sMODULARIZE=1
            -sEXPORT_ES6=1
            -sENVIRONMENT=worker,web
            -sERROR_ON_UNDEFINED_SYMBOLS=0
            -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP32,HEAPF32,ccall,cwrap,UTF8ToString,stringToUTF8,stringToNewUTF8,lengthBytesUTF8,FS
            -sEXPORTED_FUNCTIONS=_malloc,_free,_kn_panel_init,_kn_panel_resize,_kn_panel_load_map_json,_kn_panel_set_state_json,_kn_panel_set_state_bin,_kn_panel_set_killer_sid,_kn_panel_get_state_fbuf,_kn_panel_get_state_ibuf,_kn_panel_get_cam_buf,_kn_panel_los_visible,_kn_panel_render,_kn_panel_get_peers_json,_kn_panel_get_stats_json
        )
    else ()
    add_executable(client ${CLIENT_HEADERS} ${CLIENT_SOURCES} ${SHARED_HEADERS} ${SHARED_SOURCES}
        sdk/include/kn_sdk_client.h sdk/src/kn_sdk_client.c
        ${SERVER_CORE_SOURCES} ${SERVER_CORE_STANDALONE_SOURCES}) # the offline sandbox server (server_sandbox.h)
    target_compile_definitions(client PRIVATE KRUNKNATIVE_CLIENT)
    if (KN_SDK_EMBED)
        target_compile_definitions(client PRIVATE KN_SDK_EMBED=1)
        target_sources(client PRIVATE sdk/src/kn_sdk_embed_stubs.c)
        set(KN_EMBED_SHADERS_C "${CMAKE_CURRENT_BINARY_DIR}/kn_embed_shaders.c")
        file(GLOB_RECURSE KN_EMBED_SHADER_DEPS CONFIGURE_DEPENDS
            "${CMAKE_SOURCE_DIR}/assets/shaders/*.vert"
            "${CMAKE_SOURCE_DIR}/assets/shaders/*.frag"
            "${CMAKE_SOURCE_DIR}/assets/shaders/*.glsl")
        add_custom_command(
            OUTPUT "${KN_EMBED_SHADERS_C}"
            COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/gen_embed_shaders.py"
                    "${CMAKE_SOURCE_DIR}/assets/shaders" "${KN_EMBED_SHADERS_C}"
            DEPENDS "${CMAKE_SOURCE_DIR}/tools/gen_embed_shaders.py" ${KN_EMBED_SHADER_DEPS}
            COMMENT "Generating embedded GLSL shader table"
            VERBATIM)
        target_sources(client PRIVATE "${KN_EMBED_SHADERS_C}")
    else ()
        target_sources(client PRIVATE client/lib/ufbx/ufbx.c) # FBX class models (client/src/fbx_gltf.c)
    endif ()
    target_include_directories(client PRIVATE client/include server/include sdk/include)
    target_link_libraries(client PRIVATE freetype cJSON pcg_basic kn_build_info m)
    krunknative_add_opus()
    target_link_libraries(client PRIVATE opus) # voice chat: Opus decode of every clip (voice.c)
    target_compile_definitions(client PRIVATE KRUNKNATIVE_HAVE_OPUS=1)
    # the map editor AI panel's tools (tools/editor-mcp, in-process: client/src/editor/editor_ai_tools.c)
    if (NOT KN_SDK_EMBED)
        include(tools/editor-mcp/core.cmake)
        kn_editor_mcp_embed(client)
    endif ()

    # HTML UI on the web: the browser page is the UI. The C UI logic drives the page's
    # DOM through web_dom.c (html_dom.h) and ui/js/kn-shim.js; the engine itself is not
    # compiled for the web. The lexbor target is still declared (EXCLUDE_FROM_ALL) so
    # `--target lexbor` checks it builds with emcc.
    add_subdirectory(client/lib/lexbor EXCLUDE_FROM_ALL)
    krunknative_add_html_sources(client ENGINE SOURCES html_ui.c html_dom_core.c web_dom.c)
    # The engine's WebP decoder (simplewebp, no other engine dependency) for glTF EXT_texture_webp (client/src/gltf.c)
    krunknative_add_html_sources(client SOURCES engine/webp.c)

    # Link flags:
    #   USE_GLFW/WEBGL2            GLFW port on top of a WebGL2 (GLES 3.0) context. No FULL_ES3: its
    #                              client-side array emulation costs a getParameter() per
    #                              glBindVertexArray and an attribute scan per draw, and the
    #                              renderer only draws from buffer objects
    #   ASYNCIFY                   synchronous asset downloads (emscripten_wget_data in ensure_asset_file)
    #   ASYNCIFY_STACK_SIZE        deep load paths (map -> prefab -> texture -> fetch) need more than the 4 KiB default
    #   STACK_SIZE                 the OBJ loader keeps whole models in VLAs; match the 8 MiB native stack
    #   FORCE_FILESYSTEM           MEMFS backing for fopen()-based loaders
    #   -lwebsocket.js             emscripten/websocket.h implementation (net_web.c)
    #   EXPORTED_RUNTIME_METHODS   UTF8ToString/stringToNewUTF8 are used from EM_ASM blocks; stack* let page JS ccall() with string arguments
    #   EXPORTED_FUNCTIONS         JS -> C entry points called by ui/js/kn-shim.js (page events, ResizeObserver)
    #   --preload-file             the window templates, read with fopen() from /ui/windows (MEMFS), the
    #                              Krunker Strike screen templates (/ui/strike/screens), and
    #                              the English string tables (v10 has them inline; the other languages
    #                              are fetched when picked: client/src/ui/i18n.c)
    target_link_options(client PRIVATE
        -sUSE_GLFW=3
        -sUSE_WEBGL2=1
        -sMIN_WEBGL_VERSION=2
        -sMAX_WEBGL_VERSION=2
        -sALLOW_MEMORY_GROWTH=1
        -sASYNCIFY
        -sASYNCIFY_STACK_SIZE=65536
        -sSTACK_SIZE=8388608
        -sFORCE_FILESYSTEM=1
        -sEXPORTED_RUNTIME_METHODS=HEAPU8,ccall,cwrap,UTF8ToString,stringToUTF8,stringToNewUTF8,lengthBytesUTF8,stackSave,stackRestore,stackAlloc
        -sEXPORTED_FUNCTIONS=_main,_malloc,_free,_kn_ui_event,_kn_ui_resize_observed,_kn_ui_key_prevent,_kn_sdk_client_update_gltf_material_texture,_kn_sdk_client_reconnect,_kn_sdk_set_world_mesh_transform
        -lwebsocket.js
    )
    if (KN_SDK_EMBED)
        # Optimize aggressively for download + compile size; omit Krunker UI preloads so
        # embedders do not need a client.data sidecar file.
        target_compile_options(client PRIVATE -Oz)
        target_link_options(client PRIVATE -Oz)
    else ()
        target_link_options(client PRIVATE
            --preload-file ${CMAKE_SOURCE_DIR}/ui/windows@/ui/windows
            # SHELL: keeps each pair together (CMake de-duplicates a repeated --preload-file option)
            "SHELL:--preload-file ${CMAKE_SOURCE_DIR}/ui/i18n/en.json@/ui/i18n/en.json"
            "SHELL:--preload-file ${CMAKE_SOURCE_DIR}/ui/i18n/kn/en.json@/ui/i18n/kn/en.json"
            # Krunker Strike's screen templates (client/src/ui/strike_ui.c), for the strike/ page
            "SHELL:--preload-file ${CMAKE_SOURCE_DIR}/ui/strike/screens@/ui/strike/screens"
            # Bundle font2.ttf (40 KB) in MEMFS to avoid a blocking ASYNCIFY fetch before GL init.
            "SHELL:--preload-file ${CMAKE_SOURCE_DIR}/assets/css/fonts/font2.ttf@/assets/css/fonts/font2.ttf"
        )
    endif ()

    # Assemble the static site: the ui/ page tree (its js/loader.js pulls in
    # client.js when served over HTTP), the wasm, the preloaded ui/windows package
    # (client.data), and assets/ linked in so the client can fetch game content on
    # demand from /assets/.
    # A custom target (no OUTPUT) runs on every build, so ui/-only edits are
    # picked up without relinking the wasm; copy_if_different keeps it cheap.
    # js/ is replaced wholesale so scripts deleted from ui/js do not linger.
    # copy_directory_if_different (CMake 3.26+) leaves unchanged files alone, so a
    # rebuild never rewrites (and half-serves) fonts/images a running server hands out.
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
        set(KN_WEB_COPY_UI copy_directory_if_different)
    else ()
        set(KN_WEB_COPY_UI copy_directory)
    endif ()
    # platform/web/pwa.py (emsdk ships a Python for emcc anyway)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_custom_target(web_dist ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory ${WEB_DIST_DIR}
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${WEB_DIST_DIR}/js
        COMMAND ${CMAKE_COMMAND} -E ${KN_WEB_COPY_UI} ${CMAKE_SOURCE_DIR}/ui ${WEB_DIST_DIR}
        # page trees of earlier layouts (ui/v10 before it became ui/, the removed version picker's
        # ui/v3 / ui/v156) left in an old dist dir
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${WEB_DIST_DIR}/v10 ${WEB_DIST_DIR}/v156 ${WEB_DIST_DIR}/v3
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:client> ${WEB_DIST_DIR}/client.js
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE_DIR:client>/client.wasm ${WEB_DIST_DIR}/client.wasm
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE_DIR:client>/client.data ${WEB_DIST_DIR}/client.data
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${WEB_DIST_DIR}/assets
        COMMAND ${CMAKE_COMMAND} -E create_symlink ${CMAKE_SOURCE_DIR}/assets ${WEB_DIST_DIR}/assets
        # Add to Home Screen (PWA): manifest, icons and the <head> links of index.html
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/platform/web/pwa.py ${WEB_DIST_DIR}
        # the hot loader (doc/web-hot-loader.md): the first script of the game page's <head> seeks
        # and opens the game connection before the client downloads (platform/web/hot_loader.py)
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/platform/web/hot_loader.py ${WEB_DIST_DIR} ${CMAKE_SOURCE_DIR}/shared/include/shared.h
        DEPENDS client
        COMMENT "Assembling web client in ${WEB_DIST_DIR}"
    )
    endif () # KN_PANEL_WASM
else ()
    # LIBRARIES
    add_subdirectory(client/lib/freetype)
    add_subdirectory(client/lib/glad)
    add_subdirectory(client/lib/glfw)

    # GL BACKEND (client/include/gl.h; README.md "ANGLE / Metal (macOS)"):
    #   desktop  OpenGL 4.5 core through client/lib/glad (4.1 core on macOS: Apple's deprecated GL)
    #   angle    OpenGL ES 3.0 on ANGLE's libEGL/libGLESv2 through client/lib/glad_gles: Metal on
    #            macOS, Vulkan/OpenGL on Linux (testing). Compiles the renderer with KN_GLES, the
    #            same GL subset as the web build. ANGLE_DIR = tools/angle/build-angle.sh output
    #            (lib/ + include/); its runtime libraries are copied next to client_bin, which
    #            finds them through an @executable_path / $ORIGIN rpath.
    #   auto     (default) angle on macOS when ANGLE_DIR holds an ANGLE build, else desktop
    set(KRUNKNATIVE_GL_BACKEND auto CACHE STRING
        "Client GL backend: auto (macOS: angle if ANGLE_DIR is set), desktop (OpenGL 4.5 / macOS 4.1 core) or angle (OpenGL ES 3.0 on ANGLE: Metal on macOS)")
    set_property(CACHE KRUNKNATIVE_GL_BACKEND PROPERTY STRINGS auto desktop angle)
    set(ANGLE_DIR "$ENV{ANGLE_DIR}" CACHE PATH "ANGLE build for KRUNKNATIVE_GL_BACKEND=angle (lib/libEGL, lib/libGLESv2, include/EGL)")
    if (NOT ANGLE_DIR AND NOT "$ENV{ANGLE_DIR}" STREQUAL "") # `make angle` after a first configure
        set(ANGLE_DIR "$ENV{ANGLE_DIR}" CACHE PATH "ANGLE build for KRUNKNATIVE_GL_BACKEND=angle" FORCE)
    endif ()
    set(KRUNKNATIVE_GL_ANGLE OFF)
    if (KRUNKNATIVE_GL_BACKEND STREQUAL "angle" OR (KRUNKNATIVE_GL_BACKEND STREQUAL "auto" AND APPLE))
        find_library(ANGLE_EGL_LIBRARY NAMES EGL PATHS ${ANGLE_DIR}/lib ${ANGLE_DIR} NO_DEFAULT_PATH)
        find_library(ANGLE_GLESV2_LIBRARY NAMES GLESv2 PATHS ${ANGLE_DIR}/lib ${ANGLE_DIR} NO_DEFAULT_PATH)
        find_path(ANGLE_INCLUDE_DIR EGL/eglext_angle.h PATHS ${ANGLE_DIR}/include NO_DEFAULT_PATH)
        if (ANGLE_EGL_LIBRARY AND ANGLE_GLESV2_LIBRARY AND ANGLE_INCLUDE_DIR)
            set(KRUNKNATIVE_GL_ANGLE ON)
        elseif (KRUNKNATIVE_GL_BACKEND STREQUAL "angle")
            message(FATAL_ERROR "KRUNKNATIVE_GL_BACKEND=angle needs -DANGLE_DIR=<dir> (or $ANGLE_DIR) holding "
                "lib/libEGL, lib/libGLESv2 and include/EGL/eglext_angle.h: build one with "
                "`make angle` / tools/angle/build-angle.sh <dir> (ANGLE_DIR='${ANGLE_DIR}')")
        else ()
            message(WARNING "macOS without ANGLE (ANGLE_DIR='${ANGLE_DIR}'): falling back to Apple's deprecated "
                "OpenGL 4.1. Build ANGLE (Metal) with `make angle` and reconfigure with ANGLE_DIR=<dir>.")
        endif ()
    endif ()
    if (KRUNKNATIVE_GL_ANGLE)
        add_subdirectory(client/lib/glad_gles)
        get_filename_component(ANGLE_LIB_DIR ${ANGLE_GLESV2_LIBRARY} DIRECTORY)
        message(STATUS "GL backend: ANGLE (OpenGL ES 3.0) from ${ANGLE_LIB_DIR}")
        # GLFW dlopens EGL/GLESv2 itself: point it at ANGLE's (already loaded through the client's
        # link to libEGL), never the system libEGL.so.1.
        if (APPLE)
            target_compile_definitions(glfw PRIVATE _GLFW_EGL_LIBRARY="@rpath/libEGL.dylib" _GLFW_GLESV2_LIBRARY="@rpath/libGLESv2.dylib")
            file(GLOB ANGLE_RUNTIME_FILES ${ANGLE_LIB_DIR}/*.dylib ${ANGLE_LIB_DIR}/*.json)
        else ()
            target_compile_definitions(glfw PRIVATE _GLFW_EGL_LIBRARY="libEGL.so" _GLFW_GLESV2_LIBRARY="libGLESv2.so")
            file(GLOB ANGLE_RUNTIME_FILES ${ANGLE_LIB_DIR}/*.so ${ANGLE_LIB_DIR}/*.so.* ${ANGLE_LIB_DIR}/*.json)
        endif ()
        # ANGLE runtime (libEGL, libGLESv2, SwiftShader Vulkan ICD when built) next to the binaries.
        add_custom_target(angle_runtime
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ANGLE_RUNTIME_FILES} ${CMAKE_CURRENT_BINARY_DIR}
            COMMENT "Copying ANGLE runtime libraries next to the client")
    else ()
        message(STATUS "GL backend: desktop OpenGL")
    endif ()
    # Links `target` to the selected GL flavour: loader, KN_GLES defines, ANGLE libEGL + rpath.
    function(krunknative_link_gl target)
        if (KRUNKNATIVE_GL_ANGLE)
            target_link_libraries(${target} PRIVATE glad_gles ${ANGLE_EGL_LIBRARY})
            target_include_directories(${target} PRIVATE ${ANGLE_INCLUDE_DIR})
            target_compile_definitions(${target} PRIVATE KRUNKNATIVE_GL_ANGLE=1)
            add_dependencies(${target} angle_runtime)
            # Only the binary's own directory: no absolute ANGLE_DIR path in shipped binaries.
            if (APPLE)
                set_target_properties(${target} PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@executable_path")
            else ()
                set_target_properties(${target} PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
            endif ()
        else ()
            target_link_libraries(${target} PRIVATE glad)
        endif ()
    endfunction ()

    add_subdirectory(server/lib/replxx)

    add_subdirectory(shared/lib/cJSON)
    add_subdirectory(shared/lib/pcg_basic)

    # QuickJS (client/lib/quickjs: Fabrice Bellard's release pinned in its VERSION, MIT
    # LICENSE; https://bellard.org/quickjs/quickjs-2026-06-04.tar.xz, sha256
    # b376e839b322978313d929fd20663b11ba58b75df5a46c126dd19ea2fa70ad2a, the engine's sources
    # copied unmodified; to bump, replace them and VERSION together): the native client's sandbox for the official Krunker servers' CHEAT_CHECK
    # scripts (client/src/net/krunker_cheat_qjs.c). The engine only, without quickjs-libc
    # (no std/os modules). Client-side only: never link it into server/ or shared/
    # targets; the web build evals in the page and does not compile it.
    add_library(kn_quickjs STATIC
        client/lib/quickjs/quickjs.c client/lib/quickjs/dtoa.c client/lib/quickjs/libregexp.c
        client/lib/quickjs/libunicode.c client/lib/quickjs/cutils.c)
    file(STRINGS client/lib/quickjs/VERSION KN_QUICKJS_VERSION LIMIT_COUNT 1)
    target_compile_definitions(kn_quickjs PRIVATE _GNU_SOURCE CONFIG_VERSION="${KN_QUICKJS_VERSION}")
    target_link_libraries(kn_quickjs PUBLIC Threads::Threads m)
    if (NOT MSVC)
        # upstream's flags: signed overflow wraps; -O2 like opus (unoptimised it is several times
        # slower, which eats into the per-challenge time limit); vendored code, warnings off
        target_compile_options(kn_quickjs PRIVATE -fwrapv -O2 -w)
    endif ()

    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        set(CMAKE_C_FLAGS --static)

        set(CLIENT_BINARY client)
        list(APPEND CLIENT_SOURCES client/win.rc)

        set(SERVER_BINARY server)
    endif ()

    link_libraries(cJSON pcg_basic)

    # Shared game/engine core compiled once as a static library instead of recompiled
    # into every test executable (cuts ~15,000 duplicate Ninja compile steps).
    add_library(kn_shared STATIC ${SHARED_HEADERS} ${SHARED_SOURCES})
    target_include_directories(kn_shared PUBLIC shared/include)
    target_link_libraries(kn_shared PUBLIC cJSON pcg_basic m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(kn_shared PUBLIC ws2_32)
    endif ()

    # Headless GPU mode (client/include/headless.h: KRUNKNATIVE_HEADLESS=1 / --headless):
    # an EGL context on a device display, no X11/Wayland window. Linux with libEGL only
    # (libglvnd: NVIDIA's and Mesa's EGL vendors); without it the mode reports itself unavailable.
    # With KRUNKNATIVE_GL_BACKEND=angle the EGL is ANGLE's on every platform (macOS included).
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT KRUNKNATIVE_GL_ANGLE)
        set(OpenGL_GL_PREFERENCE GLVND)
        find_package(OpenGL COMPONENTS EGL)
        if (NOT TARGET OpenGL::EGL)
            message(STATUS "Headless: libEGL/EGL headers not found; KRUNKNATIVE_HEADLESS is unavailable")
        endif ()
    endif ()
    function(krunknative_link_headless target)
        if (KRUNKNATIVE_GL_ANGLE)
            target_compile_definitions(${target} PRIVATE KRUNKNATIVE_HEADLESS_EGL=1) # libEGL: krunknative_link_gl
        elseif (TARGET OpenGL::EGL)
            target_link_libraries(${target} PRIVATE OpenGL::EGL)
            target_compile_definitions(${target} PRIVATE KRUNKNATIVE_HEADLESS_EGL=1)
        endif ()
    endfunction ()

    # CLIENT
    add_executable(${CLIENT_BINARY} ${CLIENT_HEADERS} ${CLIENT_SOURCES} ${SHARED_HEADERS} ${SHARED_SOURCES}
                   sdk/include/kn_sdk_client.h sdk/src/kn_sdk_client.c)
    if (KN_X86_64_ASM_ENABLED)
        target_sources(${CLIENT_BINARY} PRIVATE client/src/asm/kn_client_x86_64.S)
    endif ()
    target_compile_definitions(${CLIENT_BINARY} PRIVATE KRUNKNATIVE_CLIENT)
    if (KN_SDK_EMBED)
        target_compile_definitions(${CLIENT_BINARY} PRIVATE KN_SDK_EMBED=1)
        target_sources(${CLIENT_BINARY} PRIVATE sdk/src/kn_sdk_embed_stubs.c)
    else ()
        target_sources(${CLIENT_BINARY} PRIVATE client/lib/ufbx/ufbx.c) # FBX class models (client/src/fbx_gltf.c; ufbx lives in client/lib)
    endif ()
    target_link_libraries(${CLIENT_BINARY} PRIVATE glfw freetype kn_build_info Threads::Threads m)
    # the offline sandbox server (server_sandbox.h): the server core + its no-network backend
    target_sources(${CLIENT_BINARY} PRIVATE ${SERVER_CORE_STANDALONE_SOURCES})
    target_link_libraries(${CLIENT_BINARY} PRIVATE kn_server_core)
    target_link_libraries(${CLIENT_BINARY} PRIVATE kn_quickjs) # krunker_cheat_qjs.c
    if (KN_WEBVIEW_GTK) # the captcha webview (KN_WEBVIEW above); PRIVATE: GTK's includes stay in kn_webview
        add_library(kn_webview STATIC client/src/ui/kn_webview.c client/include/kn_webview.h)
        target_include_directories(kn_webview PRIVATE client/include)
        target_compile_definitions(kn_webview PRIVATE KN_WEBVIEW=1)
        target_link_libraries(kn_webview PRIVATE PkgConfig::KN_WEBKITGTK)
        target_link_libraries(${CLIENT_BINARY} PRIVATE kn_webview)
        # kn_webview_live_test (client/tests/kn_webview_live_test.c): the challenge in the game UI and in its window,
        # run against a stub page under a private display (xvfb-run -a); not a ctest (it needs a display)
        add_executable(kn_webview_live_test client/tests/kn_webview_live_test.c)
        target_include_directories(kn_webview_live_test PRIVATE client/include)
        target_link_libraries(kn_webview_live_test PRIVATE kn_webview PkgConfig::KN_WEBKITGTK Threads::Threads)
    elseif (KN_WEBVIEW_WV2) # the captcha webview on Windows (WebView2's C interface; the SDK's header, the EventToken shim)
        add_library(kn_webview STATIC client/src/ui/kn_webview.c client/include/kn_webview.h)
        target_include_directories(kn_webview PRIVATE client/include client/src/ui/kn_webview_compat "${KN_WEBVIEW2_DIR}/include")
        target_compile_definitions(kn_webview PRIVATE KN_WEBVIEW=1)
        target_link_libraries(kn_webview PRIVATE ole32 uuid shell32 user32)
        target_link_libraries(${CLIENT_BINARY} PRIVATE kn_webview)
    endif ()
    if (KN_WEBVIEW_WK) # the captcha webview on macOS (KN_WEBVIEW above): kn_webview.c's WKWebView section, in client_bin
        target_compile_definitions(${CLIENT_BINARY} PRIVATE KN_WEBVIEW=1)
        target_link_libraries(${CLIENT_BINARY} PRIVATE "-framework WebKit" "-framework Network" "-framework Cocoa")
        # kn_webview_live_test on macOS: the same run as on Linux (client/tests/kn_webview_live_test.c, no display needed)
        add_executable(kn_webview_live_test client/tests/kn_webview_live_test.c client/src/ui/kn_webview.c)
        target_include_directories(kn_webview_live_test PRIVATE client/include)
        target_compile_definitions(kn_webview_live_test PRIVATE KN_WEBVIEW=1)
        target_link_libraries(kn_webview_live_test PRIVATE "-framework WebKit" "-framework Network" "-framework Cocoa" Threads::Threads)
    endif ()
    krunknative_link_gl(${CLIENT_BINARY})
    # miniaudio (client/src/miniaudio.c) loads its audio backends with dlopen().
    target_link_libraries(${CLIENT_BINARY} PRIVATE ${CMAKE_DL_LIBS})
    # voice chat (client/src/voice.c): the vendored libopus, linked statically on every platform
    krunknative_add_opus()
    target_link_libraries(${CLIENT_BINARY} PRIVATE opus)
    target_compile_definitions(${CLIENT_BINARY} PRIVATE KRUNKNATIVE_HAVE_OPUS=1)
    krunknative_link_headless(${CLIENT_BINARY})
    target_include_directories(${CLIENT_BINARY} PRIVATE client/include sdk/include)
    # the map editor AI panel's tools (tools/editor-mcp, in-process: client/src/editor/editor_ai_tools.c);
    # POSIX only like kn_editor_mcp (a Windows client offers the AI chat without the editor tools)
    if (NOT WIN32 AND NOT KN_SDK_EMBED)
        include(tools/editor-mcp/core.cmake)
        kn_editor_mcp_embed(${CLIENT_BINARY})
    endif ()
    # Optional TLS for the backend client (client/src/net/backend_native.c: https:// auth service
    # and server finder, wss:// social socket). Without OpenSSL only http:// / ws:// work.
    find_package(OpenSSL COMPONENTS SSL Crypto QUIET)
    # KRUNKNATIVE_TLS_STATIC (with -DOPENSSL_USE_STATIC_LIBS=TRUE: the polyfilled Linux and the
    # macOS packages, tools/release/build-client-linux.sh / build-client.sh): the static libssl runs
    # on other systems, so client_bin and kn_launcher (client/src/net/http_conn.c) neither load their
    # openssl.cnf nor rely on the build host's OPENSSLDIR for the CA store.
    option(KRUNKNATIVE_TLS_STATIC "Client TLS: static OpenSSL for portable packages (no system openssl.cnf, probe the CA bundle)" OFF)
    if (OpenSSL_FOUND AND NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(${CLIENT_BINARY} PRIVATE OpenSSL::SSL OpenSSL::Crypto)
        target_compile_definitions(${CLIENT_BINARY} PRIVATE KRUNKNATIVE_HAVE_TLS=1)
        # the alt vault's master key in the login Keychain (client/src/alt/alt_keystore.c)
        if (APPLE)
            target_link_libraries(${CLIENT_BINARY} PRIVATE "-framework Security" "-framework CoreFoundation")
        endif ()
        if (KRUNKNATIVE_TLS_STATIC)
            target_compile_definitions(${CLIENT_BINARY} PRIVATE KRUNKNATIVE_TLS_STATIC=1)
        endif ()
    else ()
        message(STATUS "Client: OpenSSL (libssl) not found; the backend client is http:// only")
    endif ()

    # Client updates (launcher/, doc/backend.md "Client updates"): the menu's Outdated check reads
    # the updates manifest itself (launcher/src/update_core.c + http_fetch.c, WinHTTP on Windows)
    # and "Update now" restarts through the launcher (install.c / fs.c: kn_proc_spawn_detached).
    set(KN_UPDATE_CLIENT_SOURCES launcher/src/update_core.c launcher/src/http_fetch.c launcher/src/fs.c launcher/src/install.c)
    target_sources(${CLIENT_BINARY} PRIVATE ${KN_UPDATE_CLIENT_SOURCES})
    target_include_directories(${CLIENT_BINARY} PRIVATE launcher/include)

    if (KRUNKNATIVE_HTML_ENGINE)
        # HTML UI (in-house engine): Lexbor + engine/*.c + html_ui.c + html_dom_core.c,
        # KRUNKNATIVE_HTML_ENGINE=1 on the whole client target.
        add_subdirectory(client/lib/lexbor)
        krunknative_add_html_sources(${CLIENT_BINARY} ENGINE SOURCES html_ui.c html_dom_core.c)
        target_sources(${CLIENT_BINARY} PRIVATE ${HTML_ENGINE_SOURCES} ${HTML_ENGINE_HEADERS})
        target_link_libraries(${CLIENT_BINARY} PRIVATE lexbor)
    else ()
        # No HTML UI: no-op DOM ops and backend, html_ui_available() == 0.
        message(STATUS "HTML UI: KRUNKNATIVE_HTML_ENGINE is OFF; building the client without it (stub.c)")
        krunknative_add_html_sources(${CLIENT_BINARY} SOURCES html_ui.c html_dom_core.c stub.c)
    endif ()

    # SERVER: the core library + server_bin's network frontend
    add_library(kn_server_core STATIC ${SERVER_CORE_SOURCES} ${SERVER_HEADERS})
    target_include_directories(kn_server_core PUBLIC server/include)
    target_link_libraries(kn_server_core PUBLIC kn_build_info Threads::Threads m)

    add_executable(${SERVER_BINARY} ${SERVER_HEADERS} ${SERVER_SOURCES} ${SHARED_HEADERS} ${SHARED_SOURCES})
    if (KN_X86_64_ASM_ENABLED)
        target_sources(${SERVER_BINARY} PRIVATE server/src/asm/kn_server_x86_64.S)
    endif ()
    target_compile_definitions(${SERVER_BINARY} PRIVATE KRUNKNATIVE_SERVER)
    target_link_libraries(${SERVER_BINARY} PRIVATE kn_server_core replxx Threads::Threads m)
    target_include_directories(${SERVER_BINARY} PRIVATE server/include)
    # https:// for the finder heartbeat and central auth hasJoined (server/src/http_client.c);
    # without libcurl server_bin only speaks plain http:// to them.
    # KN_CURL_DEPS: what a static libcurl.a needs at link time (the polyfilled server: its static libssl,
    # libcrypto, libz, -ldl -lpthread; tools/release/build-client-linux.sh). Empty for a shared libcurl.
    set(KN_CURL_DEPS "" CACHE STRING "libraries libcurl needs when it is linked statically")
    find_package(CURL QUIET)
    if (CURL_FOUND)
        target_link_libraries(${SERVER_BINARY} PRIVATE CURL::libcurl ${KN_CURL_DEPS})
        target_compile_definitions(${SERVER_BINARY} PRIVATE KRUNKNATIVE_HAVE_CURL=1)
    endif ()

    # kn_rentd: the rented servers' supervisor on a game host (doc/v10/rented-servers.md). POSIX only (fork / exec).
    if (NOT WIN32)
        add_executable(kn_rentd server/src/rentd.c server/src/rentd_core.c server/src/http_client.c server/include/rentd.h)
        target_include_directories(kn_rentd PRIVATE server/include)
        target_link_libraries(kn_rentd PRIVATE cJSON Threads::Threads)
        if (CURL_FOUND)
            target_link_libraries(kn_rentd PRIVATE CURL::libcurl ${KN_CURL_DEPS})
            target_compile_definitions(kn_rentd PRIVATE KRUNKNATIVE_HAVE_CURL=1)
        endif ()
        add_executable(rentd_test server/tests/rentd_test.c server/src/rentd_core.c)
        target_include_directories(rentd_test PRIVATE server/include)
        target_link_libraries(rentd_test PRIVATE cJSON)
        add_test(NAME rentd_test COMMAND rentd_test)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if (Python3_FOUND)
            # the process loop against a fake agent API and a fake server_bin: start, restart on a new generation,
            # crash restart, stop on expiry, the status posts
            add_test(NAME rentd_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/server/tests/rentd_e2e.py $<TARGET_FILE:kn_rentd>)
            set_tests_properties(rentd_e2e PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        endif ()
    endif ()

    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(${CLIENT_BINARY} PRIVATE ws2_32 winhttp)
        target_link_libraries(${SERVER_BINARY} PRIVATE ws2_32)
        target_link_libraries(kn_server_core PUBLIC ws2_32)
        # client.exe is a GUI-subsystem program (-mwindows): started by the launcher or double-clicked it
        # opens no console window. Its output goes to the terminal it was started from, or to a log file
        # (kn_console_init, launcher/src/install.c). server.exe stays a console program.
        set_property(TARGET ${CLIENT_BINARY} PROPERTY WIN32_EXECUTABLE ON)
    endif ()

    # LAUNCHER (launcher/, doc/backend.md "Client updates"): what players start. It updates the
    # executables + ui/ and syncs the game content from the updates server, then runs runtime/client_bin.
    # Output: BoxOffice (BoxOffice.exe, a GUI-subsystem exe), next to runtime/ in packages.
    # Same GL backend, FreeType and OpenSSL as client_bin, no other runtime dependency.
    set(LAUNCHER_SOURCES
        launcher/src/launcher.c launcher/src/launcher_ui.c launcher/src/launcher_ui.h
        launcher/src/update_core.c launcher/src/http_fetch.c launcher/src/archive.c launcher/src/fs.c
        launcher/src/install.c launcher/src/assets_sync.c
        client/src/net/http_conn.c client/src/net/http_proxy.c client/src/headless.c client/src/png_write.c client/src/stb_image.c
        shared/src/auth_join.c)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        list(APPEND LAUNCHER_SOURCES client/win.rc) # the exe icon + "Krunker Box Office" version info
    endif ()
    add_executable(kn_launcher WIN32 ${LAUNCHER_SOURCES})
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        set_target_properties(kn_launcher PROPERTIES OUTPUT_NAME BoxOffice)
        target_link_libraries(kn_launcher PRIVATE winhttp)
    else ()
        set_target_properties(kn_launcher PROPERTIES OUTPUT_NAME BoxOffice)
    endif ()
    target_include_directories(kn_launcher PRIVATE launcher/include client/include shared/include)
    target_link_libraries(kn_launcher PRIVATE glfw freetype kn_build_info Threads::Threads m)
    krunknative_link_gl(kn_launcher)
    krunknative_link_headless(kn_launcher)
    if (OpenSSL_FOUND AND NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(kn_launcher PRIVATE OpenSSL::SSL OpenSSL::Crypto)
        target_compile_definitions(kn_launcher PRIVATE KRUNKNATIVE_HAVE_TLS=1)
        if (KRUNKNATIVE_TLS_STATIC)
            target_compile_definitions(kn_launcher PRIVATE KRUNKNATIVE_TLS_STATIC=1)
        endif ()
    endif ()
    target_link_libraries(kn_launcher PRIVATE ${CMAKE_DL_LIBS})

    # TESTS
    add_executable(proc_input_test shared/tests/proc_input_test.c)
    target_link_libraries(proc_input_test PRIVATE kn_shared)
    target_link_libraries(proc_input_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(proc_input_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # knet UDP transport (shared/src/knet.c only: no game code, no sockets)
    add_executable(knet_test shared/include/knet.h shared/src/knet.c shared/tests/knet_test.c)

    # KNW1 worker binary wire protocol (shared/src/kn_wire.c: LZ4-block + typed TLV framing)
    add_executable(kn_wire_test shared/include/kn_wire.h shared/src/kn_wire.c shared/tests/kn_wire_test.c)
    target_include_directories(kn_wire_test PRIVATE shared/include)
    add_test(NAME kn_wire_test COMMAND kn_wire_test)

    # ASM + SIMD128 kernel parity/benchmark tests (shared, client, server).
    if (EXISTS ${CMAKE_SOURCE_DIR}/tests/test_kn_asm_shared.c)
        add_executable(test_kn_asm_shared tests/test_kn_asm_shared.c)
        if (KN_X86_64_ASM_ENABLED)
            target_sources(test_kn_asm_shared PRIVATE
                shared/src/asm/kn_math_x86_64.S
                shared/src/asm/kn_physics_x86_64.S
                shared/src/asm/kn_net_dsp_x86_64.S)
        endif ()
        target_link_libraries(test_kn_asm_shared PRIVATE kn_shared m)
        target_include_directories(test_kn_asm_shared PRIVATE shared/include)
        add_test(NAME test_kn_asm_shared COMMAND test_kn_asm_shared)
    endif ()

    if (EXISTS ${CMAKE_SOURCE_DIR}/tests/test_kn_client_asm.c AND EXISTS ${CMAKE_SOURCE_DIR}/client/src/asm/kn_client_simd.c)
        add_executable(test_kn_client_asm tests/test_kn_client_asm.c client/src/asm/kn_client_simd.c)
        target_compile_definitions(test_kn_client_asm PRIVATE KN_CLIENT_ASM_TEST)
        target_include_directories(test_kn_client_asm PRIVATE client/include shared/include)
        if (KN_X86_64_ASM_ENABLED)
            target_sources(test_kn_client_asm PRIVATE client/src/asm/kn_client_x86_64.S)
        endif ()
        target_link_libraries(test_kn_client_asm PRIVATE m)
        add_test(NAME test_kn_client_asm COMMAND test_kn_client_asm)
    endif ()

    if (EXISTS ${CMAKE_SOURCE_DIR}/tests/test_kn_server_asm.c)
        add_executable(test_kn_server_asm tests/test_kn_server_asm.c)
        target_include_directories(test_kn_server_asm PRIVATE shared/include server/include)
        if (KN_X86_64_ASM_ENABLED)
            target_sources(test_kn_server_asm PRIVATE shared/src/asm/kn_math_x86_64.S server/src/asm/kn_server_x86_64.S)
        endif ()
        target_link_libraries(test_kn_server_asm PRIVATE kn_shared m)
        add_test(NAME test_kn_server_asm COMMAND test_kn_server_asm)
    endif ()

    # KNWP2 neural/adaptive + structural + tANS wire protocol (shared/src/knwp2.c)
    add_executable(knwp2_wire_test shared/include/knwp2.h shared/src/knwp2.c shared/tests/knwp2_wire_test.c)
    target_include_directories(knwp2_wire_test PRIVATE shared/include)
    add_test(NAME knwp2_wire_test COMMAND knwp2_wire_test)

    # K2B2 x86-64 AVX2/BMI2 LZ77 + 4-way tANS + long-range dedup codec
    add_executable(test_kn_k2b2 tests/test_kn_k2b2.c shared/src/kn_k2b2.c)
    target_include_directories(test_kn_k2b2 PRIVATE shared/include)
    if (KN_X86_64_ASM_ENABLED)
        target_sources(test_kn_k2b2 PRIVATE shared/src/asm/kn_k2b2_x86_64.S)
    endif ()
    if (NOT WIN32)
        target_link_libraries(test_kn_k2b2 PRIVATE pthread)
    endif ()
    add_test(NAME test_kn_k2b2 COMMAND test_kn_k2b2)

    add_executable(kn_k2b2 tools/kn_k2b2_cli.c shared/src/kn_k2b2.c)
    target_include_directories(kn_k2b2 PRIVATE shared/include)
    if (KN_X86_64_ASM_ENABLED)
        target_sources(kn_k2b2 PRIVATE shared/src/asm/kn_k2b2_x86_64.S)
    endif ()
    if (NOT WIN32)
        target_link_libraries(kn_k2b2 PRIVATE pthread)
    endif ()

    # Embeddable KrunkNative Server SDK static library (zero sockets, zero GL) + unit test
    add_library(kn_sdk_server STATIC
        sdk/include/kn_sdk.h
        sdk/src/kn_sdk_server.c
        ${SHARED_SOURCES}
        ${SERVER_CORE_SOURCES}
        ${SERVER_CORE_STANDALONE_SOURCES})
    target_include_directories(kn_sdk_server PUBLIC
        ${CMAKE_SOURCE_DIR}/sdk/include
        PRIVATE
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_SOURCE_DIR}/server/include)
    target_compile_definitions(kn_sdk_server PRIVATE KN_SDK_THREAD_LOCAL=1)
    target_link_libraries(kn_sdk_server PUBLIC kn_build_info m)
    if (WIN32)
        target_link_libraries(kn_sdk_server PUBLIC ws2_32 pthread)
    else ()
        target_link_libraries(kn_sdk_server PUBLIC pthread)
    endif ()

    add_executable(kn_sdk_test sdk/tests/kn_sdk_test.c)
    target_link_libraries(kn_sdk_test PRIVATE kn_sdk_server)
    add_test(NAME kn_sdk_test COMMAND kn_sdk_test)

    add_executable(kn_sdk_client_test
        sdk/tests/kn_sdk_client_test.c
        sdk/src/kn_sdk_client.c
        shared/src/kn_wire.c)
    target_include_directories(kn_sdk_client_test PRIVATE sdk/include shared/include shared/lib/cJSON)
    target_link_libraries(kn_sdk_client_test PRIVATE cJSON m)
    add_test(NAME kn_sdk_client_test COMMAND kn_sdk_client_test)

    # Same-address-space holyWisp app module (libkrunknative_hw.so) + dlopen unit test
    if (NOT WIN32)
        set_target_properties(kn_sdk_server kn_build_info kn_klog cJSON pcg_basic PROPERTIES
            POSITION_INDEPENDENT_CODE ON)
        add_library(krunknative_hw SHARED
            sdk/src/kn_holywisp_module.c
            sdk/src/kn_krunkbox.c
            sdk/include/kn_krunkbox.h)
        target_include_directories(krunknative_hw PRIVATE
            ${CMAKE_SOURCE_DIR}/sdk/include
            ${CMAKE_SOURCE_DIR}/shared/lib/cJSON)
        target_link_libraries(krunknative_hw PRIVATE kn_sdk_server kn_klog cJSON ${CMAKE_DL_LIBS} pthread m)
        if (OpenSSL_FOUND AND NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
            target_link_libraries(krunknative_hw PRIVATE OpenSSL::Crypto)
            target_compile_definitions(krunknative_hw PRIVATE KRUNKNATIVE_HAVE_TLS=1)
        endif ()

        add_executable(kn_holywisp_test sdk/tests/kn_holywisp_test.c)
        target_include_directories(kn_holywisp_test PRIVATE ${CMAKE_SOURCE_DIR}/shared/lib/cJSON)
        target_link_libraries(kn_holywisp_test PRIVATE cJSON ${CMAKE_DL_LIBS} pthread m)
        set_target_properties(kn_holywisp_test PROPERTIES ENABLE_EXPORTS ON)
        target_compile_definitions(kn_holywisp_test PRIVATE KN_HW_SO_PATH="$<TARGET_FILE:krunknative_hw>")
        add_dependencies(kn_holywisp_test krunknative_hw)
        add_test(NAME kn_holywisp_test COMMAND kn_holywisp_test)
    endif ()

    # game ids and their short ?game= link form (shared/src/server_names.c: brain + client)
    add_executable(server_names_test shared/include/server_names.h shared/src/server_names.c shared/tests/server_names_test.c)
    add_test(NAME server_names_test COMMAND server_names_test)

    # map YouTube video ids (shared/src/youtube_link.c: kn_brain stores them, the client links them)
    add_executable(youtube_link_test shared/include/youtube_link.h shared/src/youtube_link.c shared/tests/youtube_link_test.c)
    target_include_directories(youtube_link_test PRIVATE shared/include)
    add_test(NAME youtube_link_test COMMAND youtube_link_test)

    # official Krunker socket codec (shared/src/krunker_proto.c: msgpack + ahNum trailer, no I/O).
    # Built with ASan + UBSan whenever the toolchain links them: its malformed-frame and fuzz cases
    # are meant to run sanitized.
    # Also the runtime KrunkerBuild (shared/src/krunker_build_live.c): the compiled build, a published
    # build.json's (parse, shape refusals, the manifest's hash pin) and the codec speaking it.
    add_executable(krunker_proto_test shared/include/krunker_proto.h shared/include/krunker_build.h
        shared/include/krunker_build_live.h shared/src/krunker_proto.c shared/src/krunker_build_live.c shared/src/auth_join.c
        shared/tests/krunker_proto_test.c)
    target_link_libraries(krunker_proto_test PRIVATE m)
    target_compile_definitions(krunker_proto_test PRIVATE KN_SOURCE_DIR="${CMAKE_SOURCE_DIR}") # tools/krunker/build.json
    if (NOT WIN32)
        include(CheckCSourceCompiles)
        set(CMAKE_REQUIRED_FLAGS "-fsanitize=address,undefined")
        check_c_source_compiles("int main(void) { return 0; }" KRUNKNATIVE_HAVE_ASAN_UBSAN)
        unset(CMAKE_REQUIRED_FLAGS)
        if (KRUNKNATIVE_HAVE_ASAN_UBSAN)
            target_compile_options(krunker_proto_test PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
            target_link_libraries(krunker_proto_test PRIVATE -fsanitize=address,undefined)
        endif ()
    endif ()
    add_test(NAME krunker_proto_test COMMAND krunker_proto_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # editor bus (shared/src/editor_bus.c: framing, scopes, tokens, unix socket + TCP fallback)
    add_executable(editor_bus_test shared/include/editor_bus.h shared/src/editor_bus.c shared/tests/editor_bus_test.c)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(editor_bus_test PRIVATE ws2_32)
    endif ()

    # config_test (map-logic WP-E): v7.1.4 custom game config against v7's own setupGameConfig /
    # applyConfig results (shared/tests/data/v7/config_cases.json), map config, sync, match votes
    add_executable(config_test shared/tests/config_test.c)
    target_link_libraries(config_test PRIVATE kn_shared)
    target_link_libraries(config_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(config_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # host_command_test (Host Game flow): the server_bin line the flow generates (shared/src/host_command.c);
    # --emit prints the lines server/tests/host_command_parse_test.py runs through server_bin
    add_executable(host_command_test shared/tests/host_command_test.c)
    target_link_libraries(host_command_test PRIVATE kn_shared)
    target_link_libraries(host_command_test PRIVATE m)
    add_test(NAME host_command_test COMMAND host_command_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(host_command_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # demo_test: the K.P.D demo file (shared/src/demo.c, doc/v10/replays.md): round trip, keyframes, suspect segments
    add_executable(demo_test shared/tests/demo_test.c)
    target_link_libraries(demo_test PRIVATE kn_shared)
    target_link_libraries(demo_test PRIVATE m)
    add_test(NAME demo_test COMMAND demo_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(demo_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    add_executable(class_spawn_test shared/tests/class_spawn_test.c)
    target_link_libraries(class_spawn_test PRIVATE kn_shared)
    target_link_libraries(class_spawn_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(class_spawn_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # weapons_v10_test / combat_test (WP-B): the Krunker v10.0.3 class / weapon / effect / streak / attachment /
    # upgrade tables against shared/tests/data/v10 (tools/kref/v10-fixtures.py from deob-10.0.3.js), and the
    # charge / hitbox / streak / effect maths
    # weapon_req_test (shared/src/game_config.c game_weapon_req, interact.c random_weapon): the game mode's weapon req
    # (customOnly: a custom game that is not comp or a dev; noComp), the spawn's Grappler and the random pickups' pool
    add_executable(weapon_req_test shared/tests/weapon_req_test.c)
    target_link_libraries(weapon_req_test PRIVATE kn_shared)
    target_link_libraries(weapon_req_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(weapon_req_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME weapon_req_test COMMAND weapon_req_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # network_sounds_test: config.networkSounds of v10.0.3 (shared/include/network_sounds.h) against
    # shared/tests/data/v10/networkSounds.json (and deob-10.0.3.js when present), the ids the bundle sends,
    # and every shipped map's trigger / SOUND_EMITTER sounds (the v3.1.1 and v7.1.4 maps among them)
    add_executable(network_sounds_test shared/tests/network_sounds_test.c)
    target_link_libraries(network_sounds_test PRIVATE kn_shared)
    target_link_libraries(network_sounds_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(network_sounds_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME network_sounds_test COMMAND network_sounds_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # zombies_test (map-logic WP-H): waves, power-ups, machines, perks, finiteAmmo, airdrops
    # junk_test: the Junk wallet's amounts (hundredths, the two-place text, parseFloat's reading; doc/v10/junk.md)
    add_executable(junk_test shared/tests/junk_test.c)
    target_link_libraries(junk_test PRIVATE kn_shared)
    target_link_libraries(junk_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(junk_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME junk_test COMMAND junk_test)
    # kill_pools_test: the v10.0.3 event kill pools (shared/src/kill_pools.c): getKillReward's weights, dilute / add,
    # the "nothing" share under 100, skin-only contents and endGame's min(kills, 30) draws (doc/v10/kill-pools.md)
    add_executable(kill_pools_test shared/tests/kill_pools_test.c)
    target_link_libraries(kill_pools_test PRIVATE kn_shared)
    target_link_libraries(kill_pools_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(kill_pools_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME kill_pools_test COMMAND kill_pools_test)
    # live_events_test: v10.0.3 config.events (shared/src/live_events.c): updateEventIndex, getActiveEvent's reveal, the
    # EVENT prefab's toggle, getItemByWeights and endGame's event reward (doc/v10/events.md)
    add_executable(live_events_test shared/tests/live_events_test.c)
    target_link_libraries(live_events_test PRIVATE kn_shared)
    target_link_libraries(live_events_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(live_events_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME live_events_test COMMAND live_events_test)
    add_executable(zombies_test shared/tests/zombies_test.c)
    target_link_libraries(zombies_test PRIVATE kn_shared)
    target_link_libraries(zombies_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(zombies_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # charge_grapple_test: the Charge Rifle charge / blast and the Grappler rope against v7.1.4
    # piss_test: the KrunkNative Piss's stream, puddles, caps and their SPAWNED_OBJ replication
    # nettspend_test: the KrunkNative Nettspend class, Purple Drank (puddle slow, the laced pour-up) and Money Spread
    # ruleset_test: the Krunker v10.0.3 ruleset, KN id ranges and the NET_PACKET_EXT envelope
    # hitboxes_test: the v10.0.2 posed hit boxes (shared/src/hitboxes.c) at known poses
    # v10_gameplay_test: the v10.0.2-only gameplay (Boulder, Compressor, Stalker rework, ranked rules)
    # flavor_gameplay_test: the product-flavor gameplay (Krunker Strike plays FRVR's tables; base unchanged)
    # strike_rules_test: Krunker Strike's rules (strike_rules.h) against tools/strike/strike_data.json
    # strike_economy_test: Krunker Strike's economy (strike_economy.h): catalogue, wheel odds, XP curve
    # flavor_storage_test: each flavor's native storage directory (Box Office unchanged, Strike its own)
    # raid_drops_test: Krunker v10.0.4 raid boss drops (shared/include/raid_drops.h): AI rarity chances, double drops, getItemByChance
    # raid_wiring_test: the raid drops in a real Game (ai.c ai_rewards, game_drop_skin, the Loot Drop, updateEventFlags,
    #   creditChallengeKill, KrunkScript AI.spawn rewards / challengeKey and getMatch().doubleRaidDrops)
    # candy_heist_test: Krunker v10.0.4 Candy Heist (shared/include/candy_heist.h): the candy count, the mode 37 config, the event defaults
    # krunker_regions_test: the Krunker v10.0.3 region table (shared/src/krunker_regions.c): the dropdown's order,
    #   dedicated-only ids, names, the nearest-region rule (lowest ping, then great circle) and getRegion's ping URL
    foreach (wpb_test weapons_v10_test combat_test charge_grapple_test piss_test nettspend_test ruleset_test hitboxes_test v10_gameplay_test flavor_gameplay_test strike_rules_test strike_economy_test flavor_storage_test krunker_regions_test raid_drops_test raid_wiring_test candy_heist_test skin_stat_test)
        add_executable(${wpb_test} shared/tests/${wpb_test}.c)
        target_link_libraries(${wpb_test} PRIVATE kn_shared)
        target_link_libraries(${wpb_test} PRIVATE m)
        if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
            target_link_libraries(${wpb_test} PRIVATE ws2_32) # shared/src/net.c
        endif ()
    endforeach ()

    # recon_test: client prediction + server reconciliation over a simulated laggy link
    add_executable(recon_test shared/tests/recon_test.c)
    target_link_libraries(recon_test PRIVATE kn_shared)
    target_link_libraries(recon_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(recon_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # match_test: combat / kills / score / chat / round end through the shared game hooks
    add_executable(match_test shared/tests/match_test.c)
    target_link_libraries(match_test PRIVATE kn_shared)
    target_link_libraries(match_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(match_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # lagcomp_test: v3.1.1 storeState / fetchState lag compensation (hit with, miss without; window, selection)
    add_executable(lagcomp_test shared/tests/lagcomp_test.c)
    target_link_libraries(lagcomp_test PRIVATE kn_shared)
    target_link_libraries(lagcomp_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(lagcomp_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # input_bank_test: v10.0.7 inputBank (lag-switch bursts capped, honest frames and server stalls untouched)
    add_executable(input_bank_test shared/tests/input_bank_test.c)
    target_link_libraries(input_bank_test PRIVATE kn_shared)
    target_link_libraries(input_bank_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(input_bank_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # modes_test: every v3.1.1 game mode (scoring, objectives, picks, lives, win rules) with simulated players
    add_executable(modes_test shared/tests/modes_test.c)
    target_link_libraries(modes_test PRIVATE kn_shared)
    target_link_libraries(modes_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(modes_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # comp_ranked_test: v7.1.4 ranked rating rules and the comp lobby (lobbyPlayers, canSpawn)
    add_executable(comp_ranked_test shared/tests/comp_ranked_test.c)
    target_link_libraries(comp_ranked_test PRIVATE kn_shared)
    target_link_libraries(comp_ranked_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(comp_ranked_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # player_anim_test: v10.0.3 PLAYER_ANIM ("c") from the authority (shared/src/player_anim.c, players.playClip's
    # isServer branch): who gets a Jump / Melee clip of an animated class model (doc/v10/s2c-coverage.md)
    add_executable(player_anim_test shared/tests/player_anim_test.c)
    target_link_libraries(player_anim_test PRIVATE kn_shared)
    target_link_libraries(player_anim_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(player_anim_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME player_anim_test COMMAND player_anim_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # forfeit_test: the ranked team forfeit vote (shared/src/forfeit.c, v10 voteToForfeit)
    add_executable(forfeit_test shared/tests/forfeit_test.c)
    target_link_libraries(forfeit_test PRIVATE kn_shared)
    target_link_libraries(forfeit_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(forfeit_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # season_test: v7.1.4 seasons, the Battle Pass (levels, daily BPP cap, claims, skips), season
    # badges and the challenge contexts (shared/src/season.c, progression.c)
    add_executable(season_test shared/tests/season_test.c)
    target_link_libraries(season_test PRIVATE kn_shared)
    target_link_libraries(season_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(season_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # ai_test: v3.1.1 AI (map BOTs, behaviour, damage, sync, /summon /ais /kill, Traitor ghosts)
    add_executable(ai_test shared/tests/ai_test.c)
    target_link_libraries(ai_test PRIVATE kn_shared)
    target_link_libraries(ai_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(ai_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # bot_test: Krunker v7.1.4 bot players (shared/src/bots.c) and the bot_* console commands
    add_executable(bot_test shared/tests/bot_test.c)
    target_link_libraries(bot_test PRIVATE kn_shared)
    target_link_libraries(bot_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # bot_diversity_test: lobby population model, smooth challenge curve, anti-rubber-band lock, and 30 Hz sim
    add_executable(bot_diversity_test shared/tests/bot_diversity_test.c)
    target_link_libraries(bot_diversity_test PRIVATE kn_shared)
    target_link_libraries(bot_diversity_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_diversity_test PRIVATE ws2_32)
    endif ()

    # bot_aim_test: human-like aim model (latency, yaw/pitch speed cap, overshoot, distance/ang-vel error, perception rule)
    add_executable(bot_aim_test shared/tests/bot_aim_test.c)
    target_link_libraries(bot_aim_test PRIVATE kn_shared)
    target_link_libraries(bot_aim_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_aim_test PRIVATE ws2_32)
    endif ()

    # Preserve exact non-FMA left-to-right IEEE-754 float32 order matching Rust kr-bots PolicyNet::forward.
    if (CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        set_source_files_properties(shared/src/bot_policy.c PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
    endif ()

    # bot_policy_test: pure C11 KRBOT1 loader, negative tests, AC-01 perception invariant, and parity CLI
    add_executable(bot_policy_test shared/tests/bot_policy_test.c)
    target_link_libraries(bot_policy_test PRIVATE kn_shared)
    target_link_libraries(bot_policy_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_policy_test PRIVATE ws2_32)
    endif ()

    # bot_chat_test: bot chat (shared/src/bot_chat.c): the filter, templates, gg at match end, the AI hook, rate limits
    add_executable(bot_chat_test shared/tests/bot_chat_test.c)
    target_link_libraries(bot_chat_test PRIVATE kn_shared)
    target_link_libraries(bot_chat_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_chat_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # bot_objective_test: bots play the mode (shared/src/bot_objective.c) on Sandstorm: CTF, Hardpoint,
    # Domination, King of the Hill, Team Defender, Last Man Standing
    add_executable(bot_objective_test shared/tests/bot_objective_test.c)
    target_link_libraries(bot_objective_test PRIVATE kn_shared)
    target_link_libraries(bot_objective_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_objective_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    # defuse_test: v10.0.3 Defuse's bomb (shared/src/defuse.c) on Kanji: taking it, planting, interruptions,
    # the beeps, the explosion and defuse wins, a carrier's death, and a bot game that plants
    add_executable(defuse_test shared/tests/defuse_test.c)
    target_link_libraries(defuse_test PRIVATE kn_shared)
    target_link_libraries(defuse_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(defuse_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    # bot_stuck_test: every rotation map's spawns are routable on the nav grid, and six bots on a
    # fixed list of maps and modes never stay stuck (KN_STUCK_ALL=1: every rotation map and mode)
    add_executable(bot_stuck_test shared/tests/bot_stuck_test.c)
    target_link_libraries(bot_stuck_test PRIVATE kn_shared)
    target_link_libraries(bot_stuck_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_stuck_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    # map_drop_test: every catalogue map keeps every object its JSON lists (a wall the loader
    # drops is a missing wall); shared/tests/map_drop_test.c. Run from the source root (assets/).
    add_executable(map_drop_test shared/tests/map_drop_test.c)
    target_link_libraries(map_drop_test PRIVATE kn_shared)
    target_link_libraries(map_drop_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(map_drop_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME map_drop_test COMMAND map_drop_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # map_face_mask_test: the CUBE face switches of a raw "f" field, hex or list (shared/tests/map_face_mask_test.c).
    add_executable(map_face_mask_test shared/tests/map_face_mask_test.c)
    target_link_libraries(map_face_mask_test PRIVATE kn_shared)
    target_link_libraries(map_face_mask_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(map_face_mask_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME map_face_mask_test COMMAND map_face_mask_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # map_vivo_gap_test: the loader's objects around Vivo's wall-top gap (shared/tests/map_vivo_gap_test.c).
    # Run from the source root (assets/).
    add_executable(map_vivo_gap_test shared/tests/map_vivo_gap_test.c)
    target_link_libraries(map_vivo_gap_test PRIVATE kn_shared)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(map_vivo_gap_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    target_link_libraries(map_vivo_gap_test PRIVATE m)
    add_test(NAME map_vivo_gap_test COMMAND map_vivo_gap_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # vivo_floor_test: a player on Vivo's wall-top stack (shared/tests/vivo_floor_test.c) is supported at y 37.
    add_executable(vivo_floor_test shared/tests/vivo_floor_test.c)
    target_link_libraries(vivo_floor_test PRIVATE kn_shared)
    target_link_libraries(vivo_floor_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(vivo_floor_test PRIVATE ws2_32) # shared/src/net.c, editor_bus.c
    endif ()
    add_test(NAME vivo_floor_test COMMAND vivo_floor_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # nav_overlay_test (KrunkNative spectate overlay): the NET_EXT_KN_BOT_PATH body
    # (shared/src/bot_path_net.c fill / decode) and the GL-free overlay geometry
    # (client/src/nav_overlay_geom.c: route polyline, goal / target / last-known markers)
    add_executable(nav_overlay_test client/src/nav_overlay_geom.c client/include/nav_overlay_geom.h
 client/tests/nav_overlay_test.c)
    target_link_libraries(nav_overlay_test PRIVATE kn_shared)
    target_include_directories(nav_overlay_test PRIVATE client/include)
    target_link_libraries(nav_overlay_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(nav_overlay_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME nav_overlay_test COMMAND nav_overlay_test)
    # ent_bbox_test (Krunker v7.1.4 console ent_bbox): the GL-free movement-box geometry (client/src/ent_bbox_geom.c)
    # against the movement code's own boxes (shared/src/player.c player_object_movement_bounds / player_movement_bounds)
    add_executable(ent_bbox_test client/src/ent_bbox_geom.c client/include/ent_bbox_geom.h
 client/tests/ent_bbox_test.c)
    target_link_libraries(ent_bbox_test PRIVATE kn_shared)
    target_include_directories(ent_bbox_test PRIVATE client/include)
    target_link_libraries(ent_bbox_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(ent_bbox_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME ent_bbox_test COMMAND ent_bbox_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # prize_wheel_test (v10.0.3 map prize wheels): the spinner list, its GameObject and the type 9 prompt
    # (shared/src/map_spinners.c, interact.c) and the GL-free canvas layout (client/src/prize_wheel_geom.c)
    add_executable(prize_wheel_test client/src/prize_wheel_geom.c client/include/prize_wheel_geom.h
 client/tests/prize_wheel_test.c)
    target_link_libraries(prize_wheel_test PRIVATE kn_shared)
    target_include_directories(prize_wheel_test PRIVATE client/include)
    target_link_libraries(prize_wheel_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(prize_wheel_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME prize_wheel_test COMMAND prize_wheel_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # bot_move_test: bot locomotion (shared/src/bot_move.c): slide hop cadence and speed, no head
    # bumps under ceilings, no hops into walls / off ledges, a long run with the full AI
    add_executable(bot_move_test shared/tests/bot_move_test.c)
    target_link_libraries(bot_move_test PRIVATE kn_shared)
    target_link_libraries(bot_move_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(bot_move_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # target_select_test: player target selectors (shared/src/target_select.c: *, @me, @bots, @team,
    # Joel* ...) and the chat commands over them (god * / ungod * / give * / kick *, permissions)
    add_executable(target_select_test shared/tests/target_select_test.c)
    target_link_libraries(target_select_test PRIVATE kn_shared)
    target_link_libraries(target_select_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(target_select_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME target_select_test COMMAND target_select_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # navgen_test: the Krunker v7.1.4 generated nav mesh (shared/src/navgen.c) against v7's navgen.ts
    add_executable(navgen_test shared/tests/navgen_test.c)
    target_link_libraries(navgen_test PRIVATE kn_shared)
    target_link_libraries(navgen_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(navgen_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # spawn_test: v3.1.1 getSpawnPoint rules, distinct points for players spawning in one tick
    add_executable(spawn_test shared/tests/spawn_test.c)
    target_link_libraries(spawn_test PRIVATE kn_shared)
    target_link_libraries(spawn_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(spawn_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # sandbox_test: the offline sandbox server (server_sandbox.h) over the loopback transport
    add_executable(sandbox_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/sandbox_test.c)
    target_link_libraries(sandbox_test PRIVATE kn_shared)
    target_link_libraries(sandbox_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(sandbox_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # strike_sandbox_test: Krunker Strike in the offline sandbox, base vs FLAVOR_STRIKE (class pick, movement,
    # Assault Rifle damage / headshot / recoil, the hit test) against FRVR 1.37.2's numbers
    add_executable(strike_sandbox_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/strike_sandbox_test.c)
    target_link_libraries(strike_sandbox_test PRIVATE kn_shared)
    target_link_libraries(strike_sandbox_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(strike_sandbox_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # social_test (player-viewer WP-E part 2b): v7 chat / voice channels, multi-spray, taunts over the sandbox
    add_executable(social_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/social_test.c)
    target_link_libraries(social_test PRIVATE kn_shared)
    target_link_libraries(social_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(social_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    # skin_paint_wire_test (Krunker v10.0.3 paint, NET_PROTOCOL_PATCH 6): a painted owner's skins reach a joiner with their paint
    add_executable(skin_paint_wire_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/skin_paint_wire_test.c)
    target_link_libraries(skin_paint_wire_test PRIVATE kn_shared)
    target_link_libraries(skin_paint_wire_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(skin_paint_wire_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    # skin_copy_ids_test (v10.0.7 "<copyId>#<index>" slots, NET_EXT_KN_SKIN_COPY_IDS): the copy a slot names gives its paint,
    #   seed, style and wear to a joiner; a gone copy, another index's copy or no packet fall back to the plain-index rule
    add_executable(skin_copy_ids_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/skin_copy_ids_test.c)
    target_link_libraries(skin_copy_ids_test PRIVATE kn_shared)
    target_link_libraries(skin_copy_ids_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(skin_copy_ids_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME skin_copy_ids_test COMMAND skin_copy_ids_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    add_executable(votekick_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/votekick_test.c)
    target_link_libraries(votekick_test PRIVATE kn_shared)
    target_link_libraries(votekick_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(votekick_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    # trade_test (doc/v10/trade.md): the live trade's state machine (trade_session.c) and its server flow over the sandbox
    # (requests, the inventories, utrd / utrdc / atrd, the countdown, the settle, cancel / leave) with the brain frames faked
    # skin_counters_test: Krunker v10.0.4 counter skins on the server (server/src/skin_counters_server.c): the bases, countSkinStat
    #   on the worn counter, takeSkinStats (run from the repository root: assets/skins.json)
    add_executable(skin_counters_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/skin_counters_test.c)
    target_link_libraries(skin_counters_test PRIVATE kn_shared)
    target_link_libraries(skin_counters_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(skin_counters_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME skin_counters_test COMMAND skin_counters_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # skin_owner_test: v10.0.7 getSkins on the server (accounts_owns_skin, store_item_owner_match): the free items, a
    #   developer's every skin, creators / streamers / K.P.D / skin maker items (run from the repository root: assets/skins.json)
    add_executable(skin_owner_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/skin_owner_test.c)
    target_link_libraries(skin_owner_test PRIVATE kn_shared)
    target_link_libraries(skin_owner_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(skin_owner_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME skin_owner_test COMMAND skin_owner_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(trade_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/trade_test.c)
    target_link_libraries(trade_test PRIVATE kn_shared)
    target_link_libraries(trade_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(trade_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # object_manager_test: the KrunkNative Object Manager (F1 spawn menu) over the sandbox: extra
    # loadout weapons, pickups at the crosshair, permissions, rate limit, join sync; the Properties
    # tool's fields against the map editor's data model (client/src/editor/editor_model.c, GL-free)
    add_executable(object_manager_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/object_manager_test.c
 client/src/editor/editor_model.c client/src/editor/editor_data.c)
    target_link_libraries(object_manager_test PRIVATE kn_shared)
    target_include_directories(object_manager_test PRIVATE client/src/editor)
    target_link_libraries(object_manager_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(object_manager_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # weapons_audit_test: every v7 weapon through the class loadout, an Object Manager extra slot and
    # a dropped pickup over the sandbox (equip, ADS, fire, ammo, reloads, the special mechanics)
    add_executable(weapons_audit_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/weapons_audit_test.c)
    target_link_libraries(weapons_audit_test PRIVATE kn_shared)
    target_link_libraries(weapons_audit_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(weapons_audit_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # sandbox_config_test (map-logic WP-E): the offline sandbox plays a map's embedded config, its
    # players count as having an account; GAME_CONFIG / NETWORK_DATA only to protocol-1.3 peers
    add_executable(sandbox_config_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/sandbox_config_test.c)
    target_link_libraries(sandbox_config_test PRIVATE kn_shared)
    target_link_libraries(sandbox_config_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(sandbox_config_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # host_command_config_test (Host Game flow): --set gameserver.game.<var> reaches the game (server/src/config.c)
    add_executable(host_command_config_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/host_command_config_test.c)
    target_link_libraries(host_command_config_test PRIVATE kn_shared)
    target_link_libraries(host_command_config_test PRIVATE kn_server_core m)
    add_test(NAME host_command_config_test COMMAND host_command_config_test)

    # published_maps_test: published:<creator>/<name> server maps (server/src/published_maps.c): the
    # spec, v10's checks, the disk cache fallback and gameserver.maps (POSIX: setenv / getpid)
    if (NOT WIN32)
        add_executable(published_maps_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/published_maps_test.c)
        target_link_libraries(published_maps_test PRIVATE kn_shared)
        target_link_libraries(published_maps_test PRIVATE kn_server_core m)
        add_test(NAME published_maps_test COMMAND published_maps_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(host_command_config_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # ks_server_test: the KrunkScript server host (server/src/ks_server_host.c) over the sandbox
    add_executable(ks_server_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/ks_server_test.c)
    target_link_libraries(ks_server_test PRIVATE kn_shared)
    target_link_libraries(ks_server_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(ks_server_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # ks_storage_test (KrunkScript WP6): GAME.STORAGE / Save / Load Data on the offline store, the
    # kn_brain frames, KR rewards, ADMIN.ban
    add_executable(ks_storage_test ${SERVER_CORE_STANDALONE_SOURCES} server/tests/ks_storage_test.c)
    target_link_libraries(ks_storage_test PRIVATE kn_shared)
    target_link_libraries(ks_storage_test PRIVATE kn_server_core m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(ks_storage_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # triggers_test: the v7.1.4 trigger runtime (WP-C): events, conditions, actions, values, delays, chains,
    # costs, pickups, and every trigger of the v7-format custom maps
    add_executable(triggers_test shared/tests/triggers_test.c)
    target_link_libraries(triggers_test PRIVATE kn_shared)
    target_link_libraries(triggers_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(triggers_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # trigger_authority_test: map triggers / interact fire on an authority game only (is_local or a server)
    add_executable(trigger_authority_test shared/tests/trigger_authority_test.c)
    target_link_libraries(trigger_authority_test PRIVATE kn_shared)
    target_link_libraries(trigger_authority_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(trigger_authority_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # map_catalog_test: every v3.1.1 map (15 official + 21 community) loads, parses and plays
    add_executable(map_catalog_test shared/tests/map_catalog_test.c)
    target_link_libraries(map_catalog_test PRIVATE kn_shared)
    target_link_libraries(map_catalog_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(map_catalog_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # social_hub_test: the in-process hub's map search with no brain (social.c api_search): cat= as the brain's /api/search
    add_executable(social_hub_test shared/tests/social_hub_test.c)
    target_link_libraries(social_hub_test PRIVATE kn_shared)
    target_link_libraries(social_hub_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(social_hub_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    add_test(NAME strike_economy_test COMMAND strike_economy_test)
    add_test(NAME raid_drops_test COMMAND raid_drops_test)
    add_test(NAME raid_wiring_test COMMAND raid_wiring_test)
    add_test(NAME skin_stat_test COMMAND skin_stat_test) # v10.0.4 counter skins: countSkinStat on the authority
    add_test(NAME candy_heist_test COMMAND candy_heist_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # strike_maps_test: the Krunker Strike map pool (strike_maps.h): FRVR's seven map files load,
    # validate and play, and the catalogue swaps them in only under FLAVOR_STRIKE
    add_executable(strike_maps_test shared/tests/strike_maps_test.c)
    target_link_libraries(strike_maps_test PRIVATE kn_shared)
    target_link_libraries(strike_maps_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(strike_maps_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # map_v7_test (map-logic WP-A): the v7.1.4 map schema, prefab table, shims, round trip and validation
    add_executable(map_v7_test shared/tests/map_v7_test.c)
    target_link_libraries(map_v7_test PRIVATE kn_shared)
    target_link_libraries(map_v7_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(map_v7_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # map_v10_test: the Krunker v10.0.2 map format (doc/v10/map-format.md), and
    # the v7 dialect on the same input: prefabs 41 / 97 / 98, dyn, mp, shadowNB, archetypes,
    # entities, scripts.shared, botPaths walking, trigger condition 12 / actions 72-74 / 8 actions
    add_executable(map_v10_test shared/tests/map_v10_test.c)
    target_link_libraries(map_v10_test PRIVATE kn_shared)
    target_link_libraries(map_v10_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(map_v10_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # world_v7_test (map-logic WP-B): tris, terrain, BR zone, score / check points / resets, zones, PvP, moves, builds
    add_executable(world_v7_test shared/tests/world_v7_test.c)
    target_link_libraries(world_v7_test PRIVATE kn_shared)
    target_link_libraries(world_v7_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(world_v7_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # ramp_fix_test (v10.0.3 rampFix, "Solid Ramp Sides"): a flagged ramp's high side blocks a walker
    add_executable(ramp_fix_test shared/tests/ramp_fix_test.c)
    target_link_libraries(ramp_fix_test PRIVATE kn_shared)
    target_link_libraries(ramp_fix_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(ramp_fix_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # movement_scheme_test (v10.0.3 class movSch, doc/v10/movement-schemes.md): every movement scheme's motion,
    # SRM's keys, camType 1's fixed offset and the sendVals reconciliation
    add_executable(movement_scheme_test shared/tests/movement_scheme_test.c)
    target_link_libraries(movement_scheme_test PRIVATE kn_shared)
    target_link_libraries(movement_scheme_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(movement_scheme_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # atomic_sign_test: no SIGN collides (v10.0.4 noCol): Atomic object 833 and Site object 995 are walk-through, players at their spots fall
    add_executable(atomic_sign_test shared/tests/atomic_sign_test.c)
    target_link_libraries(atomic_sign_test PRIVATE kn_shared)
    target_link_libraries(atomic_sign_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(atomic_sign_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # player_pose_test (v10.0.3 player.pose, PLAYER_POSE "pz", bodyY, applyFreezeOthers): shared/src/player_pose.c
    add_executable(player_pose_test shared/tests/player_pose_test.c)
    target_link_libraries(player_pose_test PRIVATE kn_shared)
    target_link_libraries(player_pose_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(player_pose_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME player_pose_test COMMAND player_pose_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # ks_game_v1003_test (v10.0.3 KrunkScript): getMatch().started during the countdown, AI.spawn alwaysSync
    add_executable(ks_game_v1003_test shared/tests/ks_game_v1003_test.c)
    target_link_libraries(ks_game_v1003_test PRIVATE kn_shared)
    target_link_libraries(ks_game_v1003_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(ks_game_v1003_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # ai_floor_test (v10.0.3 "walking AI falling through the floor"): a walker stays on a flat floor
    add_executable(ai_floor_test shared/tests/ai_floor_test.c)
    target_link_libraries(ai_floor_test PRIVATE kn_shared)
    target_link_libraries(ai_floor_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(ai_floor_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # editor_serialize_test (doc/v7/editor.md WP1): the editor's GL-free data model
    # (client/src/editor/editor_model.c) against v7.1.4's own ObjectInstance serialization
    # (client/tests/data/editor_v7_golden.json) and import / export round trips over assets/maps
    add_executable(editor_serialize_test client/tests/editor_serialize_test.c client/src/editor/editor_model.c
                   client/src/editor/editor_model.h client/src/editor/editor_data.c client/src/editor/editor_data.h
                   client/src/editor/editor_script_lang.c shared/src/ks/ks_lex.c shared/src/ks/ks_parse.c
                   shared/src/ks/ks_check.c shared/src/ks/ks_api_table.c)
    target_include_directories(editor_serialize_test PRIVATE client/src/editor shared/include)
    target_link_libraries(editor_serialize_test PRIVATE cJSON m)
    enable_testing()
    add_test(NAME editor_serialize_test COMMAND editor_serialize_test ${CMAKE_SOURCE_DIR}
             --golden ${CMAKE_SOURCE_DIR}/doc/ref/krunker-v7.1.4/editor/inspector-edits.json # WP3: the inspector edits
             --maps ${CMAKE_SOURCE_DIR}/assets/maps/official) # v10.0.5: the official maps' "tris" survive import + export

    # editor_export_test (doc/v7/editor.md WP6): File > Export GLTF / Export MTL
    # (client/src/editor/editor_export.c, GL-free) against goldens and read back with fast_obj / cgltf
    add_executable(editor_export_test client/tests/editor_export_test.c client/src/editor/editor_export.c
                   client/src/editor/editor_export.h client/src/editor/editor_model.c client/src/editor/editor_data.c
                   client/src/fast_obj.c ${SHARED_SOURCES} ${SHARED_HEADERS})
    target_compile_definitions(editor_export_test PRIVATE ED_EXPORT_NO_EDITOR)
    target_include_directories(editor_export_test PRIVATE client/src/editor client/include shared/include)
    target_link_libraries(editor_export_test PRIVATE cJSON pcg_basic m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(editor_export_test PRIVATE ws2_32)
    endif ()
    add_test(NAME editor_export_test COMMAND editor_export_test ${CMAKE_SOURCE_DIR})

    # strike_assist_test: Krunker Strike's mobile aim assist / auto-fire core (client/src/strike_assist.c)
    # with FRVR 1.37.2's constants (strike_rules.h)
    add_executable(strike_assist_test client/src/strike_assist.c client/include/strike_assist.h
 client/tests/strike_assist_test.c)
    target_link_libraries(strike_assist_test PRIVATE kn_shared)
    target_include_directories(strike_assist_test PRIVATE client/include)
    target_link_libraries(strike_assist_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(strike_assist_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME strike_assist_test COMMAND strike_assist_test)

    # strike_hud_fx_test: Krunker Strike's damage numbers (the three Damage Number Display modes) and the
    # Dynamic crosshair's rules (client/src/ui/strike_hud_fx.c) against FRVR 1.37.2's bundle
    add_executable(strike_hud_fx_test client/src/ui/strike_hud_fx.c client/include/strike_hud_fx.h
 client/tests/strike_hud_fx_test.c)
    target_link_libraries(strike_hud_fx_test PRIVATE kn_shared)
    target_include_directories(strike_hud_fx_test PRIVATE client/include)
    target_link_libraries(strike_hud_fx_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(strike_hud_fx_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME strike_hud_fx_test COMMAND strike_hud_fx_test)

    # strike_notify_test: Krunker Strike's notification queue (client/src/ui/strike_notify_queue.c, FRVR's OI / Ag)
    add_executable(strike_notify_test client/src/ui/strike_notify_queue.c client/include/strike_notify.h
                   client/tests/strike_notify_test.c)
    target_include_directories(strike_notify_test PRIVATE client/include)
    add_test(NAME strike_notify_test COMMAND strike_notify_test)

    # krunker_link_test (client/include/krunker_net.h, KN_KRUNKER_OFFICIAL): the official-Krunker
    # packet translation (client/src/net/krunker_link.c) over the codec, no sockets
    add_executable(krunker_link_test client/tests/krunker_link_test.c client/src/net/krunker_link.c client/src/net/krunker_probe.c client/src/net/krunker_link_world.c client/src/net/krunker_link_lobby.c client/src/net/krunker_link_script.c client/src/net/krunker_link_prophunt.c client/src/net/krunker_link_s2c.c client/src/net/krunker_link_trade.c client/src/ui/player_names.c
                   client/src/net/krunker_altcha.c client/src/net/krunker_sounds.c shared/src/rules/v10/network_sounds_v10.c
                   shared/src/krunker_proto.c shared/src/krunker_build_live.c shared/src/auth_join.c shared/src/net_ext.c shared/src/progression.c
                   shared/src/season.c shared/src/voice.c shared/src/social.c shared/src/ks/ks_net_official.c)
    target_include_directories(krunker_link_test PRIVATE client/include shared/include)
    # Threads: on MinGW clock_gettime and pthread_mutex_* live in winpthread, which nothing else pulls in here
    target_link_libraries(krunker_link_test PRIVATE cJSON Threads::Threads m)
    target_compile_definitions(krunker_link_test PRIVATE KN_SOURCE_DIR="${CMAKE_SOURCE_DIR}") # tools/krunker/build.json (a live build)
    add_test(NAME krunker_link_test COMMAND krunker_link_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # krunker_social_test (client/include/krunker_social.h): the hub page's krunker.io social socket framing (msgpack +
    # ahNum, rpc, cpt / cptR) over the codec, no sockets
    add_executable(krunker_social_test client/tests/krunker_social_test.c client/src/net/krunker_social_wire.c client/src/net/krunker_altcha.c
                   shared/src/krunker_proto.c shared/src/krunker_build_live.c shared/src/auth_join.c)
    target_include_directories(krunker_social_test PRIVATE client/include shared/include)
    target_link_libraries(krunker_social_test PRIVATE cJSON Threads::Threads m)
    add_test(NAME krunker_social_test COMMAND krunker_social_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # kn_captcha_test (client/include/kn_captcha.h): Box Office's captcha in the client: the brain's ALTCHA challenge
    # fetched (a backend double), solved over frames by krunker_altcha.c, its payload the 1.0.6 widget's, the sign-in frame
    add_executable(kn_captcha_test client/tests/kn_captcha_test.c client/src/net/kn_captcha.c client/src/net/krunker_altcha.c
                   shared/src/auth_join.c)
    target_include_directories(kn_captcha_test PRIVATE client/include shared/include)
    target_link_libraries(kn_captcha_test PRIVATE cJSON Threads::Threads m)
    add_test(NAME kn_captcha_test COMMAND kn_captcha_test)

    # ranked_route_test (client/include/ranked_route.h): the Ranked popup's backend rule (the connected server's)
    add_executable(ranked_route_test client/tests/ranked_route_test.c client/src/net/ranked_route.c)
    target_include_directories(ranked_route_test PRIVATE client/include shared/include)
    add_test(NAME ranked_route_test COMMAND ranked_route_test)
    # app_backend_test (client/include/app_backend.h): the backend session across the windows (router, children,
    # the wire and environment forms; app_window.c)
    add_executable(app_backend_test client/tests/app_backend_test.c client/src/app_backend.c)
    target_include_directories(app_backend_test PRIVATE client/include shared/include)
    add_test(NAME app_backend_test COMMAND app_backend_test)

    # app_url_test (client/include/app_url.h): the page URLs the hub, the game and the editor route
    # ("/?play=<map>" keeps its query); no window, no GL
    add_executable(app_url_test client/tests/app_url_test.c client/src/app_url.c)
    target_include_directories(app_url_test PRIVATE client/include)
    add_test(NAME app_url_test COMMAND app_url_test)

    # vfx_debris_test (client/include/vfx_debris.h): a full explosion-debris pool gives a new explosion
    # its slot (vfx.c spawn_debris); header-only, no renderer
    add_executable(vfx_debris_test client/tests/vfx_debris_test.c)
    target_include_directories(vfx_debris_test PRIVATE client/include shared/include)
    target_link_libraries(vfx_debris_test PRIVATE m)
    add_test(NAME vfx_debris_test COMMAND vfx_debris_test)

    # market_stats_test (client/include/market_stats.h): the Market Stats tab keeps its rows when the
    # brain answers a database error with null (v10_market.c)
    add_executable(market_stats_test client/tests/market_stats_test.c)
    target_include_directories(market_stats_test PRIVATE client/include shared/include)
    target_link_libraries(market_stats_test PRIVATE cJSON m)
    add_test(NAME market_stats_test COMMAND market_stats_test)

    # market_trade_list_test (client/src/ui/market_trade_list.c): the Create Trade window's inventory side is one
    # pass over a whole inventory and draws a page of its matches, not every one (v10_market.c ct_side)
    add_executable(market_trade_list_test client/tests/market_trade_list_test.c client/src/ui/market_trade_list.c)
    target_include_directories(market_trade_list_test PRIVATE client/include client/src/viewer shared/include)
    target_link_libraries(market_trade_list_test PRIVATE cJSON Threads::Threads m)
    add_test(NAME market_trade_list_test COMMAND market_trade_list_test)

    # creation_vote_test (client/src/ui/creation_vote.c): the menu's map / mod vote: the toggle, the rendered
    # buttons, the brain requests and a guest's press, against stubbed DOM, brain and account (the headers need
    # client.h: freetype and the vendored GLFW include tree, as kpd_phone_test)
    add_executable(creation_vote_test client/tests/creation_vote_test.c client/src/ui/creation_vote.c)
    target_include_directories(creation_vote_test PRIVATE client/include client/src/viewer shared/include)
    target_link_libraries(creation_vote_test PRIVATE cJSON freetype glfw m)
    add_test(NAME creation_vote_test COMMAND creation_vote_test)

    # image_collection_test (client/src/ui/image_collection.c): a URL setting's image collection: name and link
    # checks, add / pick / remove and the stored list, against stubbed storage, DOM, popup and settings
    add_executable(image_collection_test client/tests/image_collection_test.c client/src/ui/image_collection.c)
    target_include_directories(image_collection_test PRIVATE client/include client/src/viewer shared/include)
    target_link_libraries(image_collection_test PRIVATE cJSON freetype glfw m)
    add_test(NAME image_collection_test COMMAND image_collection_test)

    # follower_counts_test (client/include/follower_counts.h): a follow moves the author's count on
    # their posts and profile (v10_social.c followers_moved)
    add_executable(follower_counts_test client/tests/follower_counts_test.c)
    target_include_directories(follower_counts_test PRIVATE client/include shared/include)
    target_link_libraries(follower_counts_test PRIVATE cJSON m)
    add_test(NAME follower_counts_test COMMAND follower_counts_test)
    # kn_webview_test (client/src/ui/kn_webview.c built without GTK): the captcha's game UI / window choice, the
    # game UI's stall watchdog and the frame conversion. The live run is kn_webview_live_test (a display: not ctest)
    add_executable(kn_webview_test client/tests/kn_webview_test.c client/src/ui/kn_webview.c)
    target_include_directories(kn_webview_test PRIVATE client/include)
    add_test(NAME kn_webview_test COMMAND kn_webview_test)
    # krunker_host_test (client/src/net/krunker_account.c, krunker_host_url): the data client (v10's api.krunker.io, the
    # ranked profile) and the gapi client resolve to their own hosts by default; the env overrides follow. krunker_account.c
    # is included whole, with doubles for its storage, transfers and captcha; nothing is requested
    if (NOT WIN32)
        add_executable(krunker_host_test client/tests/krunker_host_test.c)
        target_include_directories(krunker_host_test PRIVATE client/include shared/include client/lib/glfw/include)
        target_link_libraries(krunker_host_test PRIVATE cJSON freetype m pthread)
        add_test(NAME krunker_host_test COMMAND krunker_host_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()
    # krunker_kio_routes_test (client/src/net/krunker_kio_routes.c): the URL of each krunker.io read a krunker.io account
    # makes in place of kn_brain (the Games window's search and tabs, the hub's maps / mods / search, the streams, the footer's
    # count, the leaderboards), built by its caller's bases: the hosts are api.krunker.io, social.krunker.io and gapi
    if (NOT WIN32)
        add_executable(krunker_kio_routes_test client/tests/krunker_kio_routes_test.c)
        target_include_directories(krunker_kio_routes_test PRIVATE client/include shared/include client/lib/glfw/include)
        target_link_libraries(krunker_kio_routes_test PRIVATE cJSON freetype m pthread)
        add_test(NAME krunker_kio_routes_test COMMAND krunker_kio_routes_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()
    # web_push_kio_test (client/src/ui/web_push.c): the Notifications panel's web push on a krunker.io account, v10.0.7's
    # /webpush/subscribe, /unsubscribe, /status and /subscription-change on gapi, with doubles for the browser and the API
    if (NOT WIN32)
        add_executable(web_push_kio_test client/tests/web_push_kio_test.c)
        target_include_directories(web_push_kio_test PRIVATE client/include shared/include client/lib/glfw/include)
        target_link_libraries(web_push_kio_test PRIVATE cJSON freetype m pthread)
        add_test(NAME web_push_kio_test COMMAND web_push_kio_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()
    # web_push_glue_test (node): web_dom.c's push EM_JS bodies and ui/sw.js's pushsubscriptionchange with a stubbed browser
    find_program(KN_NODE node)
    if (KN_NODE)
        add_test(NAME web_push_glue_test COMMAND ${KN_NODE} client/tests/web_push_glue_test.js WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()
    # krunker_host_custom_test (client/src/net/krunker_net.c, krunker_net_host_custom): a custom game hosted on
    # krunker.io's official servers (CUSTOM_SERVER, the "cust" reply, the timeout). krunker_net.c is included
    # whole, with doubles for its client, account and map callers; no socket is opened
    if (NOT WIN32)
        add_executable(krunker_host_custom_test client/tests/krunker_host_custom_test.c
                       client/src/net/krunker_link.c client/src/net/krunker_probe.c client/src/net/krunker_link_world.c client/src/net/krunker_link_lobby.c client/src/net/krunker_link_script.c
                       client/src/net/krunker_link_s2c.c client/src/net/krunker_link_trade.c shared/src/ks/ks_net_official.c
                       client/src/net/krunker_altcha.c client/src/net/krunker_sounds.c shared/src/rules/v10/network_sounds_v10.c client/src/ui/player_names.c
                       client/src/ui/quick_play_retry.c client/src/net/krunker_checkout.c
                       shared/src/krunker_proto.c shared/src/krunker_build_live.c shared/src/auth_join.c shared/src/net_ext.c shared/src/progression.c
                       shared/src/season.c shared/src/voice.c shared/src/social.c)
        # the headers krunker_net.c includes (client.h: freetype; GLFW for glfwGetTime, which the test defines itself)
        target_include_directories(krunker_host_custom_test PRIVATE client/include shared/include client/lib/glfw/include)
        target_link_libraries(krunker_host_custom_test PRIVATE cJSON freetype m pthread)
        target_compile_definitions(krunker_host_custom_test PRIVATE KN_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
        add_test(NAME krunker_host_custom_test COMMAND krunker_host_custom_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()

    # krunker_build_fetch_test (client/include/krunker_build_fetch.h): the live Krunker build of an official
    # join over a fake HTTP layer: published (hash-checked, cached), the cached / compiled fallbacks, refusals
    if (NOT WIN32)
        add_executable(krunker_build_fetch_test client/tests/krunker_build_fetch_test.c client/src/net/krunker_build_fetch.c
                       shared/src/krunker_build_live.c shared/src/auth_join.c)
        target_include_directories(krunker_build_fetch_test PRIVATE client/include shared/include)
        target_link_libraries(krunker_build_fetch_test PRIVATE cJSON)
        target_compile_definitions(krunker_build_fetch_test PRIVATE KN_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
        add_test(NAME krunker_build_fetch_test COMMAND krunker_build_fetch_test)
    endif ()

    # community_maps_test (client/include/community_maps.h): the Games window's /api/search request,
    # the mode tags, the catalogue match of a row and the map slot (community_maps_core.c)
    add_executable(community_maps_test client/tests/community_maps_test.c
 client/src/ui/community_maps_core.c)
    target_link_libraries(community_maps_test PRIVATE kn_shared)
    target_include_directories(community_maps_test PRIVATE client/include shared/include)
    target_link_libraries(community_maps_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(community_maps_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME community_maps_test COMMAND community_maps_test)

    # join_errors_test (client/src/ui/join_errors.c): the text of each failed-join code (v10.0.2's where
    # v10 has the same case, KN's where it has none) and where it shows (in a game: the error popup)
    add_executable(join_errors_test client/tests/join_errors_test.c client/src/ui/join_errors.c)
    target_include_directories(join_errors_test PRIVATE client/include shared/include)
    add_test(NAME join_errors_test COMMAND join_errors_test)

    # skin_paint_test (client/src/ui/skin_paint.c): the owned card's paint badge (Krunker v10.0.3's skinPaintBadge)
    # and the Render tab's Disable Video Skins row (ui/windows/settings-advanced-3.html, ui/i18n/en.json)
    add_executable(skin_paint_test client/tests/skin_paint_test.c client/src/ui/skin_paint.c)
    target_include_directories(skin_paint_test PRIVATE client/include shared/include)
    target_link_libraries(skin_paint_test PRIVATE cJSON m)
    add_test(NAME skin_paint_test COMMAND skin_paint_test ${CMAKE_SOURCE_DIR})

    # skin_define_test: v10.0.3 "sdc" SKIN_DEFINITION_CHANGED on the client (client/src/viewer/viewer_skin_define.c):
    # a store entry the server redefines, as viewer_skin() returns it (doc/v10/s2c-coverage.md)
    add_executable(skin_define_test client/tests/skin_define_test.c client/src/viewer/viewer_store.c
        client/src/viewer/viewer_store_table.c client/src/viewer/viewer_skin_define.c)
    target_include_directories(skin_define_test PRIVATE client/include client/lib shared/include)
    target_link_libraries(skin_define_test PRIVATE cJSON m)
    add_test(NAME skin_define_test COMMAND skin_define_test)

    # melee_assets_test: every melee skin of the store table loads its model, texture and loadout icon from
    # assets/ (the melee_63 GLTF was a corrupt v7.1.4 copy; four official textures do not exist, see the test)
    add_executable(melee_assets_test client/tests/melee_assets_test.c client/src/viewer/viewer_store.c
        client/src/viewer/viewer_store_table.c)
    target_include_directories(melee_assets_test PRIVATE client/include client/lib)
    target_link_libraries(melee_assets_test PRIVATE m)
    add_test(NAME melee_assets_test COMMAND melee_assets_test ${CMAKE_SOURCE_DIR})

    # seek_choice_test (client/src/ui/seek_choice.c): the region a seek is made in (a saved Default Region
    # is never swapped for another region) and a seek answer whose lobby is full (never joined)
    add_executable(seek_choice_test client/tests/seek_choice_test.c client/src/ui/seek_choice.c)
    target_include_directories(seek_choice_test PRIVATE client/include client/lib shared/include)
    target_link_libraries(seek_choice_test PRIVATE cJSON)
    add_test(NAME seek_choice_test COMMAND seek_choice_test)

    # region_names_test (client/src/ui/region_names.c): the v10 id of each KrunkNative edge (the seek and the saved
    # Default Region are that id), the picker's ids (the whole v10 dropdown, both Server Types) and labels (the v10
    # name, the edges' places in brackets)
    add_executable(region_names_test client/tests/region_names_test.c client/src/ui/region_names.c shared/src/krunker_regions.c)
    target_include_directories(region_names_test PRIVATE client/include shared/include)
    target_link_libraries(region_names_test PRIVATE m)
    add_test(NAME region_names_test COMMAND region_names_test)
    # seek_claim_test (client/src/ui/seek_claim.c): which matchmaking answer may put the player in a lobby. A
    # community map's host (or a join by hand) overtakes a seek still in flight: its late answer is dropped
    add_executable(seek_claim_test client/tests/seek_claim_test.c client/src/ui/seek_claim.c)
    target_include_directories(seek_claim_test PRIVATE client/include shared/include)
    add_test(NAME seek_claim_test COMMAND seek_claim_test)
    # host_route_test (client/include/host_route.h): Start Game hosts on krunker.io for the Server Type krunker.io, else on Box Office
    add_executable(host_route_test client/tests/host_route_test.c)
    target_include_directories(host_route_test PRIVATE client/include shared/include)
    add_test(NAME host_route_test COMMAND host_route_test)
    # menu_sources_test (client/include/menu_sources.h): the menu's Popular Now is Box Office's only, and its Live Streams
    # come from the brain or from api.krunker.io (krunker.io's Server Type, a krunker.io account, or no brain)
    add_executable(menu_sources_test client/tests/menu_sources_test.c)
    target_include_directories(menu_sources_test PRIVATE client/include shared/include)
    add_test(NAME menu_sources_test COMMAND menu_sources_test)
    # game_time_test (client/src/ui/game_time.c): the in-game game time counter's text (v7.1.4's
    # getReadableTime) and its count against the account's total (commits re-anchor, guests and official games count nothing)
    add_executable(game_time_test client/tests/game_time_test.c client/src/ui/game_time.c)
    target_include_directories(game_time_test PRIVATE client/include shared/include)
    target_link_libraries(game_time_test PRIVATE m)
    add_test(NAME game_time_test COMMAND game_time_test)
    # end_cells_test (client/src/ui/end_cells.c): the end table's dmg (NET_EXT_KN_END_STATS), candy and time cells and the
    # rows past MODE_END's 16 (NET_EXT_KN_END_ROW), with the formatters the server and the v10 bridge share (mode_columns.c)
    add_executable(end_cells_test client/tests/end_cells_test.c client/src/ui/end_cells.c shared/src/modes/mode_columns.c)
    target_include_directories(end_cells_test PRIVATE client/include shared/include shared/lib/cJSON)
    target_link_libraries(end_cells_test PRIVATE m)
    add_test(NAME end_cells_test COMMAND end_cells_test)
    # player_names_test (client/src/ui/player_names.c): Hide player names: Player_<n> in the order the client first sees
    # the players (kept for the match, restarts on a new match), Player for the local player and the account, no clan
    add_executable(player_names_test client/tests/player_names_test.c client/src/ui/player_names.c)
    target_include_directories(player_names_test PRIVATE client/include shared/include)
    add_test(NAME player_names_test COMMAND player_names_test)

    # kpd_phone_test: the K.P.D phone (client/src/ui/hud_votekick.c) under a call with no answer: it comes
    # down at KPD_NO_ANSWER_MS, and so does every other way out of a call (an answer, a refusal, a new
    # round, a lost session, no socket). The page, audio, chat and socket are stubs; the timers run on a
    # fake clock (client/tests/kpd_phone_test.c). The headers only need the client's include tree.
    add_executable(kpd_phone_test client/tests/kpd_phone_test.c client/src/ui/hud_votekick.c shared/src/net_ext.c client/src/ui/player_names.c)
    target_include_directories(kpd_phone_test PRIVATE client/include client/lib shared/include)
    target_link_libraries(kpd_phone_test PRIVATE cJSON freetype glfw m)
    add_test(NAME kpd_phone_test COMMAND kpd_phone_test)

    # krunker_sync_test: our prediction (shared physics, the v10 "q" window, krunker_link, net_reconcile)
    # against a double-precision reimplementation of Krunker 10.0.3's procInputs as the official server
    add_executable(krunker_sync_test client/tests/krunker_sync_test.c client/src/net/krunker_link.c client/src/net/krunker_probe.c
 client/src/net/krunker_link_world.c client/src/net/krunker_link_lobby.c client/src/net/krunker_link_script.c client/src/net/krunker_link_prophunt.c client/src/net/krunker_link_s2c.c client/src/net/krunker_sounds.c client/src/net/krunker_link_trade.c shared/src/ks/ks_net_official.c
 client/src/net/krunker_altcha.c client/src/ui/player_names.c)
    target_link_libraries(krunker_sync_test PRIVATE kn_shared)
    target_include_directories(krunker_sync_test PRIVATE client/include)
    target_link_libraries(krunker_sync_test PRIVATE Threads::Threads m)
    if (WIN32)
        target_link_libraries(krunker_sync_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME krunker_sync_test COMMAND krunker_sync_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # krunker_maps_test: Krunker's official map table (shared/include/krunker_maps.h, generated) loads and
    # plays every map; an official game's map resolution (client/src/net/krunker_map_source.c): inline
    # custom maps, the user cache, GET <API>/maps/<index> past the table. POSIX: mkdtemp, setenv, rmdir.
    if (NOT WIN32)
        add_executable(krunker_maps_test client/tests/krunker_maps_test.c
 client/src/net/krunker_map_source.c)
        target_link_libraries(krunker_maps_test PRIVATE kn_shared)
        target_include_directories(krunker_maps_test PRIVATE client/include shared/include)
        target_link_libraries(krunker_maps_test PRIVATE m)
        add_test(NAME krunker_maps_test COMMAND krunker_maps_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()
    # seek_filter_test (client/src/ui/seek_filter.c, seek_prefs.h): with no mode picked a seek takes only the
    # public rotation (v10 rotationModes, the shared mode table), never Trade / Parkour / custom / password /
    # hosted lobbies; a picked mode is sought; v10's saved-list parsing and dataQuery dsma / dsmo
    add_executable(seek_filter_test client/tests/seek_filter_test.c client/src/ui/seek_filter.c)
    target_link_libraries(seek_filter_test PRIVATE kn_shared)
    target_include_directories(seek_filter_test PRIVATE client/include shared/include)
    target_link_libraries(seek_filter_test PRIVATE m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(seek_filter_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME seek_filter_test COMMAND seek_filter_test)

    # update_test (launcher/, doc/backend.md "Client updates"): manifest parsing, version
    # comparison, asset diffing, URL resolution, package extraction and the journaled swap
    add_executable(update_test launcher/tests/update_test.c launcher/src/update_core.c launcher/src/archive.c
                   launcher/src/fs.c launcher/src/install.c client/src/stb_image.c shared/src/auth_join.c)
    target_include_directories(update_test PRIVATE launcher/include client/include shared/include)
    target_link_libraries(update_test PRIVATE cJSON m)
    add_test(NAME update_test COMMAND update_test)

    # asset_fetch_test (client/include/asset_fetch.h): the native on-demand content fetch's queue over
    # an in-memory transport (verification, fallback, backoff, cap, checkout guard). POSIX.
    if (NOT WIN32)
        add_executable(asset_fetch_test client/tests/asset_fetch_test.c client/src/net/asset_fetch.c
                       launcher/src/update_core.c launcher/src/http_fetch.c launcher/src/fs.c launcher/src/install.c
                       launcher/src/archive.c client/src/net/http_conn.c client/src/net/http_proxy.c client/src/stb_image.c shared/src/auth_join.c
                       shared/src/user_asset_path.c)
        target_include_directories(asset_fetch_test PRIVATE launcher/include client/include shared/include)
        target_link_libraries(asset_fetch_test PRIVATE cJSON Threads::Threads m)
        if (OpenSSL_FOUND)
            target_link_libraries(asset_fetch_test PRIVATE OpenSSL::SSL OpenSSL::Crypto)
            target_compile_definitions(asset_fetch_test PRIVATE KRUNKNATIVE_HAVE_TLS=1)
        endif ()
        add_test(NAME asset_fetch_test COMMAND asset_fetch_test)
    endif ()

    # assets_bench (launcher/tests/assets_bench.c): the content sync into a directory with timings,
    # against the live origins by hand or a local server in assets_sync_e2e (keep-alive, pipelining,
    # parallel origins, resume, hash mismatch, fallback, cancel). POSIX (the e2e is Python + sockets).
    if (NOT WIN32)
        add_executable(assets_bench launcher/tests/assets_bench.c launcher/src/assets_sync.c
                       launcher/src/update_core.c launcher/src/http_fetch.c launcher/src/fs.c launcher/src/archive.c
                       client/src/net/http_conn.c client/src/net/http_proxy.c client/src/stb_image.c shared/src/auth_join.c
                       shared/src/user_asset_path.c)
        target_include_directories(assets_bench PRIVATE launcher/include client/include shared/include)
        target_link_libraries(assets_bench PRIVATE cJSON Threads::Threads m)
        if (OpenSSL_FOUND)
            target_link_libraries(assets_bench PRIVATE OpenSSL::SSL OpenSSL::Crypto)
            target_compile_definitions(assets_bench PRIVATE KRUNKNATIVE_HAVE_TLS=1)
        endif ()
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if (Python3_FOUND)
            add_test(NAME assets_sync_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/launcher/tests/assets_sync_e2e.py
                     $<TARGET_FILE:assets_bench>)
            set_tests_properties(assets_sync_e2e PROPERTIES TIMEOUT 300)
        endif ()
        if (UNIX)
            # bp_scenario_e2e: the Battle Pass window on its --render-scenario fixture (free, VIP with
            # claimed cards, Challenges), not "Loading Battle Pass" (client/tests/bp_scenario_e2e.py)
            add_test(NAME bp_scenario_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/bp_scenario_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(bp_scenario_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # store_bundle_e2e: v10's bundle popup, the "gbdr" automatic popup, Premium Benefits, View Tickets, the home
            # dots, vouchPop and the Eterno Shop's error, in the rendered document (client/tests/store_bundle_e2e.py)
            add_test(NAME store_bundle_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/store_bundle_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(store_bundle_e2e PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # krunker_hub_social_e2e: the hub page of an official game on krunker.io's own social socket (krunker_social.h):
            # /ws/ping, ?tc=&at=&pat=, msgpack + ahNum, cpt / cptR, "r" / "a" / "0" / "news", patR every 20 s, DISCONNECTED
            add_test(NAME krunker_hub_social_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/server/tests/krunker_hub_social_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(krunker_hub_social_e2e PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # weap_nametag_e2e: a worn copy's m.name is .weapNametag on the HUD rack (deob-10.0.7.js:176440)
            add_test(NAME weap_nametag_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/weap_nametag_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(weap_nametag_e2e PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # open_sales_e2e: openSales opens v10.0.7's item page, not a sales URL (deob-10.0.7.js:223623-223650)
            add_test(NAME open_sales_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/open_sales_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(open_sales_e2e PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # loadout_tip_attrs_e2e: a copy's card carries createTip's data-* attributes in the loadout picker and both
            # trade lists (deob-10.0.7.js:221824, :223708-223712)
            add_test(NAME loadout_tip_attrs_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/loadout_tip_attrs_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(loadout_tip_attrs_e2e PROPERTIES TIMEOUT 400 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # end_return_e2e: the end screen's Return seeks a game (backToOrigin, deob-10.0.7.js:275828) offline and
            # with a brain, and never disconnects
            add_test(NAME end_return_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/end_return_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(end_return_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # strike_customize_scale_e2e: Strike's Customize Controls --base-scale is the layer's clientHeight and its
            # joysticks are whole px, as in Chrome's capture of FRVR 1.37.2 (strike_menu.c customize_controls_tick)
            add_test(NAME strike_customize_scale_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/strike_customize_scale_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(strike_customize_scale_e2e PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e;strike")
            # wallet_item_e2e: a click on a Wallet tile opens the item popup (viewItem), not the Catalog's item page
            add_test(NAME wallet_item_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/wallet_item_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(wallet_item_e2e PROPERTIES TIMEOUT 400 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # wallet_filter_e2e: the Wallet's inventory filter (deob-10.0.7.js:150777, :169833): search, season, sort, the
            # five boxes, the sets, Group by wear saved as s_groupInventoryByWear, and Reset keeping that switch
            add_test(NAME wallet_filter_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/wallet_filter_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(wallet_filter_e2e PROPERTIES TIMEOUT 1200 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # death_rainbow_e2e: the death card's Unobtainable killer skin is rainbowText, not with disableRarityAnim
            # (deob-10.0.7.js:273175)
            add_test(NAME death_rainbow_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/death_rainbow_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(death_rainbow_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # hub_text_e2e: a hub reply, KR gift note and report keep their 500 UTF-8 characters end to end (kn_brain)
            add_test(NAME hub_text_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/hub_text_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(hub_text_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # editor_publish_ui_e2e: Test Game, the Templates window (the default map Burg from maps.getMap(0)), Welcome,
            # Publishing Guide, the toolbar menus and Publish Asset's UV channels against v10 (tools/editor/publish_ui_e2e.py)
            add_test(NAME editor_publish_ui_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/editor/publish_ui_e2e.py
                     --bin $<TARGET_FILE:${CLIENT_BINARY}> WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(editor_publish_ui_e2e PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77 LABELS "client;editor;e2e")
            # paint_picker_e2e: the owned card's paint popup (paint_picker.c, deob-10.0.7.js:108483-108814): the item viewer
            # with the picked paint drawn on the hat, locked paints, Paint over the social socket (kn_brain on sqlite)
            add_test(NAME paint_picker_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/paint_picker_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(paint_picker_e2e PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # clan_text_e2e: the clan MOTD (500) and recruitment description (2000) / Looking For (500) keep their UTF-8
            add_test(NAME clan_text_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/clan_text_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(clan_text_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # offer_note_e2e: a trade offer's 500-character note reaches trades.message whole (kn_brain)
            add_test(NAME offer_note_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/offer_note_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(offer_note_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # chat_actions_e2e: a chat line's v10 actions ([Join Queue], NET_EXT_KN_CHAT_ACTIONS) in the rendered document
            add_test(NAME chat_actions_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/chat_actions_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(chat_actions_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # ent_bbox_e2e: the console's ent_bbox (Krunker v7.1.4 devConsole.ts:1392) draws the movement boxes over the
            # world in a headless sandbox client, and `ent_bbox off` takes them away (client/tests/ent_bbox_e2e.py)
            add_test(NAME ent_bbox_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/ent_bbox_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(ent_bbox_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;e2e")
            # player_rank_flag_e2e: v10.0.7's rankedRank / flagIndex (NET_EXT_KN_PLAYER_RANK_FLAG) on the Tab board and the end
            # table, and the end table's player cell, in the rendered document (client/tests/player_rank_flag_e2e.py)
            add_test(NAME player_rank_flag_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/player_rank_flag_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(player_rank_flag_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # votekick_official_e2e: a krunker.io lobby's vote kick update, our own vote's "Vote Submitted - a/b" chat line
            # (hud_votekick.c, deob-10.0.7.js:226852-226855) on --render-scenario fixtures (client/tests/votekick_official_e2e.py)
            add_test(NAME votekick_official_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/votekick_official_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(votekick_official_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # copy_pick_e2e: v10.0.7's "<copyId>#<index>" slots: alice picks the second of two copies (other paint and wear),
            # the slot saves "id#ind" and bob sees that copy's paint and wear (NET_EXT_KN_SKIN_COPY_IDS; client/tests/copy_pick_e2e.py)
            add_test(NAME copy_pick_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/copy_pick_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(copy_pick_e2e PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # shadow_casters_e2e: shadowsDynamic's player casters, with highResShad the full models' arms and guns
            # (deob-10.0.7.js:206820, :174143, :207421), never our first-person viewmodel (client/tests/shadow_casters_e2e.py)
            add_test(NAME shadow_casters_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/shadow_casters_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(shadow_casters_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;e2e")
            # settings_perf_e2e: the client defaults, the Beautiful / Ray Traced presets, set()'s Custom preset with
            # showWindow(1, true) opening a closed Settings (deob-10.0.7.js:214445, :216584-216621), the customize block
            # (client/tests/settings_perf_e2e.py)
            add_test(NAME settings_perf_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/settings_perf_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(settings_perf_e2e PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # market_copies_e2e: v10.0.7's item copies in the Market & Trading popup (name tag, wear and serial on the
            # cards and listing rows, the copy overlay, the Mints / Wear tabs) in the rendered document (client/tests/market_copies_e2e.py)
            add_test(NAME market_copies_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/market_copies_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(market_copies_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # kio_owner_items_e2e: a krunker.io account's tw_twitchname and player_skinmaker (its "a" and an "ua" setData row's
            # [23] / [42]) reach getSkins: the Hat picker lists the streamer's and the skin maker's items (deob-10.0.7.js:217752-217795)
            add_test(NAME kio_owner_items_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/kio_owner_items_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(kio_owner_items_e2e PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # v10_customize_e2e: Customize / Loadout / Titles / Store on a real kn_brain and server_bin: class locks, the Hat
            # picker, titles, a Starter spin, the Daily Spin and getSkins' owner items (streamer, developer, skin maker)
            add_test(NAME v10_customize_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/v10_customize_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(v10_customize_e2e PROPERTIES TIMEOUT 1200 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # player_rank_flag_server_e2e: the same two slots from a brain-linked server_bin (ranked_rank, stats.flg, the
            # showBadges.rank / anonMode gates) and a protocol 1.3.1 peer that gets none (server/tests/player_rank_flag_e2e.py)
            add_test(NAME player_rank_flag_server_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/server/tests/player_rank_flag_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(player_rank_flag_server_e2e PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 LABELS "server;e2e")
            # chat_switch_e2e: Settings > Chat "Show Player Messages" (showMessages) in offline client_bin runs: the lines
            # it hides and keeps, the stored value across a restart, typed lines reaching the sandbox server's log
            add_test(NAME chat_switch_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/chat_switch_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(chat_switch_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;chat;e2e")
            # strike_swap_team_e2e: NET_EXT_KN_SWAP_TEAM on standalone server_bin processes (tdm with and without
            # selTeam, ffa): refused alive, taken between lives and before the first spawn, /teams, the next spawn
            add_test(NAME strike_swap_team_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/server/tests/strike_swap_team_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(strike_swap_team_e2e PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 LABELS "server;strike;e2e")
            # team_select_e2e: the menu's team pick on a selTeam server_bin game through client_bin --connect: team 1 by
            # default (iïïíìïí), the page's ?tm=2 clicking #selectT (comp_ui.c), the spawn on the picked team
            add_test(NAME team_select_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/team_select_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(team_select_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # chal_card_e2e: v10.0.7's challenge cards (title / RP tiles, DAT.bits progress, the capped bar) on the
            # Challenges window and the Battle Pass Challenges tab (client/tests/chal_card_e2e.py)
            add_test(NAME chal_card_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/chal_card_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(chal_card_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # challenge_mid_match_e2e: a seeded daily (and Burg map challenges) completed mid-match on a brain-linked server_bin
            # by a signed-in client_bin: v10.0.7's mid-match chgC [index, true, REW] and uchp, the chat line, the commit's KR /
            # BPP / skin credited once, nothing again after a rejoin (server/tests/challenge_mid_match_e2e.py)
            add_test(NAME challenge_mid_match_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/server/tests/challenge_mid_match_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(challenge_mid_match_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "server;client;e2e")
            # lottery_scenario_e2e: the raffle window on --render-scenario answers (costs, Grand Prize, timer states,
            # event_ended; client/tests/lottery_scenario_e2e.py)
            add_test(NAME lottery_scenario_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/lottery_scenario_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(lottery_scenario_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # prize_wheel_scenario_e2e: the spin screen on --render-scenario (pool rows, previews, the items modal, a
            # ticket's spinWheelId, the brain's "swu" wheels, infoText / promo, an expired wheel;
            # client/tests/prize_wheel_scenario_e2e.py)
            add_test(NAME prize_wheel_scenario_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/prize_wheel_scenario_e2e.py
                     ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR})
            set_tests_properties(prize_wheel_scenario_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # rent_servers_e2e: Rent a Server end to end: the window against kn_brain (sqlite), kn_rentd starting the
            # server_bin, the browser's 24/7 row, the expiry (client/tests/rent_servers_e2e.py, doc/v10/rented-servers.md)
            add_test(NAME rent_servers_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/rent_servers_e2e.py
                     ${CMAKE_BINARY_DIR} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set_tests_properties(rent_servers_e2e PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77 LABELS "client;ui;e2e")
            # fbx_class_model_e2e: an FBX class model in an offline third-person game (client/tests/fbx_class_model_e2e.py)
            add_test(NAME fbx_class_model_e2e COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/client/tests/fbx_class_model_e2e.py
                     $<TARGET_FILE:client_bin>)
            set_tests_properties(fbx_class_model_e2e PROPERTIES TIMEOUT 180 LABELS "client;e2e")
        endif ()
    endif ()

    # krunker_cheat_test: the official servers' CHEAT_CHECK crypto (keystream, XOR, base64, the
    # double-rounded FNV-1a) against hand-derived vectors, cc -> ccr round trips through the
    # QuickJS sandbox, and the sandbox limits (client/src/net/krunker_cheat*.c)
    add_executable(krunker_cheat_test client/tests/krunker_cheat_test.c client/src/net/krunker_cheat.c
                   client/src/net/krunker_cheat_qjs.c shared/src/krunker_build_live.c shared/src/auth_join.c)
    target_include_directories(krunker_cheat_test PRIVATE client/include client/src/net)
    target_link_libraries(krunker_cheat_test PRIVATE kn_quickjs)
    add_test(NAME krunker_cheat_test COMMAND krunker_cheat_test)

    # alt_vault_test (the alt manager): AES-256-GCM known answers (NIST / the cryptography package),
    # the sealed vault record round trip, a flipped byte or a wrong key rejected, no plaintext token
    # in the file, profile switches, the file keystore's 0600 key and the store's save / reopen
    # (client/src/alt/). Uses the file keystore only (KRUNKNATIVE_ALT_KEYSTORE=file, set by the test).
    if (OpenSSL_FOUND AND NOT WIN32)
        # SHARED_SOURCES: alt_store.c's vault directory is the flavor's (flavor.c, which the shared core links)
        add_executable(alt_vault_test client/tests/alt_vault_test.c client/src/alt/alt_crypto.c client/src/alt/alt_vault.c
                       client/src/alt/alt_keystore.c client/src/alt/alt_store.c ${SHARED_HEADERS} ${SHARED_SOURCES})
        target_include_directories(alt_vault_test PRIVATE client/include)
        target_compile_definitions(alt_vault_test PRIVATE KRUNKNATIVE_HAVE_TLS=1)
        target_link_libraries(alt_vault_test PRIVATE cJSON OpenSSL::SSL OpenSSL::Crypto m)
        # alt_keystore.c is compiled in for the Keychain's Security / CoreFoundation calls (same as the client)
        if (APPLE)
            target_link_libraries(alt_vault_test PRIVATE "-framework Security" "-framework CoreFoundation")
        endif ()
        add_test(NAME alt_vault_test COMMAND alt_vault_test)
    endif ()

    # qr_code_test (email-verify): the v7.1.4 2FA popup's QR code encoder (client/src/ui/qr_code.c)
    # against python-qrcode goldens (client/tests/data/qr_golden.json)
    add_executable(qr_code_test client/tests/qr_code_test.c client/src/ui/qr_code.c)
    target_include_directories(qr_code_test PRIVATE client/src/ui)
    target_link_libraries(qr_code_test PRIVATE cJSON)
    add_test(NAME qr_code_test COMMAND qr_code_test ${CMAKE_SOURCE_DIR})

    # vic_title_test: the round-end title's fade / zoom (client/src/ui/vic_title.c) frame by frame
    # against v7.1.4's overlay.vicTitle code run in node (client/tests/data/vic_title_golden.json)
    add_executable(vic_title_test client/tests/vic_title_test.c client/src/ui/vic_title.c)
    target_include_directories(vic_title_test PRIVATE client/src/ui)
    target_link_libraries(vic_title_test PRIVATE cJSON m)

    # v10_loading_test: the v10.0.4 map card's hold / fade and its DOM writes (client/src/ui/v10_loading.c,
    # deob-10.0.4.js:223011-223041), the DOM ops stubbed in the test
    add_executable(v10_loading_test client/tests/v10_loading_test.c client/src/ui/v10_loading.c)
    target_include_directories(v10_loading_test PRIVATE client/include client/src/ui)
    add_test(NAME v10_loading_test COMMAND v10_loading_test)
    add_test(NAME vic_title_test COMMAND vic_title_test ${CMAKE_SOURCE_DIR})

    # scene_warm_test: the match-start warm's stop rule (client/src/scene_warm.c, v10.0.4 warmScene
    # deob-10.0.4.js:204997-205054); `off`: KRUNKNATIVE_SCENE_WARM=0
    add_executable(scene_warm_test client/tests/scene_warm_test.c client/src/scene_warm.c)
    target_include_directories(scene_warm_test PRIVATE client/include)
    add_test(NAME scene_warm_test COMMAND scene_warm_test)
    add_test(NAME scene_warm_off_test COMMAND scene_warm_test off)

    # kn_ad_test: the placeholder ad's flow (client/src/ui/kn_ad_flow.c: v10's showAd rules and forceVideoAd's gap,
    # deob-10.0.5.js:227964-228031; doc/v10/ads.md)
    add_executable(kn_ad_test client/tests/kn_ad_test.c client/src/ui/kn_ad_flow.c)
    target_include_directories(kn_ad_test PRIVATE client/include)
    add_test(NAME kn_ad_test COMMAND kn_ad_test)

    # skin_counter_test: the v10.0.4 counter skins' digit / icon pixels (client/src/skin_counter.c in SKIN_COUNTER_PURE, no GL)
    add_executable(skin_counter_test client/tests/skin_counter_test.c)
    add_test(NAME skin_counter_test COMMAND skin_counter_test)

    # market_bulk_test: item locks, select-mode picks and the bulk market bodies (client/src/ui/market_bulk.c),
    # deob-10.0.4.js:108837-108866, :146851, :132755, :104255
    add_executable(market_bulk_test client/tests/market_bulk_test.c client/src/ui/market_bulk.c)
    target_include_directories(market_bulk_test PRIVATE client/include)
    target_link_libraries(market_bulk_test PRIVATE cJSON m)
    add_test(NAME market_bulk_test COMMAND market_bulk_test)
    # kio_trade_test: the krunker.io trade bodies and paths (client/src/ui/kio_trade.c; the offer serializer, deob-10.0.4.js:111287)
    add_executable(kio_trade_test client/tests/kio_trade_test.c client/src/ui/kio_trade.c)
    target_include_directories(kio_trade_test PRIVATE client/include shared/include)
    target_link_libraries(kio_trade_test PRIVATE cJSON m)
    add_test(NAME kio_trade_test COMMAND kio_trade_test)
    # kio_market_test: a krunker.io account's market reads and Black Market buy (client/src/ui/kio_market.c): the paths of
    # market/history, items/<i>/view, the sales charts, and their answers as the economy's rows (v10:26895-26963)
    add_executable(kio_market_test client/tests/kio_market_test.c client/src/ui/kio_market.c)
    target_include_directories(kio_market_test PRIVATE client/include shared/include)
    target_link_libraries(kio_market_test PRIVATE cJSON m)
    add_test(NAME kio_market_test COMMAND kio_market_test)
    # black_market_req_test: the Black Market table generated from assets/skins.json and store.checkReq's five kinds
    # (client/src/ui/economy_client.c, economy_black_market_table.c; deob-10.0.7.js:103566-103580)
    add_executable(black_market_req_test client/tests/black_market_req_test.c client/src/ui/economy_client.c client/src/ui/economy_black_market_table.c)
    target_include_directories(black_market_req_test PRIVATE client/include shared/include)
    target_link_libraries(black_market_req_test PRIVATE cJSON m)
    add_test(NAME black_market_req_test COMMAND black_market_req_test)
    # shop_counts_test: a display's purchase counts after a purchase (client/src/ui/shop_counts.c; updateDisplayPurchaseCount,
    # deob-10.0.6.js:115979-116030)
    add_executable(shop_counts_test client/tests/shop_counts_test.c client/src/ui/shop_counts.c)
    target_include_directories(shop_counts_test PRIVATE client/include)
    target_link_libraries(shop_counts_test PRIVATE cJSON m)
    add_test(NAME shop_counts_test COMMAND shop_counts_test)
    # clan_discord_test: windows[12].updateDis accepts a capitalised host (deob-10.0.7.js:220483, the i flag)
    add_executable(clan_discord_test client/tests/clan_discord_test.c client/src/ui/clan_discord.c)
    target_include_directories(clan_discord_test PRIVATE client/include)
    add_test(NAME clan_discord_test COMMAND clan_discord_test)
    # end_share_test: #shareTxt has no maxlength (deob-10.0.7.js:227052)
    add_executable(end_share_test client/tests/end_share_test.c client/src/ui/end_share_html.c)
    target_include_directories(end_share_test PRIVATE client/include)
    add_test(NAME end_share_test COMMAND end_share_test)
    # social_list_test: the hub's friends pages, msg:recv's entry and the read conversation (client/src/ui/social_list.c;
    # deob-10.0.6.js:141245-141372, 141567-141575)
    add_executable(social_list_test client/tests/social_list_test.c client/src/ui/social_list.c)
    target_include_directories(social_list_test PRIVATE client/include)
    target_link_libraries(social_list_test PRIVATE cJSON m)
    add_test(NAME social_list_test COMMAND social_list_test)

    # kio_checkout_stripe_test: the Stripe purchase path's sequence, bodies, poll timer, limits and URL redaction against
    # fake hooks, no network (client/src/ui/kio_checkout_stripe.c is included by the test)
    add_executable(kio_checkout_stripe_test client/tests/kio_checkout_stripe_test.c)
    target_include_directories(kio_checkout_stripe_test PRIVATE client/include shared/include)
    target_link_libraries(kio_checkout_stripe_test PRIVATE cJSON m)
    add_test(NAME kio_checkout_stripe_test COMMAND kio_checkout_stripe_test)
    # kio_checkout_test: the real-money purchase's game-socket frames and their allowlist shapes, the S2C labels,
    # PayStation's page, the log's URL redaction, the catalog spec and the browser wait (client/src/net/krunker_checkout.c)
    add_executable(kio_checkout_test client/tests/kio_checkout_test.c client/src/net/krunker_checkout.c)
    target_include_directories(kio_checkout_test PRIVATE client/include shared/include)
    target_link_libraries(kio_checkout_test PRIVATE cJSON m)
    add_test(NAME kio_checkout_test COMMAND kio_checkout_test)

    # hud_format_test: the HUD's number text (client/src/ui/hud_format.c) for the damage numbers, the health bar and
    # the K/D ratio: two decimals at most, no exponent, no double noise (client/tests/hud_format_test.c)
    add_executable(hud_format_test client/tests/hud_format_test.c client/src/ui/hud_format.c)
    target_include_directories(hud_format_test PRIVATE client/src/ui)
    target_link_libraries(hud_format_test PRIVATE m)
    add_test(NAME hud_format_test COMMAND hud_format_test)

    # chat_filter_test: v10.0.7's profanity Filter.clean (client/src/ui/chat_filter.c) that Chat Filter and streamer
    # mode apply to the chat and the kill-feed names (client/tests/chat_filter_test.c)
    add_executable(chat_filter_test client/tests/chat_filter_test.c client/src/ui/chat_filter.c)
    target_include_directories(chat_filter_test PRIVATE client/src/ui)
    add_test(NAME chat_filter_test COMMAND chat_filter_test)

    # window_state_test: the window state F4 / the Settings relaunch pass to the new process
    # (KRUNKNATIVE_RESTORE_WINDOW) and a normal restart keeps (client/src/window_state.c)
    add_executable(window_state_test client/tests/window_state_test.c client/src/window_state.c)
    target_include_directories(window_state_test PRIVATE client/include)
    add_test(NAME window_state_test COMMAND window_state_test)

    # gl_driver_env_test: the NVIDIA V-Sync relaunch decision (client/src/gl_driver_env.c): NVIDIA, V-Sync off,
    # no user __GL_SYNC_TO_VBLANK, never twice, never in a tool run (client/src/gl_driver_relaunch.c is the glue)
    add_executable(gl_driver_env_test client/tests/gl_driver_env_test.c client/src/gl_driver_env.c)
    target_include_directories(gl_driver_env_test PRIVATE client/include)
    target_link_libraries(gl_driver_env_test PRIVATE cJSON)
    add_test(NAME gl_driver_env_test COMMAND gl_driver_env_test)

    # settings_defaults_test: v10.0.2's phone and desktop settings defaults (the isMobile values of
    # the Display / Game / Mobile rows, client/src/ui/ui_settings_defaults.c)
    add_executable(settings_defaults_test client/tests/settings_defaults_test.c client/src/ui/ui_settings_defaults.c)
    target_include_directories(settings_defaults_test PRIVATE client/include)
    add_test(NAME settings_defaults_test COMMAND settings_defaults_test)

    # settings_rules_test: v10.0.7's pure settings rules (crosshair rows, img / aspectRatio checks, updateRate,
    # toggleADS, the import's loadout keys; client/src/ui/ui_settings_rules.c)
    add_executable(settings_rules_test client/tests/settings_rules_test.c client/src/ui/ui_settings_rules.c)
    target_include_directories(settings_rules_test PRIVATE client/include)
    add_test(NAME settings_rules_test COMMAND settings_rules_test)

    # win_geom_test: the shared geometry rule of the draggable / resizable windows (developer
    # console, editor Quick GUI and side panels): off-screen saves, small windows, grip resizes
    add_executable(win_geom_test client/tests/win_geom_test.c client/src/ui/win_geom.c)
    target_include_directories(win_geom_test PRIVATE client/include)
    target_link_libraries(win_geom_test PRIVATE m)
    add_test(NAME win_geom_test COMMAND win_geom_test)

    # pointer_lock_test: when the pointer is locked and the mouse turns the camera (v7 controls.js
    # CONTROLS.enabled / pointerlockchange): Esc menu, end screen, focus loss, KrunkScript
    # unlockMouse / freeMouse (client/src/pointer_lock.c)
    add_executable(pointer_lock_test client/tests/pointer_lock_test.c client/src/pointer_lock.c)
    target_include_directories(pointer_lock_test PRIVATE client/include)
    add_test(NAME pointer_lock_test COMMAND pointer_lock_test)

    # backend_online_test: online mode's defaults (the public finder / account service, never
    # localhost) and the native brain transport over loopback (client/src/net/online_mode.c,
    # backend_common.c, backend_native.c; on Windows backend_winhttp.c, which CI runs there too)
    add_executable(backend_online_test client/tests/backend_online_test.c client/src/net/online_mode.c shared/src/net_ext.c
                   client/src/net/backend_common.c client/src/net/backend_native.c client/src/net/backend_winhttp.c
                   client/src/net/http_conn.c client/src/net/http_proxy.c)
    target_include_directories(backend_online_test PRIVATE client/include shared/include)
    target_link_libraries(backend_online_test PRIVATE glfw freetype cJSON Threads::Threads m)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(backend_online_test PRIVATE ws2_32 winhttp)
    elseif (OpenSSL_FOUND)
        target_link_libraries(backend_online_test PRIVATE OpenSSL::SSL OpenSSL::Crypto)
        target_compile_definitions(backend_online_test PRIVATE KRUNKNATIVE_HAVE_TLS=1)
    endif ()
    add_test(NAME backend_online_test COMMAND backend_online_test)

    # http_proxy_test: the client's proxy URLs and per-host choice (client/src/net/http_proxy.c:
    # Settings > Client > Proxy and its scope, HTTPS_PROXY / HTTP_PROXY / ALL_PROXY / NO_PROXY). POSIX
    # (setenv); the tunnels themselves run in server/tests/client_proxy_e2e.py (make client-proxy-e2e).
    if (NOT WIN32)
        add_executable(http_proxy_test client/tests/http_proxy_test.c client/src/net/http_proxy.c)
        target_include_directories(http_proxy_test PRIVATE client/include)
        target_link_libraries(http_proxy_test PRIVATE Threads::Threads)
        add_test(NAME http_proxy_test COMMAND http_proxy_test)
    endif ()

    # meshopt_test: the EXT_meshopt_compression decoder (client/lib/meshopt, client/src/gltf_meshopt.c)
    # against the meshoptimizer npm decoder's goldens (client/tests/data/meshopt_golden.json)
    add_executable(meshopt_test client/tests/meshopt_test.c client/src/gltf_meshopt.c)
    target_include_directories(meshopt_test PRIVATE client/include)
    target_link_libraries(meshopt_test PRIVATE cJSON m)
    add_test(NAME meshopt_test COMMAND meshopt_test ${CMAKE_SOURCE_DIR})

    # mod_shader_test: mod post-pass and skin surface shader graphs (client/src/mod_shader_graph.c): the validator's
    # refusals and every node type translating; mod_shader_glsl runs glslangValidator on that GLSL (ES 3.00 and 4.50) when installed
    add_executable(mod_shader_test client/tests/mod_shader_test.c)
    target_include_directories(mod_shader_test PRIVATE client/include)
    target_link_libraries(mod_shader_test PRIVATE cJSON m)
    add_test(NAME mod_shader_test COMMAND mod_shader_test)
    if (NOT WIN32)
        add_test(NAME mod_shader_glsl COMMAND ${CMAKE_SOURCE_DIR}/tools/modshader/check_glsl.sh $<TARGET_FILE:mod_shader_test>)
        # mod_shader_gl: the same post fragments and the skin surface graphs' vertex / fragment pairs compiled and linked
        # on Mesa's llvmpipe (EGL surfaceless), GLSL ES 3.00 and 4.50 core; skipped without llvmpipe
        add_test(NAME mod_shader_gl COMMAND python3 -I ${CMAKE_SOURCE_DIR}/tools/modshader/check_gl.py $<TARGET_FILE:mod_shader_test>)
        set_tests_properties(mod_shader_gl PROPERTIES SKIP_RETURN_CODE 77)
        # web_shader_units: assets/shaders' programs as the web client links them, in headless Chromium's WebGL2
        # (ANGLE): none may use more than 16 samplers, what Chrome allows on most GPUs; skipped without chromium
        add_test(NAME web_shader_units COMMAND python3 -I ${CMAKE_SOURCE_DIR}/tools/modshader/check_web_units.py ${CMAKE_SOURCE_DIR})
        set_tests_properties(web_shader_units PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 240)
    endif ()

    # mod_pack_test: map resource packs (client/src/mod_pack.c, zip_read.c): the override applies on
    # the pack's map and is gone after a map change (client/tests/data/mod_pack_test.zip). POSIX.
    if (NOT WIN32)
        add_executable(mod_pack_test client/tests/mod_pack_test.c client/src/mod_pack.c client/src/zip_read.c
 client/src/stb_image.c)
        target_link_libraries(mod_pack_test PRIVATE kn_shared)
        target_include_directories(mod_pack_test PRIVATE client/include)
        target_link_libraries(mod_pack_test PRIVATE cJSON m)
        add_test(NAME mod_pack_test COMMAND mod_pack_test ${CMAKE_SOURCE_DIR})
    endif ()

    # nettspend_audio_test: the Nettspend class's clips (assets/sound/kn_*.mp3) and audio hooks
    # (client/src/nettspend_audio.c over audio.c on miniaudio's null backend, the mix captured). GL-free. POSIX.
    if (NOT WIN32)
        add_executable(nettspend_audio_test client/tests/nettspend_audio_test.c client/src/nettspend_audio.c
 client/src/audio.c client/src/miniaudio.c)
        target_link_libraries(nettspend_audio_test PRIVATE kn_shared)
        target_include_directories(nettspend_audio_test PRIVATE client/include client/lib)
        # audio.c's voice_chat.h pulls client.h (FreeType / GLFW headers only; the test stubs voice_audio_fini)
        target_link_libraries(nettspend_audio_test PRIVATE cJSON freetype glfw Threads::Threads m ${CMAKE_DL_LIBS})
        add_test(NAME nettspend_audio_test COMMAND nettspend_audio_test ${CMAKE_SOURCE_DIR})
    endif ()

    # audio_volume_test: every Audio slider (v10's nine SOUND.volumes slots, dialogueVolume / skinVolume
    # included) reaches the sounds of its category (client/src/audio.c). GL-free, no audio device.
    if (NOT WIN32)
        add_executable(audio_volume_test client/tests/audio_volume_test.c client/src/audio.c client/src/miniaudio.c
)
        target_link_libraries(audio_volume_test PRIVATE kn_shared)
        target_include_directories(audio_volume_test PRIVATE client/include client/lib)
        target_link_libraries(audio_volume_test PRIVATE cJSON freetype glfw Threads::Threads m ${CMAKE_DL_LIBS})
        add_test(NAME audio_volume_test COMMAND audio_volume_test)
        # audio_distance_test: the emitters' Howler distance models (inverse / linear / exponential) against the Web Audio
        # formulas through miniaudio, and audio.c's play3DL loop on the null backend (client/src/audio.c)
        add_executable(audio_distance_test client/tests/audio_distance_test.c client/src/audio.c client/src/miniaudio.c
)
        target_link_libraries(audio_distance_test PRIVATE kn_shared)
        target_include_directories(audio_distance_test PRIVATE client/include client/lib)
        target_link_libraries(audio_distance_test PRIVATE cJSON freetype glfw Threads::Threads m ${CMAKE_DL_LIBS})
        add_test(NAME audio_distance_test COMMAND audio_distance_test)
        # audio_fade_test: v10 changeAmbient's custom soundscape and fade (client/src/sound_ambient.c) over audio.c's
        # Howler fades, miniaudio's fader against Web Audio's linear ramp, on the null backend with generated clips
        add_executable(audio_fade_test client/tests/audio_fade_test.c client/src/sound_ambient.c client/src/audio.c
 client/src/miniaudio.c)
        target_link_libraries(audio_fade_test PRIVATE kn_shared)
        target_include_directories(audio_fade_test PRIVATE client/include client/lib)
        target_link_libraries(audio_fade_test PRIVATE cJSON freetype glfw Threads::Threads m ${CMAKE_DL_LIBS})
        add_test(NAME audio_fade_test COMMAND audio_fade_test)
        set_tests_properties(audio_fade_test PROPERTIES SKIP_RETURN_CODE 77)
        # audio_ogg_test: Ogg Vorbis through miniaudio + stb_vorbis (client/src/miniaudio.c), the Skin Manager's .ogg sounds
        add_executable(audio_ogg_test client/tests/audio_ogg_test.c client/src/miniaudio.c)
        target_include_directories(audio_ogg_test PRIVATE client/include client/lib)
        target_link_libraries(audio_ogg_test PRIVATE Threads::Threads m ${CMAKE_DL_LIBS})
        add_test(NAME audio_ogg_test COMMAND audio_ogg_test ${CMAKE_SOURCE_DIR})
    endif ()

    # KrunkScript (doc/v7/krunkscript.md 6.6): ksc (check; WP2 adds run) over the ks
    # sources only, and ks_front_test (lexer/parser/checker + shared/tests/ks suite)
    file(GLOB KS_SOURCES CONFIGURE_DEPENDS shared/src/ks/*.c)
    add_executable(ksc tools/ks/ksc.c tools/ks/ksc_run.c ${KS_SOURCES})
    target_link_libraries(ksc PRIVATE m)
    set(KS_FRONT_SOURCES shared/src/ks/ks_lex.c shared/src/ks/ks_parse.c shared/src/ks/ks_check.c shared/src/ks/ks_api_table.c
        shared/src/ks/ks_import_js.c)
    add_executable(ks_front_test shared/tests/ks_front_test.c ${KS_FRONT_SOURCES})
    enable_testing()
    add_test(NAME ks_front_test COMMAND ks_front_test ${CMAKE_SOURCE_DIR}/shared/tests/ks)
    # ks_vm_test (WP2): runtime conformance programs (shared/tests/ks/run/*.krnk + .out), number,
    # serialisation and GC unit tests, and the corpus runtime smoke test, over the ks sources
    # only. -DKRUNKNATIVE_KS_SANITIZE=ON builds it with ASan + UBSan (GCC needs libasan).
    option(KRUNKNATIVE_KS_SANITIZE "Build ks_vm_test with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
    add_executable(ks_vm_test shared/tests/ks_vm_test.c ${KS_SOURCES})
    target_compile_definitions(ks_vm_test PRIVATE KS_TEST_DIR="${CMAKE_SOURCE_DIR}/shared/tests/ks")
    target_link_libraries(ks_vm_test PRIVATE m)
    if (KRUNKNATIVE_KS_SANITIZE)
        target_compile_options(ks_vm_test PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
        target_link_libraries(ks_vm_test PRIVATE -fsanitize=address,undefined)
    endif ()
    add_test(NAME ks_vm_test COMMAND ks_vm_test ${CMAKE_SOURCE_DIR}/shared/tests/ks)

    # ks_bytecode_test: KNBC v1 secure bytecode container round-trip, HMAC/structural
    # security rejection tests, and VM numeric loop throughput benchmark.
    add_executable(ks_bytecode_test sdk/tests/ks_bytecode_test.c ${KS_SOURCES})
    target_link_libraries(ks_bytecode_test PRIVATE m)
    if (KRUNKNATIVE_KS_SANITIZE)
        target_compile_options(ks_bytecode_test PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
        target_link_libraries(ks_bytecode_test PRIVATE -fsanitize=address,undefined)
    endif ()
    add_test(NAME ks_bytecode_test COMMAND ks_bytecode_test)

    # gl_feedback_check_test: the debug build's framebuffer / texture feedback-loop assertion
    # (client/include/gl_feedback_check.h, what WebGL and ANGLE reject) in a headless context;
    # exits 77 (skipped) without GL or in a release build (no check)
    add_executable(gl_feedback_check_test client/tests/gl_feedback_check_test.c client/src/headless.c)
    target_include_directories(gl_feedback_check_test PRIVATE client/include)
    target_link_libraries(gl_feedback_check_test PRIVATE glfw m)
    krunknative_link_gl(gl_feedback_check_test)
    krunknative_link_headless(gl_feedback_check_test)
    add_test(NAME gl_feedback_check_test COMMAND gl_feedback_check_test)
    set_tests_properties(gl_feedback_check_test PROPERTIES ENVIRONMENT "KRUNKNATIVE_HEADLESS=1" SKIP_RETURN_CODE 77)

    # texture_checker_test: a missing sky texture (sky.c) and a missing map texture (load_texture) both
    # show the shared missing-texture checker (loaders.c texture_checker); headless GL, run from the repo root
    add_executable(texture_checker_test
 client/tests/texture_checker_test.c
 client/src/loaders.c
 client/src/fast_obj.c
 client/src/sky.c
 client/src/shader.c
 client/src/headless.c
 client/src/stb_image.c
)
    target_link_libraries(texture_checker_test PRIVATE kn_shared)
    target_include_directories(texture_checker_test PRIVATE client/include client/lib)
    target_link_libraries(texture_checker_test PRIVATE freetype glfw Threads::Threads m)
    krunknative_link_gl(texture_checker_test)
    krunknative_link_headless(texture_checker_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(texture_checker_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME texture_checker_test COMMAND texture_checker_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(texture_checker_test PROPERTIES ENVIRONMENT "KRUNKNATIVE_HEADLESS=1" SKIP_RETURN_CODE 77)

    # kn_editor_mcp: Krunker map editor MCP server (tools/editor-mcp/README.md)
    add_subdirectory(tools/editor-mcp)

    # html_runtime_sheet_test: the cascade with the v7 page's sheets plus a runtime one (devconsole.css),
    # and the v10 page with more than 14 author sheets plus runtime sheets (the old 4-bit sheet index)
    if (KRUNKNATIVE_HTML_ENGINE)
        set(KN_ENGINE_DIR client/src/html/engine)
        add_executable(html_runtime_sheet_test ${KN_ENGINE_DIR}/tests/test_runtime_sheet.c ${KN_ENGINE_DIR}/dom.c
                       ${KN_ENGINE_DIR}/css_sheet.c ${KN_ENGINE_DIR}/css_cascade.c ${KN_ENGINE_DIR}/css_values.c
                       ${KN_ENGINE_DIR}/util.c)
        target_include_directories(html_runtime_sheet_test PRIVATE ${KN_ENGINE_DIR} client/include client/lib/lexbor)
        target_link_libraries(html_runtime_sheet_test PRIVATE lexbor m)
        add_test(NAME html_runtime_sheet_test COMMAND html_runtime_sheet_test ${CMAKE_SOURCE_DIR})

        # The engine's standalone unit tests (client/src/html/engine/tests/test_<module>.c), one
        # html_<module>_test each, over only the engine sources it exercises. `make test` (and so CI's
        # `make check`) runs them: `make html-engine-test`, ctest -L '^html-engine$'. A name listed in
        # KN_HTML_ENGINE_KNOWN_FAIL gets the label html-engine-known-fail instead (stale expectations
        # its module's owner has to update; not run by `make test`). The GL ones (gl_backend, image,
        # text, widgets; layout only links text.c) make their context through headless.h
        # (KRUNKNATIVE_HEADLESS=1: an EGL pbuffer, no window) and exit 77 (skipped) without GL.
        set(KN_HTML_ENGINE_KNOWN_FAIL "" CACHE STRING "html_<module>_test names labelled html-engine-known-fail")
        function(krunknative_html_engine_test name)
            cmake_parse_arguments(ARG "GL" "" "SOURCES;ARGS;DEFINES;LIBS" ${ARGN})
            add_executable(${name} ${ARG_SOURCES})
            target_include_directories(${name} PRIVATE ${KN_ENGINE_DIR} client/include client/lib/lexbor)
            target_compile_definitions(${name} PRIVATE ${ARG_DEFINES})
            target_link_libraries(${name} PRIVATE ${ARG_LIBS} m)
            set(env "KRUNKNATIVE_ASSETS_DIR=${CMAKE_SOURCE_DIR}/assets")
            if (ARG_GL)
                target_sources(${name} PRIVATE client/src/headless.c)
                target_link_libraries(${name} PRIVATE glfw)
                krunknative_link_gl(${name})
                krunknative_link_headless(${name})
                list(APPEND env KRUNKNATIVE_HEADLESS=1)
            endif ()
            add_test(NAME ${name} COMMAND ${name} ${ARG_ARGS} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
            set(label html-engine)
            if (name IN_LIST KN_HTML_ENGINE_KNOWN_FAIL)
                set(label html-engine-known-fail)
            endif ()
            set_tests_properties(${name} PROPERTIES LABELS ${label} ENVIRONMENT "${env}" SKIP_RETURN_CODE 77)
            if (NOT CMAKE_VERSION VERSION_LESS 3.22) # no window on any display
                set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "DISPLAY=unset:;WAYLAND_DISPLAY=unset:")
            endif ()
        endfunction ()
        set_tests_properties(html_runtime_sheet_test PROPERTIES LABELS html-engine)

        krunknative_html_engine_test(html_anim_test
            SOURCES ${KN_ENGINE_DIR}/tests/test_anim.c ${KN_ENGINE_DIR}/anim.c ${KN_ENGINE_DIR}/css_values.c
                    ${KN_ENGINE_DIR}/util.c
            DEFINES KN_ANIM_NO_SHEET ARGS ${CMAKE_SOURCE_DIR}/ui/css)
        # the same file's cascade integration (real css_sheet / css_cascade: @property, var() in
        # @keyframes and in animated values, ::before / ::after keys)
        krunknative_html_engine_test(html_anim_cascade_test
            SOURCES ${KN_ENGINE_DIR}/tests/test_anim.c ${KN_ENGINE_DIR}/anim.c ${KN_ENGINE_DIR}/css_values.c
                    ${KN_ENGINE_DIR}/css_sheet.c ${KN_ENGINE_DIR}/css_cascade.c ${KN_ENGINE_DIR}/dom.c ${KN_ENGINE_DIR}/util.c
            DEFINES KN_ANIM_TEST_CASCADE LIBS lexbor ARGS ${CMAKE_SOURCE_DIR}/ui/css)
        krunknative_html_engine_test(html_css_values_test
            SOURCES ${KN_ENGINE_DIR}/tests/test_css_values.c ${KN_ENGINE_DIR}/css_values.c ${KN_ENGINE_DIR}/css_sheet.c
                    ${KN_ENGINE_DIR}/css_cascade.c ${KN_ENGINE_DIR}/dom.c ${KN_ENGINE_DIR}/util.c
            LIBS lexbor ARGS ${CMAKE_SOURCE_DIR})
        krunknative_html_engine_test(html_events_test
            SOURCES ${KN_ENGINE_DIR}/tests/test_events.c ${KN_ENGINE_DIR}/events.c ${KN_ENGINE_DIR}/util.c
            DEFINES KN_EVENTS_STANDALONE LIBS lexbor ARGS ${CMAKE_SOURCE_DIR})
        krunknative_html_engine_test(html_paint_test
            SOURCES ${KN_ENGINE_DIR}/tests/test_paint.c ${KN_ENGINE_DIR}/paint.c ${KN_ENGINE_DIR}/css_values.c
                    ${KN_ENGINE_DIR}/util.c
            LIBS lexbor)
        krunknative_html_engine_test(html_svg_test
            SOURCES ${KN_ENGINE_DIR}/tests/test_svg.c ${KN_ENGINE_DIR}/svg.c ARGS ${CMAKE_SOURCE_DIR})
        file(GLOB KN_ENGINE_LAYOUT_SOURCES CONFIGURE_DEPENDS ${KN_ENGINE_DIR}/layout_*.c)
        krunknative_html_engine_test(html_layout_test GL
            SOURCES ${KN_ENGINE_DIR}/tests/test_layout.c ${KN_ENGINE_LAYOUT_SOURCES}
                    ${KN_ENGINE_DIR}/dom.c ${KN_ENGINE_DIR}/css_sheet.c ${KN_ENGINE_DIR}/css_cascade.c
                    ${KN_ENGINE_DIR}/css_values.c ${KN_ENGINE_DIR}/text.c ${KN_ENGINE_DIR}/util.c
                    ${KN_ENGINE_DIR}/paint.c
            LIBS lexbor freetype ARGS ${CMAKE_SOURCE_DIR})
        krunknative_html_engine_test(html_gl_backend_test GL
            SOURCES ${KN_ENGINE_DIR}/tests/test_gl_backend.c ${KN_ENGINE_DIR}/gl_backend.c client/src/shader.c
                    shared/src/utils.c ${KN_ENGINE_DIR}/css_values.c ${KN_ENGINE_DIR}/util.c
            LIBS lexbor freetype ARGS ${CMAKE_CURRENT_BINARY_DIR}/html_gl_backend_test.ppm)
        krunknative_html_engine_test(html_image_test GL
            SOURCES ${KN_ENGINE_DIR}/tests/test_image.c ${KN_ENGINE_DIR}/image.c ${KN_ENGINE_DIR}/svg.c ${KN_ENGINE_DIR}/webp.c
                    client/src/stb_image.c shared/src/utils.c ${KN_ENGINE_DIR}/css_values.c ${KN_ENGINE_DIR}/util.c
            LIBS lexbor ARGS ${CMAKE_SOURCE_DIR}/ui/)
        krunknative_html_engine_test(html_text_test GL
            SOURCES ${KN_ENGINE_DIR}/tests/test_text.c ${KN_ENGINE_DIR}/text.c
            LIBS freetype ARGS ${CMAKE_SOURCE_DIR}/ui)
        krunknative_html_engine_test(html_widgets_test GL
            SOURCES ${KN_ENGINE_DIR}/tests/test_widgets.c ${KN_ENGINE_DIR}/widgets.c ${KN_ENGINE_DIR}/events.c
                    ${KN_ENGINE_DIR}/dom.c ${KN_ENGINE_DIR}/util.c ${KN_ENGINE_DIR}/css_sheet.c
                    ${KN_ENGINE_DIR}/css_values.c ${KN_ENGINE_DIR}/css_cascade.c ${KN_ENGINE_DIR}/text.c
                    ${KN_ENGINE_DIR}/gl_backend.c client/src/shader.c shared/src/utils.c
            DEFINES KN_REPO_ROOT="${CMAKE_SOURCE_DIR}" KN_WIDGETS_GL KN_EVENTS_STANDALONE
            LIBS lexbor freetype ARGS ${CMAKE_SOURCE_DIR})
        # @media (test_css_media.c: the evaluator, the cascade across viewport changes, v10's svelte.css at 1280 / 1000 px)
        krunknative_html_engine_test(html_css_media_test
            SOURCES ${KN_ENGINE_DIR}/tests/test_css_media.c ${KN_ENGINE_DIR}/dom.c ${KN_ENGINE_DIR}/css_sheet.c
                    ${KN_ENGINE_DIR}/css_cascade.c ${KN_ENGINE_DIR}/css_values.c ${KN_ENGINE_DIR}/util.c
            LIBS lexbor ARGS ${CMAKE_SOURCE_DIR})
        # <video> sidecars (test_video.c: the .knv header, frame index, real sidecars under assets/)
        krunknative_html_engine_test(html_video_test GL
            SOURCES ${KN_ENGINE_DIR}/tests/test_video.c ${KN_ENGINE_DIR}/video.c ${KN_ENGINE_DIR}/image.c
                    ${KN_ENGINE_DIR}/svg.c ${KN_ENGINE_DIR}/webp.c ${KN_ENGINE_DIR}/util.c ${KN_ENGINE_DIR}/css_values.c client/src/stb_image.c shared/src/utils.c shared/src/knv.c
            LIBS lexbor ARGS ${CMAKE_SOURCE_DIR})
    endif ()

    # ui_test: engine driver for dumps, probes, renders and benchmarks
    # (client/src/html/ui_test.c holds the subcommand table). It is the engine plus
    # the minimum of the client it needs: shader.c (shader_compile) and the shared
    # sources (assets_path, read_file). Built with `make ui-test`.
    if (KRUNKNATIVE_HTML_ENGINE)
        add_executable(ui_test
 client/src/html/ui_test.c
 client/src/shader.c
 client/src/png_write.c
 client/src/headless.c
 ${HTML_ENGINE_SOURCES} ${HTML_ENGINE_HEADERS}
)
        target_link_libraries(ui_test PRIVATE kn_shared)
        krunknative_add_html_sources(ui_test ENGINE SOURCES html_ui.c html_dom_core.c)
        target_link_libraries(ui_test PRIVATE lexbor freetype glfw Threads::Threads m)
        krunknative_link_gl(ui_test)
        krunknative_link_headless(ui_test)
        if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
            target_link_libraries(ui_test PRIVATE ws2_32) # shared/src/net.c
        endif ()
    endif ()

    # canvas2d_test: the KrunkScript GAME.OVERLAY canvas (client/src/ks/canvas2d.c + ks_overlay.c)
    # replaying a tools/canvas2d scene into a PNG; tools/canvas2d/run.sh diffs it against
    # headless Chromium's Canvas 2D. Needs only GL, FreeType and the shared sources.
    add_executable(canvas2d_test
 tools/canvas2d/canvas2d_test.c
 client/src/ks/canvas2d.c
 client/src/ks/ks_overlay.c
 client/src/ks/ks_overlay_scene.c
 client/src/shader.c
 client/src/png_write.c
 client/src/headless.c
 client/src/stb_image.c
)
    target_link_libraries(canvas2d_test PRIVATE kn_shared)
    target_include_directories(canvas2d_test PRIVATE client/include)
    target_link_libraries(canvas2d_test PRIVATE freetype glfw Threads::Threads m)
    krunknative_link_gl(canvas2d_test)
    krunknative_link_headless(canvas2d_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(canvas2d_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # billboard_ad_test: the server's billboard ad (client/src/billboard_ad.c): packets -> INIT,
    # the BILLBOARD surfaces of five maps, the createCanvasAD canvas (headless GL, --headless;
    # run from the repo root).
    add_executable(billboard_ad_test
 client/tests/billboard_ad_test.c
 client/src/billboard_ad.c
 client/src/ks/canvas2d.c
 client/src/shader.c
 client/src/png_write.c
 client/src/headless.c
 client/src/stb_image.c
)
    target_link_libraries(billboard_ad_test PRIVATE kn_shared)
    target_include_directories(billboard_ad_test PRIVATE client/include)
    target_link_libraries(billboard_ad_test PRIVATE freetype glfw Threads::Threads m)
    krunknative_link_gl(billboard_ad_test)
    krunknative_link_headless(billboard_ad_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(billboard_ad_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # gltf_test: the GLTF loader (client/src/gltf.c) on v7.1.4 animated store models through the
    # pet path (client/src/pets.c), the pets.js follow AI and the skin animations (skin_fx.c).
    # Headless GL (--headless); run from the repo root (WP-F, doc/v7/player-viewer.md).
    add_executable(gltf_test
        tools/gltf_test/gltf_test.c
        client/src/gltf.c
        client/src/fbx_gltf.c
        client/lib/ufbx/ufbx.c
        client/src/gltf_meshopt.c
        client/src/pets.c
        client/src/skin_fx.c
        client/src/mod_shader_graph.c # skin_fx's customShader graphs (graph_material)
        client/src/skin_video.c
        client/src/cosmetics.c
        client/src/viewer/viewer_store.c
        client/src/viewer/viewer_store_table.c
        client/src/mesh.c
        client/src/loaders.c
        client/src/fast_obj.c
        client/src/shader.c
        client/src/materials/basic.c
        client/src/headless.c
        client/src/stb_image.c
        ${SHARED_HEADERS} ${SHARED_SOURCES})
    target_include_directories(gltf_test PRIVATE client/include client/lib)
    target_link_libraries(gltf_test PRIVATE freetype glfw Threads::Threads m)
    krunknative_link_gl(gltf_test)
    krunknative_link_headless(gltf_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(gltf_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    # headless from the repo root (it loads assets/); 77 = skipped without the game content or GL
    add_test(NAME gltf_test COMMAND gltf_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(gltf_test PROPERTIES ENVIRONMENT "KRUNKNATIVE_HEADLESS=1" SKIP_RETURN_CODE 77 TIMEOUT 300)

    # projectiles_render_test: thrown-knife visuals over the owner's "pr" / "pre" sequences (stuck
    # knives keep their end, the throw's charge speed). GL-free: it includes projectiles_render.c and
    # stubs the mesh / scene / loader calls, so the GL target only provides headers.
    add_executable(projectiles_render_test client/tests/projectiles_render_test.c)
    target_link_libraries(projectiles_render_test PRIVATE kn_shared)
    target_include_directories(projectiles_render_test PRIVATE client/include client/lib)
    target_link_libraries(projectiles_render_test PRIVATE freetype glfw m)
    krunknative_link_gl(projectiles_render_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(projectiles_render_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # death_cam_test: the death chase camera (client/src/menu_view.c) stays near the death position
    # and out of solid boxes (walls behind the victim, long frames, Kanji / Sandstorm spawns). GL-free:
    # it includes menu_view.c and stubs spectate_active, the GL target only provides headers.
    add_executable(death_cam_test client/tests/death_cam_test.c)
    target_link_libraries(death_cam_test PRIVATE kn_shared)
    target_include_directories(death_cam_test PRIVATE client/include client/lib)
    target_link_libraries(death_cam_test PRIVATE freetype glfw m)
    krunknative_link_gl(death_cam_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(death_cam_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # gamepad_test: the controller module (client/src/gamepad.c) against v10.0.2's Gamepad class and
    # CONTROLS' controller block: trigger, 8-way left stick, KrunkScript hooks, Disable Controllers.
    # Window-free: it includes gamepad.c and stubs GLFW's joystick API (GLFW only provides headers).
    add_executable(gamepad_test client/tests/gamepad_test.c)
    target_include_directories(gamepad_test PRIVATE client/include client/lib $<TARGET_PROPERTY:glfw,INTERFACE_INCLUDE_DIRECTORIES>
                               $<TARGET_PROPERTY:freetype,INTERFACE_INCLUDE_DIRECTORIES>)
    target_link_libraries(gamepad_test PRIVATE m)
    add_test(NAME gamepad_test COMMAND gamepad_test)

    # mesh_cache_test: mesh_update_transform_matrix's cached world matrix (client/src/mesh.c) stays the
    # freshly computed one through every kind of transform-chain change. Includes mesh.c; GL-free.
    add_executable(mesh_cache_test client/tests/mesh_cache_test.c)
    target_include_directories(mesh_cache_test PRIVATE client/include client/lib $<TARGET_PROPERTY:glfw,INTERFACE_INCLUDE_DIRECTORIES>
                               $<TARGET_PROPERTY:freetype,INTERFACE_INCLUDE_DIRECTORIES>)
    target_link_libraries(mesh_cache_test PRIVATE m)
    add_test(NAME mesh_cache_test COMMAND mesh_cache_test)

    # third_person_test: the KrunkNative third-person camera (client/src/third_person_cam.c): the
    # collision pull-in (world_solid_fraction: boxes, map triangles, terrain) on synthetic walls and
    # every Kanji / Sandstorm spawn, the aim correction, the server's `thirdperson` permission.
    # GL-free: it includes third_person_cam.c, the GL target only provides headers.
    add_executable(third_person_test client/tests/third_person_test.c)
    target_link_libraries(third_person_test PRIVATE kn_shared)
    target_include_directories(third_person_test PRIVATE client/include client/lib)
    target_link_libraries(third_person_test PRIVATE freetype glfw m)
    krunknative_link_gl(third_person_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(third_person_test PRIVATE ws2_32) # shared/src/net.c
    endif ()

    # class_camera_test: v10.0.3's class camera (client/src/class_camera.c): updateCamMouse's freeMouse /
    # aimFov, the offset pose (parallel with camRot, lookAt with freeMouse, the Orthographic camera at a world
    # point), the cursor's aim on the 3rd Person / Platformer planes, lockCamP / lckCmYR / yCmLim and a map's
    # config.cls. GL-free: it includes class_camera.c, the GL target only provides headers.
    add_executable(class_camera_test client/tests/class_camera_test.c)
    target_link_libraries(class_camera_test PRIVATE kn_shared)
    target_include_directories(class_camera_test PRIVATE client/include client/lib)
    target_link_libraries(class_camera_test PRIVATE freetype glfw m)
    krunknative_link_gl(class_camera_test)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(class_camera_test PRIVATE ws2_32) # shared/src/net.c
    endif ()
    add_test(NAME class_camera_test COMMAND class_camera_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    # BACKEND SERVICES (services/, doc/backend.md): knsvc (+ knsvc_db, kn_migrate and the
    # brain when libpq is available). Optional; never affects the game targets. Tests: ctest.
    option(KRUNKNATIVE_SERVICES "Build the backend services (services/; needs OpenSSL, libpq for the DB parts)" ON)
    if (KRUNKNATIVE_SERVICES AND NOT CMAKE_SYSTEM_NAME STREQUAL "Windows" AND EXISTS ${CMAKE_SOURCE_DIR}/services/CMakeLists.txt)
        enable_testing()
        add_subdirectory(services)
    endif ()

    # Game server brain client (server/src/brain.c, doc/backend.md section 8): links the
    # libpq-free knsvc when it was built; without it server_bin stays standalone-only.
    if (TARGET knsvc)
        target_link_libraries(${SERVER_BINARY} PRIVATE knsvc)
        target_compile_definitions(${SERVER_BINARY} PRIVATE KRUNKNATIVE_HAVE_KNSVC=1)
        # Krunker Strike director tickets (server/src/director_gate.c): the director's own ticket
        # code (services/strike/director_ticket.c), so both sides sign / verify the same way
        target_sources(${SERVER_BINARY} PRIVATE services/strike/director_ticket.c)
        target_include_directories(${SERVER_BINARY} PRIVATE services/strike)
    endif ()

    # v10_bridge (server/bridge/): the official Krunker v10 client's WebSocket (msgpack, v10 labels) <-> a
    # KrunkerBox game server's TCP (knet frames). The C port of net-bridge/v10Proxy.ts and v10Translate.ts;
    # knsvc serves the WebSocket and the codec is the official one (shared/src/krunker_proto.c). Only with knsvc.
    if (TARGET knsvc)
        set(V10_CODEC_SOURCES shared/src/krunker_proto.c shared/src/krunker_build_live.c shared/src/auth_join.c shared/src/progression.c shared/src/season.c
            shared/src/rules/v10/network_sounds_v10.c # the "s" / "so" / "sso" ids (v10_map_sound)
            shared/src/modes/mode_columns.c) # each mode's teams, endStats and leaderStats (the "7" and end tables)
        add_executable(v10_bridge server/bridge/v10_bridge_main.c server/bridge/v10_bridge.c server/bridge/v10_translate.c
            ${V10_CODEC_SOURCES})
        target_include_directories(v10_bridge PRIVATE server/bridge shared/include)
        target_link_libraries(v10_bridge PRIVATE knsvc cJSON m Threads::Threads)
        target_compile_definitions(v10_bridge PRIVATE _GNU_SOURCE)
        target_compile_options(v10_bridge PRIVATE -Wall -Wextra -Wno-unused-parameter)

        # the translation's unit tests: the TS fixtures (net-bridge/v10Proxy.test.ts) and the TS codec's bytes
        add_executable(v10_translate_test server/tests/v10_translate_test.c server/bridge/v10_translate.c ${V10_CODEC_SOURCES}
                       shared/src/weapons/weapons.c)
        target_include_directories(v10_translate_test PRIVATE server/bridge shared/include)
        target_link_libraries(v10_translate_test PRIVATE cJSON m)
        target_compile_definitions(v10_translate_test PRIVATE _GNU_SOURCE)
        target_compile_options(v10_translate_test PRIVATE -Wall -Wextra -Wno-unused-parameter)
        add_test(NAME v10_translate_test COMMAND v10_translate_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

        # the bridge over real loopback sockets: a fake KrunkerBox server, the bridge and the v10 client's WebSocket
        add_executable(v10_bridge_test server/tests/v10_bridge_test.c server/bridge/v10_bridge.c server/bridge/v10_translate.c
            ${V10_CODEC_SOURCES})
        target_include_directories(v10_bridge_test PRIVATE server/bridge shared/include)
        target_link_libraries(v10_bridge_test PRIVATE knsvc cJSON m Threads::Threads)
        target_compile_definitions(v10_bridge_test PRIVATE _GNU_SOURCE)
        target_compile_options(v10_bridge_test PRIVATE -Wall -Wextra -Wno-unused-parameter)
        add_test(NAME v10_bridge_test COMMAND v10_bridge_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif ()
endif ()

# kn_klog (above) for every executable here: the launcher, the asset and host tests and the webview test compile
# client sources that reference g_kn_debug_level. Only executables: the third-party subprojects stay untouched.
get_property(kn_root_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(kn_t IN LISTS kn_root_targets)
    get_target_property(kn_type ${kn_t} TYPE)
    if(kn_type STREQUAL "EXECUTABLE")
        target_link_libraries(${kn_t} PRIVATE kn_klog)
    endif()
endforeach()
