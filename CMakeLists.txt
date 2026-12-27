# https://cliutils.gitlab.io/modern-cmake/

cmake_minimum_required(VERSION 3.10...3.27)

project(
  Wish
  VERSION 1.0
  LANGUAGES CXX)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# SKBUILD is set by scikit-build-core (bindings/python/pyproject.toml) when
# building the `wish-abi` wheel, whose build.targets=["wish_client_dll",
# "wish_server_dll"] only needs those two ABI shared libraries. Pre-seed
# these *before* the option() calls below (a CACHE variable that already
# exists is left alone by option(), so setting it first is what makes it
# stick) so a bare `pip install -e` without explicit -D flags still gets a
# wheel-appropriate configuration: no test suite, both ABI DLLs on. This
# deliberately leaves WISH_ENABLE_IMGUI/SDL3/WEB at their normal ON
# defaults -- wish_server_dll (see below) is meant to expose real SDL3/web
# rendering, not a headless stub.
if(SKBUILD)
  set(WISH_BUILD_TESTS        OFF CACHE BOOL "" FORCE)
  set(WISH_BUILD_SHARED       ON  CACHE BOOL "" FORCE)
  set(WISH_BUILD_SERVER_SHARED ON CACHE BOOL "" FORCE)
endif()

option(WISH_BUILD_TESTS      "Build the wish tests"                            ON)
option(WISH_ENABLE_IMGUI     "Build the imgui renderer"                       ON)
option(WISH_ENABLE_SDL3      "Build the SDL3 renderer and calculator example" ON)
option(WISH_ENABLE_WEB       "Build the web renderer (browser + WebSocket backend)" ON)
option(WISH_ENABLE_AUTOMATION "Build the automation query API (headless UI automation for \
     AI agents / e2e tests): browser-driven via Playwright when WISH_ENABLE_WEB is on, and/or \
     native ABI-driven automation (no browser) when WISH_ENABLE_SDL3 is on -- requires at \
     least one of the two" OFF)
option(WISH_ENABLE_MEDIA     "Server-side audio playback (miniaudio, no system dependency)" ON)
option(WISH_BUILD_SHARED     "Build wish_client shared library with C ABI"   ON)
option(WISH_BUILD_SERVER_SHARED "Build wish_server shared library with C ABI, hosting/rendering a session via SDL3, the web renderer, or a headless console dump" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

# Every vendored static-lib dependency below (SDL3, Dear ImGui, civetweb,
# libcurl, mbedtls, miniz, ...) must be compiled with -fPIC to be linkable
# into wish_server_dll (a SHARED library) -- setting this once, globally,
# before any add_subdirectory() pulls those in is simpler and more robust
# than relying on each vendored project's own CMakeLists to opt in, and
# costs nothing on the executable-only build path (PIE executables are
# already the norm on modern Linux/macOS toolchains; MSVC ignores this).
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Automation has no renderer to extend without at least one of the two
# backends that implement it: the web renderer's browser/WebSocket surface
# (src/web/), or the SDL3 renderer's native ABI-driven surface
# (src/automation/DESIGN.md's "Native (ABI-based) automation" section).
if(WISH_ENABLE_AUTOMATION AND NOT (WISH_ENABLE_WEB OR WISH_ENABLE_SDL3))
  message(FATAL_ERROR "WISH_ENABLE_AUTOMATION requires WISH_ENABLE_WEB=ON and/or WISH_ENABLE_SDL3=ON")
endif()

# Disable bison's own test suite in this build; wish manages its own tests
# and adds GoogleTest directly from bison's extern/ directory.
set(PACKAGE_TESTS OFF CACHE BOOL "Build bison tests" FORCE)
add_subdirectory("extern/bison")

# extern/* dependencies are git submodules (see .gitmodules), not fetched via
# FetchContent -- a plain `git submodule update --init --recursive` has no
# concept of the WISH_ENABLE_* options below and would unconditionally check
# out every optional dependency's source tree. wish_ensure_submodules()
# reproduces FetchContent's old lazy-fetch behavior: only clone the paths a
# given if(WISH_ENABLE_...) block actually needs. A no-op (and network-free)
# once a submodule is already checked out.
function(wish_ensure_submodules)
  # CMAKE_CURRENT_SOURCE_DIR, not CMAKE_SOURCE_DIR: this function runs in
  # wish's own directory scope even when wish is add_subdirectory()'d from
  # an outer project (function() calls don't change directory scope), but
  # CMAKE_SOURCE_DIR always names the outermost project's root -- using it
  # here would run `git submodule update` against the wrong repository.
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(
      COMMAND git submodule update --init -- ${ARGN}
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
      RESULT_VARIABLE _wish_submodule_result
    )
    if(NOT _wish_submodule_result EQUAL 0)
      message(FATAL_ERROR "Failed to init git submodule(s): ${ARGN}")
    endif()
  endif()
endfunction()

if(WISH_ENABLE_IMGUI)
  wish_ensure_submodules(extern/imgui extern/implot extern/implot3d extern/imgui_color_text_edit)
  set(imgui_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/extern/imgui)
  set(implot_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/extern/implot)
  set(implot3d_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/extern/implot3d)
  set(imgui_color_text_edit_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/extern/imgui_color_text_edit)

  add_library(imgui_core STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${implot_SOURCE_DIR}/implot.cpp
    ${implot_SOURCE_DIR}/implot_items.cpp
    ${implot3d_SOURCE_DIR}/implot3d.cpp
    ${implot3d_SOURCE_DIR}/implot3d_items.cpp
    ${implot3d_SOURCE_DIR}/implot3d_meshes.cpp
    ${imgui_color_text_edit_SOURCE_DIR}/TextEditor.cpp
    ${imgui_color_text_edit_SOURCE_DIR}/TextDiff.cpp
  )
  target_include_directories(imgui_core PUBLIC
    ${imgui_SOURCE_DIR}
    ${implot_SOURCE_DIR}
    ${implot3d_SOURCE_DIR}
    ${imgui_color_text_edit_SOURCE_DIR}
  )
  set_target_properties(imgui_core PROPERTIES FOLDER extern)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_SDL3)
  wish_ensure_submodules(extern/sdl3 extern/sdl3_image)
  set(SDL_X11_XSCRNSAVER OFF CACHE BOOL "" FORCE)
  set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)
  # Disable AVIF (needs dav1d + NASM) and JXL before SDL3_image is configured.
  set(SDLIMAGE_AVIF OFF CACHE BOOL "" FORCE)
  set(SDLIMAGE_JXL  OFF CACHE BOOL "" FORCE)
  add_subdirectory(extern/sdl3)
  add_subdirectory(extern/sdl3_image)

  # imgui docking branch ships SDL3 backend sources; add them to imgui_core.
  target_sources(imgui_core PRIVATE
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp
  )
  target_include_directories(imgui_core PUBLIC ${imgui_SOURCE_DIR}/backends)
  target_link_libraries(imgui_core PUBLIC SDL3::SDL3)
endif()

# ── civetweb — HTTP/WebSocket server ─────────────────────────────────────────
#
# Unconditional (not gated by WISH_ENABLE_IMGUI/WISH_ENABLE_WEB): net::http_get
# (src/net/http_client.hpp) previously used civetweb's client API to fetch
# http(s):// Image::src/font_path URLs, but civetweb's SSL support is Windows-
# hostile (compile-time-hardcoded dynamic-loading DLL names it doesn't expose
# a way to override, and a WebSocket-handshake crash under one of its OpenSSL
# API variants if the DLL isn't found -- see git history for the investigation).
# net::http_get is now built on libcurl instead (see the libcurl block below),
# so civetweb here is purely an HTTP+WebSocket *server* -- used by the web
# renderer as an embedded server (WISH_ENABLE_WEB, see
# src/web/civetweb_server.cpp) and by tests as a throwaway local HTTP server
# (tests/test_file_service.cpp's TestHttpServer). Neither needs TLS: the
# server side only ever binds to 127.0.0.1 for local dev/test tooling.
#
# Still gated on NOT ANDROID, despite being otherwise unconditional: the
# Android JNI binding (bindings/android/jni, see the `if(ANDROID)` block
# below) only ever builds wish_client_dll, never wish_server, so it has no
# use for civetweb -- and, more importantly, its sibling libcurl block right
# below unconditionally requires system OpenSSL, which a stock NDK sysroot
# does not provide (see that block's own comment). Both blocks are gated
# together so wish_server's HTTP/WebSocket sources (src/net/http_client.*,
# src/web/civetweb_server.*) stay linkable against real targets on every
# platform that actually builds wish_server.
#
# Also skipped under EMSCRIPTEN (the browser build, see docs/building.md's
# "WebAssembly" section): a browser tab can't listen on a socket, and curl
# needs real sockets plus OpenSSL. net::http_get is backed by
# emscripten_fetch there instead (src/net/http_client_emscripten.cpp).
if(NOT ANDROID AND NOT EMSCRIPTEN)
wish_ensure_submodules(extern/civetweb)
set(CIVETWEB_ENABLE_WEBSOCKETS        ON  CACHE BOOL "" FORCE)
set(CIVETWEB_ENABLE_SSL               OFF CACHE BOOL "" FORCE)
set(CIVETWEB_BUILD_TESTING            OFF CACHE BOOL "" FORCE)
set(CIVETWEB_ENABLE_SERVER_EXECUTABLE OFF CACHE BOOL "" FORCE)
set(CIVETWEB_INSTALL_EXECUTABLE       OFF CACHE BOOL "" FORCE)
# civetweb's own CMakeLists defaults this ON and adds -fsanitize=address
# -fsanitize=undefined to its Debug compile flags without propagating them
# to consumers' link flags, so any Debug build (e.g. VSCode CMake Tools'
# default config) fails to link with undefined __ubsan_handle_*/__asan_*
# references. wish doesn't build the rest of the project with sanitizers,
# so civetweb shouldn't either.
set(CIVETWEB_ENABLE_ASAN              OFF CACHE BOOL "" FORCE)
# civetweb's own CMakeLists defaults this ON in Debug builds, adding
# -DDEBUG to its compile flags. That enables civetweb's internal
# DEBUG_TRACE_FUNC, which unconditionally fprintf()s raw '\n'-terminated
# lines straight to stdout -- noisy, and (before the bison::term::terminal
# stdio redirect) a source of "staircase" output under --transport=term's
# raw-mode terminal. civetweb is a vendored stable dependency here, not
# something wish is developing, so its internal tracing has no value to us.
set(CIVETWEB_ENABLE_DEBUG_TOOLS        OFF CACHE BOOL "" FORCE)
# civetweb v1.16's own CMakeLists declares cmake_minimum_required(3.3),
# which CMake 4+ refuses to configure without an explicit policy floor.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
add_subdirectory(extern/civetweb)
unset(CMAKE_POLICY_VERSION_MINIMUM)
set_target_properties(civetweb-c-library PROPERTIES FOLDER extern)
# civetweb's master accept-loop only checks its stop flag once per
# SOCKET_TIMEOUT_QUANTUM (2000ms by default), so mg_stop() can otherwise
# block for up to 2s -- multiplied across every test that starts a
# civetweb_server. This only affects shutdown latency, not runtime
# behavior.
target_compile_definitions(civetweb-c-library PRIVATE SOCKET_TIMEOUT_QUANTUM=100)

# ── libcurl — HTTP/HTTPS client ──────────────────────────────────────────────
#
# Backs net::http_get (src/net/http_client.cpp), used by
# file_service::resolve_or_fetch to download http(s):// resource URLs.
# Windows uses curl's Schannel backend (native OS TLS, no external OpenSSL
# DLL dependency); Linux/MSYS2 link the ambient system OpenSSL, same as
# every other TLS-using tool on those platforms. This whole block is skipped
# on ANDROID (see the `if(NOT ANDROID)` wrapping this and the civetweb block
# above) -- a stock NDK sysroot ships no OpenSSL for find_package(OpenSSL)
# to find, and the Android JNI binding never builds wish_server (the only
# consumer of net::http_get) in the first place.
wish_ensure_submodules(extern/curl)
set(BUILD_CURL_EXE       OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS    OFF CACHE BOOL "" FORCE)
set(CURL_DISABLE_INSTALL ON  CACHE BOOL "" FORCE)
set(BUILD_TESTING        OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBPSL      OFF CACHE BOOL "" FORCE)
set(CURL_ZLIB            OFF CACHE BOOL "" FORCE)
# net::http_get only needs plain http(s) GET; disable every other protocol
# curl supports to shrink the build and its dependency surface.
foreach(proto IN ITEMS DICT FILE FTP GOPHER IMAP LDAP LDAPS MQTT POP3 RTSP SMB SMTP TELNET TFTP)
  set(CURL_DISABLE_${proto} ON CACHE BOOL "" FORCE)
endforeach()
if(WIN32)
  set(CURL_USE_SCHANNEL ON CACHE BOOL "" FORCE)
else()
  set(CURL_USE_OPENSSL  ON CACHE BOOL "" FORCE)
endif()
add_subdirectory(extern/curl)
# "libcurl" is only an ALIAS (curl's own CMakeLists.txt) for whichever of
# libcurl_static/libcurl_shared BUILD_SHARED_LIBS selected -- set_target_properties
# rejects ALIAS targets, so target the real one directly.
set_target_properties(libcurl_static PROPERTIES FOLDER extern)
endif()  # NOT ANDROID AND NOT EMSCRIPTEN (civetweb + libcurl)

# Single-header image codecs, vendored via extern/stb. Unconditional (not
# gated by WISH_ENABLE_IMGUI/WEB/SDL3, unlike most renderer-only bits above)
# because more than one thing needs it, at different layers:
#   - stb_image.h (read side) backs web_renderer::get_or_load_texture --
#     WISH_ENABLE_SDL3 (and its transitive SDL3_image dependency) is not
#     guaranteed to be on in a web-only build, so that backend needs its own
#     decoder.
#   - stb_image_write.h (write side) backs sdl3_renderer's automation
#     screenshot capture (capture_frame_png(), see src/automation/DESIGN.md)
#     when automation is enabled alongside SDL3.
#   - modules/bdg/desktop/pix's *client-side* thumbnail/preview pipeline
#     (decode via stb_image.h, resize via stb_image_resize2.h, re-encode via
#     stb_image_write.h) needs all three regardless of which server
#     renderer(s) this build enables -- see wish_finalize_app_modules() in
#     cmake/WishModules.cmake, which links this into module client code
#     when the target exists.
# This is an INTERFACE library (include paths only, nothing compiled here),
# so making it always available costs nothing beyond fetching the submodule.
wish_ensure_submodules(extern/stb)
add_library(stb_image INTERFACE)
target_include_directories(stb_image INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/extern/stb)

# ── miniz — zip (de)compression, used to unpack embedded resources ───────────

wish_ensure_submodules(extern/miniz)
# miniz's own CMakeLists defaults these ON only when built standalone; force
# off defensively, matching the SDLIMAGE_AVIF/SDLIMAGE_JXL pattern above.
set(BUILD_TESTS     OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES  OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/miniz)
# zip's client-side module code (modules/bdg/desktop/zip/client/)
# links miniz into wish_client_dll (a SHARED library) when WISH_BUILD_SHARED
# is ON -- without PIC, linking this static lib into a .so fails with
# "relocation ... can not be used when making a shared object", the same
# reason wish_client/wish_server (above/below) already set this.
set_target_properties(miniz PROPERTIES FOLDER extern
    POSITION_INDEPENDENT_CODE ON)

# ── Audio playback — miniaudio (submodule) + stb_vorbis (extern/stb) ──────────
#
# Server-only: the client libraries never link it. miniaudio decodes WAV,
# FLAC, MP3 and (with stb_vorbis) Ogg Vorbis and drives the sound card,
# loading the platform audio API at runtime, so there is no system
# dependency to install. Needs the render loop (imgui) to pump players.

if(WISH_ENABLE_MEDIA AND WISH_ENABLE_IMGUI AND NOT ANDROID)
  wish_ensure_submodules(extern/miniaudio)
  add_library(miniaudio INTERFACE)
  target_include_directories(miniaudio INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/extern/miniaudio)
  message(STATUS "wish: audio playback ON (miniaudio)")
else()
  set(WISH_ENABLE_MEDIA OFF)
endif()

# ── Embedded resources — zip the asset tree, then embed as one byte array ────
#
# wish_generate_embedded_resources() (cmake/WishResources.cmake) does the
# actual work; it's called at the finalize point below (alongside
# wish_generate_module_registry()/wish_finalize_app_modules()), after every
# wish_add_module()/wish_add_collection() call, so enabled modules'
# resources/embedded/ trees are folded in too.
include(cmake/WishResources.cmake)

# ── wish_client — lightweight C++ client (no renderer, no UI elements) ────────

add_library(wish_client STATIC
  src/client/client.hpp
  src/client/client.cpp
  src/client/app_registry.hpp
  src/client/app_registry.cpp
  src/client/desktop_endpoint.hpp
  src/client/desktop_endpoint.cpp
  src/client/wish_app_host.hpp
  src/client/media_player.hpp
  src/client/resource_sync.hpp
  src/client/user_store_rpc.hpp
  src/ui/ui_descriptor.hpp
  src/ui/ui_descriptor.cpp
  src/ui/yaml_json.hpp
  src/context/wish_home.hpp
  src/context/wish_home.cpp
  src/context/os_user.hpp
  src/context/os_user.cpp
  src/context/settings_schema.hpp
  src/context/settings_schema.cpp
  src/i18n/translations.hpp
  src/i18n/translations.cpp
)
set_target_properties(wish_client PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(wish_client
    PUBLIC
        src
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison
    PRIVATE
        # nlohmann/json and libyaml headers; only needed by src/ui/ui_descriptor.cpp.
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison/extern/json/single_include
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison/extern/yaml/include
)
target_link_libraries(wish_client PUBLIC bison)
# libyaml is needed by ui_descriptor.cpp; PRIVATE because it is an impl detail.
target_link_libraries(wish_client PRIVATE yaml)
if(WIN32)
  # GetUserNameW() in src/context/os_user.cpp.
  target_link_libraries(wish_client PRIVATE advapi32)
endif()

# ── wish_server — server, renderer, and all UI elements (heavy stack) ─────────

add_library(wish_server STATIC
  src/wish.hpp
  src/resources/resource_store.hpp
  src/server/registry.hpp
  src/ui/ui_importer.hpp
  src/ui/ui_element.hpp
  src/ui/dock_layout_spec.hpp
  src/context/context.hpp
  src/server/renderer.hpp
  src/server/console_renderer.hpp
  src/context/file_service.hpp
  src/context/logger.hpp
  src/context/style_service.hpp
  src/context/persistent_store.hpp
  src/context/settings_store.hpp
  src/context/user_store_service.hpp
  src/server/server.hpp
  src/server/notifications.hpp
  src/server/notification_service.hpp
  src/server/perf_stats.hpp
  src/server/machine_info.hpp
  src/auth/local_auth_module.hpp
  src/standalone/standalone.hpp
  src/ui/forms/form.hpp
  src/ui/forms/file_browser_utils.hpp
  src/wish.cpp
  src/resources/resource_store.cpp
  src/server/registry.cpp
  src/ui/ui_importer.cpp
  src/ui/ui_element.cpp
  src/ui/ui_schema_help.cpp
  src/context/context.cpp
  src/server/renderer.cpp
  src/server/console_renderer.cpp
  src/context/file_service.cpp
  src/context/logger.cpp
  src/context/style_service.cpp
  src/context/persistent_store.cpp
  src/context/settings_store.cpp
  src/context/user_store_service.cpp
  src/server/server.cpp
  src/server/notifications.cpp
  src/server/notification_service.cpp
  src/server/perf_stats.cpp
  src/server/machine_info.cpp
  src/auth/local_auth_module.cpp
  src/standalone/standalone.cpp
  src/ui/ui_template.cpp
  src/ui/ui_elements/element.cpp
  src/ui/ui_elements/layout.cpp
  src/ui/ui_elements/splitter.cpp
  src/ui/ui_elements/spring.cpp
  src/ui/ui_elements/window.cpp
  src/ui/ui_elements/label.cpp
  src/ui/ui_elements/button.cpp
  src/ui/ui_elements/checkbox.cpp
  src/ui/ui_elements/slider.cpp
  src/ui/ui_elements/input_text.cpp
  src/ui/ui_elements/image.cpp
  src/ui/ui_elements/separator.cpp
  src/ui/ui_elements/menu.cpp
  src/ui/ui_elements/desktop_shell.cpp
  src/ui/ui_elements/tabs.cpp
  src/ui/ui_elements/tree.cpp
  src/ui/ui_elements/combo.cpp
  src/ui/ui_elements/radio_button.cpp
  src/ui/ui_elements/progress_bar.cpp
  src/ui/ui_elements/input_number.cpp
  src/ui/ui_elements/drag.cpp
  src/ui/ui_elements/selectable.cpp
  src/ui/ui_elements/shortcut.cpp
  src/ui/ui_elements/docking.cpp
  src/ui/ui_elements/table.cpp
  src/ui/ui_elements/text_editor.cpp
  src/ui/ui_elements/graph_node.cpp
  src/ui/ui_elements/treemap.cpp
  src/ui/treemap_layout.cpp
  src/ui/ui_elements/color_edit.cpp
  src/ui/ui_elements/object_inspector.cpp
  src/ui/plot_elements/plot.cpp
  src/ui/plot_elements/plot_series.cpp
  src/ui/plot_elements/plot_bars.cpp
  src/ui/plot_elements/plot_histogram.cpp
  src/ui/plot_elements/plot_heatmap.cpp
  src/ui/plot_elements/plot_pie.cpp
  src/ui/plot_elements/plot_annotations.cpp
  src/ui/plot3d_elements/plot3d.cpp
  src/ui/plot3d_elements/plot3d_series.cpp
  src/ui/plot3d_elements/plot3d_surface.cpp
  src/ui/plot3d_elements/plot3d_mesh.cpp
  src/ui/plot3d_elements/plot3d_annotations.cpp
  src/ui/forms/form.cpp
  src/ui/forms/file_browser_utils.cpp
  src/ui/forms/file_dialog.cpp
  src/ui/forms/message_box.cpp
  src/ui/forms/progress_box.cpp
  src/ui/forms/properties_dialog.cpp
)

# src/net/http_client.* (net::http_get, used by file_service::resolve_or_fetch
# for http(s):// resource URLs) needs libcurl, which -- like civetweb -- isn't
# built under ANDROID (see that block's comment near the top of this file).
# wish_server is never actually built for the Android JNI binding (it only
# needs wish_client_dll), so leaving this out costs that platform nothing.
if(EMSCRIPTEN)
  # Browser build: the browser's own fetch() via emscripten_fetch, in its
  # synchronous mode (allowed off the main thread with -pthread, which is
  # where file_service::resolve_or_fetch runs -- RMI dispatch workers).
  target_sources(wish_server PRIVATE
    src/net/http_client.hpp
    src/net/http_client_emscripten.cpp
  )
  target_link_options(wish_server PUBLIC "-sFETCH=1")
elseif(NOT ANDROID)
  target_sources(wish_server PRIVATE
    src/net/http_client.hpp
    src/net/http_client.cpp
  )
endif()

if(WISH_ENABLE_IMGUI)
  target_sources(wish_server PRIVATE
    src/imgui/imgui_renderer.hpp
    src/imgui/imgui_renderer.cpp
    src/imgui/imgui_dock_layout.hpp
    src/imgui/imgui_dock_layout.cpp
    src/imgui/imgui_clip.hpp
    src/imgui/imgui_clip.cpp
    src/imgui/imgui_table_fit.hpp
    src/imgui/imgui_table_fit.cpp
    src/imgui/imgui_icon_widgets.hpp
    src/imgui/imgui_desktop_shell.hpp
    src/imgui/imgui_desktop_shell.cpp
    src/imgui/imgui_notifications.hpp
    src/imgui/imgui_notifications.cpp
    src/imgui/imgui_server_overlay.hpp
    src/imgui/imgui_server_overlay.cpp
    src/imgui/imgui_icon_widgets.cpp
    src/imgui/imgui_window_caption.hpp
    src/imgui/imgui_window_caption.cpp
    src/imgui/imgui_keyboard.hpp
    src/imgui/imgui_keyboard.cpp
    src/imgui/imgui_layout.hpp
    src/imgui/imgui_layout.cpp
    src/imgui/imgui_ui_renderer.hpp
    src/imgui/imgui_ui_renderer.cpp
    src/imgui/imgui_plot_renderer.hpp
    src/imgui/imgui_plot_renderer.cpp
    src/imgui/imgui_plot3d_renderer.hpp
    src/imgui/imgui_plot3d_renderer.cpp
    src/imgui/imgui_text_editor_renderer.cpp
    src/imgui/imgui_graph_renderer.hpp
    src/imgui/imgui_graph_renderer.cpp
    src/imgui/imgui_treemap_renderer.hpp
    src/imgui/imgui_treemap_renderer.cpp
    src/imgui/themes/themes.hpp
    src/imgui/themes/theme_dark.cpp
    src/imgui/themes/theme_light.cpp
    src/imgui/themes/theme_classic.cpp
    src/imgui/themes/theme_wish.cpp
  )
  target_compile_definitions(wish_server PUBLIC WISH_IMGUI_ENABLED WISH_VERSION_STRING="${Wish_VERSION}")
  # PUBLIC so that consumers who include imgui_renderer.hpp have imgui in path.
  target_link_libraries(wish_server PUBLIC imgui_core)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_SDL3)
  target_sources(wish_server PRIVATE
    src/sdl/sdl3_renderer.hpp
    src/sdl/sdl3_renderer.cpp
  )
  target_compile_definitions(wish_server PUBLIC WISH_SDL3_ENABLED)
  target_link_libraries(wish_server PUBLIC SDL3::SDL3 SDL3_image::SDL3_image)
  # stb_image_write.h (screenshot PNG encoding, capture_frame_png()) is
  # isolated behind sdl3_renderer.cpp; public headers never include it.
  target_link_libraries(wish_server PRIVATE stb_image)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_WEB)
  target_sources(wish_server PRIVATE
    src/web/web_renderer.hpp
    src/web/web_renderer.cpp
    src/web/draw_protocol.hpp
    src/web/draw_protocol.cpp
    src/web/civetweb_server.hpp
    src/web/civetweb_server.cpp
  )
  target_compile_definitions(wish_server PUBLIC WISH_WEB_ENABLED)
  # PRIVATE: stb_image is isolated behind web_renderer.cpp; public headers
  # (web_renderer.hpp) never include <stb_image.h>.
  target_link_libraries(wish_server PRIVATE stb_image)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_AUTOMATION)
  # Renderer-agnostic automation infrastructure, shared by both backends that
  # implement it: automation_query.* (tree/hit-test snapshot + log-event JSON
  # builders, used by both web_renderer and sdl3_renderer) and
  # automation_backend/automation_service (the RMI service + interface that
  # let a wish::client drive automation natively over the C ABI -- see
  # src/automation/DESIGN.md's "Native (ABI-based) automation" section, used
  # only by sdl3_renderer today but not SDL3-specific itself). Each backend's
  # own integration glue stays in its own WISH_ENABLE_WEB/WISH_ENABLE_SDL3
  # block below/above.
  target_sources(wish_server PRIVATE
    src/automation/automation_backend.hpp
    src/automation/automation_query.hpp
    src/automation/automation_query.cpp
    src/automation/automation_service.hpp
    src/automation/automation_service.cpp
  )
  target_compile_definitions(wish_server PUBLIC WISH_AUTOMATION_ENABLED)
  # nlohmann/json is already vendored via bison; only automation_query.cpp
  # needs it directly (ui_descriptor.cpp's own use of it is wish_client's
  # problem, with its own PRIVATE include of the same path).
  target_include_directories(wish_server PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison/extern/json/single_include
  )
endif()

if(WISH_ENABLE_MEDIA)
  target_sources(wish_server PRIVATE
    src/media/miniaudio_config.hpp
    src/media/miniaudio_impl.cpp
    src/media/audio_decoder.hpp
    src/media/audio_decoder.cpp
    src/media/audio_output.hpp
    src/media/audio_output.cpp
    src/media/playback.hpp
    src/media/playback.cpp
    src/media/media_player.hpp
    src/media/media_player.cpp
    src/media/media_service.hpp
    src/media/media_service.cpp
  )
  target_compile_definitions(wish_server PUBLIC WISH_MEDIA_ENABLED)
  # PRIVATE: miniaudio/stb_vorbis headers stay inside src/media/*.cpp.
  target_link_libraries(wish_server PRIVATE miniaudio stb_image)
  if(UNIX AND NOT APPLE)
    # miniaudio dlopen()s the platform audio API at runtime.
    target_link_libraries(wish_server PRIVATE ${CMAKE_DL_LIBS} pthread m)
  endif()
endif()

set_target_properties(wish_server PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(wish_server
    PRIVATE
        src
        src/resources
        # repo root; needed for "modules/<name>/server/..." includes used by
        # registry.cpp and the generated module registry (see WishModules.cmake).
        ${CMAKE_CURRENT_SOURCE_DIR}
        # nlohmann/json is already vendored via bison (see the
        # WISH_ENABLE_AUTOMATION block above, the header's other PRIVATE
        # consumer); modules/bdg/desktop/tail/server/log_line_parser.cpp
        # needs it unconditionally (not gated by WISH_ENABLE_AUTOMATION) to
        # parse its patterns.json config resource.
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison/extern/json/single_include
    PUBLIC
        src
        # Exposes bison's C++ headers (src/bison/bison_object.hpp, etc.)
        # using the same include convention as bison's own examples and tests.
        # PUBLIC because wish's own public headers reference bison types.
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison
)

# bison is PUBLIC so consumers of wish_server also get bison's types and link deps.
target_link_libraries(wish_server PUBLIC bison)
# wish_client provides src/ui/ui_descriptor.cpp (text -> generic dynamic tree),
# which ui_importer.cpp builds on; PUBLIC so wish_server consumers also get
# client::register_template et al. without linking wish_client separately.
target_link_libraries(wish_server PUBLIC wish_client)
# miniz is needed by resource_store.cpp to unpack the embedded archive.
target_link_libraries(wish_server PRIVATE miniz)
# civetweb backs civetweb_server's embedded HTTP+WebSocket server;
# libcurl backs net::http_get (src/net/http_client.cpp). Both PRIVATE since
# <civetweb.h>/<curl/curl.h> are isolated to their respective .cpp files.
# Neither target exists under ANDROID (see the civetweb/curl block near the
# top of this file), nor under EMSCRIPTEN, matching the http_client.*
# target_sources() guard above.
if(NOT ANDROID AND NOT EMSCRIPTEN)
  target_link_libraries(wish_server PRIVATE civetweb-c-library libcurl)
endif()

# ── Optional modules — bc, nano, top, ... ────────────────────────────────────
#
# Each module is off by default; see cmake/WishModules.cmake for the
# wish_add_module() framework and modules/<name>/{server,client}/ for the
# per-module sources. Adding a new module only requires a new
# modules/<name>/ directory and one wish_add_module() line here.
include(cmake/WishModules.cmake)

wish_add_collection(bdg/desktop DEFAULT ON)
wish_add_collection(bdg/dev)

# nymph parses its format YAML with libyaml directly, not through
# ui_descriptor.cpp: it needs each node's line and column for its error
# messages, which the generic bison::dynamic tree cannot carry.
if(WISH_MODULE_BDG_DEV_NYMPH)
  target_include_directories(wish_server PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison/extern/yaml/include)
  target_link_libraries(wish_server PRIVATE yaml)
endif()

# wish_generate_module_registry()/wish_generate_embedded_resources() are
# safe to call now (wish_server already exists) and only touch
# CMAKE_BINARY_DIR/target_sources(wish_server ...), both of which are
# well-defined whether wish is the top-level project or add_subdirectory()'d
# from a consumer -- unlike wish_finalize_app_modules() below, which needs
# wish-cli/wish-client/wish-standalone/wish_client_dll (not created yet) and
# genuinely must wait for a consumer's own wish_add_module() calls, these two
# must always run or registry.cpp/resource_store.cpp fail to link.
wish_generate_module_registry()
wish_generate_embedded_resources()

# ── wish — convenience interface target (client + server) ─────────────────────
#
# Single-binary apps (calculator, demo) and tests that need both sides link
# against this target and get everything.  External projects that only need
# one side link directly against wish_client or wish_server instead.

add_library(wish INTERFACE)
target_link_libraries(wish INTERFACE wish_server wish_client)

if(WISH_BUILD_TESTS)
    enable_testing()
    # Enumerate tests at ctest time rather than emitting a per-target
    # "<name>[1]_tests.cmake" file into the build graph. CMake >= 3.29 puts
    # literal '[' ']' in that filename, which Ninja treats as a glob and
    # reports as a self-dependency cycle ("dependency cycle:
    # tests/test_web_renderer[1]_tests.cmake -> ..."), breaking `ninja all`.
    # PRE_TEST avoids the generated file entirely. Applies to every
    # gtest_discover_tests() call below (honoured since CMake 3.22).
    set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
    include(GoogleTest)
    add_subdirectory(tests)
endif()

# ── wish_client_dll — C ABI shared library wrapping wish_client ───────────────
#
# CMake target is named wish_client_dll to avoid colliding with the wish_client
# static lib; the output filename is still wish_client.dll / libwish_client.so.
#
# Consumers only need to link/load this one library to get the full
# bison + RMI + wish C ABI surface, but bison_c.cpp and rmi_c.cpp are *not*
# listed as separate sources here: src/wish_client_c.cpp #includes both
# directly (see that file) so it can reuse their internal handle-wrapping
# helpers (bison_handle/rmi_proxy_handle/rmi_future_handle are otherwise
# opaque outside those translation units) without a second bison-side API
# surface. Compiling them again here would duplicate every bison_*/rmi_*
# symbol.

if(WISH_BUILD_SHARED)
  add_library(wish_client_dll SHARED
      src/wish_client_c.cpp
      include/wish_client_c.h
      extern/bison/include/bison_c.h
      extern/bison/include/rmi_c.h)
  target_compile_definitions(wish_client_dll PRIVATE WISH_CLIENT_BUILDING_DLL BISON_BUILDING_DLL)
  # wish_client_c.cpp #includes bison_c.cpp/rmi_c.cpp directly (see comment
  # above), so this target must mirror the same native-Windows compile
  # definitions the `bison` target itself uses (extern/bison/CMakeLists.txt)
  # for rmi_c.cpp's #if defined(BISON_NATIVE_WINDOWS) guards to take effect.
  if(WIN32 AND NOT MSYS AND NOT CYGWIN)
    target_compile_definitions(wish_client_dll PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN BISON_NATIVE_WINDOWS)
  elseif(WIN32)
    target_compile_definitions(wish_client_dll PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
  target_link_libraries(wish_client_dll PUBLIC wish_client)
  target_include_directories(wish_client_dll
      PUBLIC
          ${CMAKE_CURRENT_SOURCE_DIR}/include
      PRIVATE
          ${CMAKE_CURRENT_SOURCE_DIR}
          ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison
          # nlohmann/json, for wish_list_apps()'s JSON encoding in wish_client_c.cpp.
          ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison/extern/json/single_include)
  set_target_properties(wish_client_dll PROPERTIES
      RUNTIME_OUTPUT_NAME wish_client      # wish_client.dll
      ARCHIVE_OUTPUT_NAME wish_client_dll  # wish_client_dll.lib — avoids collision with wish_client.lib
      OUTPUT_NAME         wish_client      # MSYS2/Linux fallback
      FOLDER              lib)
  if(SKBUILD)
    # Installed straight into the `wish` Python package directory, alongside
    # its .py sources (wheel.packages = ["wish"] in
    # bindings/python/pyproject.toml), so wish/_native.py's _find_library()
    # finds it next to itself with no WISH_LIB / build-dir lookup needed
    # after `pip install`. wish_client_dll is fully self-contained (embeds
    # bison + RMI + wish-client), so no separate libbison_abi.so needs to
    # ship alongside it.
    install(TARGETS wish_client_dll
        RUNTIME DESTINATION wish COMPONENT wish   # wish_client.dll (Windows)
        LIBRARY DESTINATION wish COMPONENT wish)  # libwish_client.so / .dylib
  else()
    install(TARGETS wish_client_dll
        RUNTIME DESTINATION bin COMPONENT wish   # wish_client.dll / libwish_client.so (MSYS2)
        LIBRARY DESTINATION bin COMPONENT wish   # libwish_client.so (Linux)
        ARCHIVE DESTINATION lib COMPONENT wish)  # wish_client_dll.lib (MSVC import lib)
    install(FILES
        include/wish_client_c.h
        extern/bison/include/bison_c.h
        extern/bison/include/rmi_c.h
        DESTINATION include
        COMPONENT wish)
  endif()
endif()

# ── wish_server_dll — C ABI shared library wrapping wish::server ─────────────
#
# A *separate* shared object from wish_client_dll, deliberately: it exposes
# a different capability (hosting a session + rendering the UI clients
# build, via the real SDL3/web renderers) and pulls in the full wish_server
# static lib (imgui/SDL3/civetweb-web and all), so it stays opt-in
# (WISH_BUILD_SERVER_SHARED, default OFF) rather than folded into the
# always-on, deliberately light wish_client_dll. src/wish_server_c.cpp
# #includes bison_c.cpp/rmi_c.cpp directly, the same way wish_client_c.cpp
# does (see the comment above wish_client_dll) -- do not also compile them
# as separate sources of this target.
if(WISH_BUILD_SERVER_SHARED)
  add_library(wish_server_dll SHARED
      src/wish_server_c.cpp
      include/wish_server_c.h
      extern/bison/include/bison_c.h
      extern/bison/include/rmi_c.h)
  target_compile_definitions(wish_server_dll PRIVATE WISH_SERVER_BUILDING_DLL BISON_BUILDING_DLL)
  if(WIN32 AND NOT MSYS AND NOT CYGWIN)
    target_compile_definitions(wish_server_dll PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN BISON_NATIVE_WINDOWS)
  elseif(WIN32)
    target_compile_definitions(wish_server_dll PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
  target_link_libraries(wish_server_dll PUBLIC wish_server)
  target_include_directories(wish_server_dll
      PUBLIC
          ${CMAKE_CURRENT_SOURCE_DIR}/include
      PRIVATE
          ${CMAKE_CURRENT_SOURCE_DIR}
          ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison
          ${CMAKE_CURRENT_SOURCE_DIR}/extern/bison/extern/json/single_include)
  set_target_properties(wish_server_dll PROPERTIES
      RUNTIME_OUTPUT_NAME wish_server      # wish_server.dll
      ARCHIVE_OUTPUT_NAME wish_server_dll  # wish_server_dll.lib -- avoids collision with wish_server.lib
      OUTPUT_NAME         wish_server      # MSYS2/Linux fallback
      FOLDER              lib)
  if(SKBUILD)
    install(TARGETS wish_server_dll
        RUNTIME DESTINATION wish COMPONENT wish
        LIBRARY DESTINATION wish COMPONENT wish)
  else()
    install(TARGETS wish_server_dll
        RUNTIME DESTINATION bin COMPONENT wish
        LIBRARY DESTINATION bin COMPONENT wish
        ARCHIVE DESTINATION lib COMPONENT wish)
    install(FILES include/wish_server_c.h DESTINATION include COMPONENT wish)
  endif()
endif()

# ─── Android binding (JNI) ─────────────────────────────────────────────────
# Only configured when cross-compiling with the NDK's CMake toolchain file
# (which sets ANDROID); the JNI glue is a thin wrapper over wish_client_dll
# (built above), needing <jni.h>, which the NDK sysroot provides for free
# and has no reason to exist in a host Linux/Windows build. See
# docs/bindings.md for the binding itself and docs/building.md for the NDK
# toolchain invocation.
if(ANDROID)
  if(NOT WISH_BUILD_SHARED)
    message(FATAL_ERROR "Android builds require WISH_BUILD_SHARED=ON (the JNI glue wraps wish_client_dll)")
  endif()
  add_subdirectory(bindings/android/jni)
endif()

# app/, examples/, and bindings/cpp build extra executables (the wish-cli
# app, demo binaries, C++ binding examples/tests) that a `wish-abi` wheel
# build (build.targets=["wish_client_dll", "wish_server_dll"]) never needs
# -- skip them under SKBUILD to keep `pip install` scoped to the two ABI
# DLLs it actually ships. They are skipped under EMSCRIPTEN too: wish-cli
# and the examples are built on bison's socket/terminal app layer, which a
# browser build doesn't have (bison's BISON_ENABLE_NET_TRANSPORTS is OFF
# there).
if(NOT SKBUILD AND NOT EMSCRIPTEN)
  add_subdirectory(app)

  # Only auto-run here when wish is the top-level project. A project that
  # consumes wish via add_subdirectory()/FetchContent may still want to
  # register its own out-of-tree modules (see cmake/WishModules.cmake's
  # "Out-of-tree modules" section) before this is finalized -- it must call
  # wish_finalize_app_modules() itself, once, after add_subdirectory(wish)
  # and every wish_add_module() call (its own and wish's built-in ones).
  if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    wish_finalize_app_modules()
  endif()

  add_subdirectory(examples)

  # bindings/cpp — header-only C++ client binding + its examples/tests. Needs
  # wish_client_dll (built above) and, for its test executable, the gtest
  # targets tests/CMakeLists.txt adds -- both must already exist.
  if(WISH_BUILD_SHARED)
    add_subdirectory(bindings/cpp)
  endif()
endif()

# Packaging (install() destinations for non-target content + CPack ZIP
# config) only makes sense when wish is the top-level project -- a consumer
# using add_subdirectory()/FetchContent has its own packaging concerns.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  include(cmake/Packaging.cmake)
endif()
