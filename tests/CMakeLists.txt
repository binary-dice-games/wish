# GoogleTest lives inside bison's extern; add it directly since bison's own
# test suite is disabled in the wish build context.
add_subdirectory(
    "${CMAKE_SOURCE_DIR}/extern/bison/extern/googletest"
    "${CMAKE_BINARY_DIR}/googletest"
)

set_target_properties(gtest      PROPERTIES FOLDER extern)
set_target_properties(gtest_main PROPERTIES FOLDER extern)
set_target_properties(gmock      PROPERTIES FOLDER extern)
set_target_properties(gmock_main PROPERTIES FOLDER extern)

# GoogleTest main for every wish test binary (in place of gtest_main): gives
# each test process its own scratch WISH_HOME, so no test writes into the
# real ~/.wish. Also linked by bindings/cpp's tests.
add_library(wish_test_main STATIC wish_test_main.cpp)
target_link_libraries(wish_test_main PUBLIC gtest)
set_target_properties(wish_test_main PROPERTIES FOLDER tests)

# Helper macro: creates a test executable linked against wish and GoogleTest.
macro(wish_add_test TESTNAME)
    add_executable(${TESTNAME} ${ARGN})
    target_link_libraries(${TESTNAME} PRIVATE wish gtest gmock wish_test_main)
    gtest_discover_tests(${TESTNAME})
    set_target_properties(${TESTNAME} PROPERTIES FOLDER tests)
endmacro()

wish_add_test(test_stub              test_stub.cpp)
wish_add_test(test_resource_store    test_resource_store.cpp)
# Needs miniz.h directly to independently recompute CRC-32 for its own
# assertions (see ResourceStore.ExtractToPopulatesCrc32MapMatchingFileContent) --
# wish_server links miniz PRIVATE, which puts it on this target's link line
# already, but not its include path.
target_link_libraries(test_resource_store PRIVATE miniz)
wish_add_test(test_form_base         test_form_base.cpp)
wish_add_test(test_file_dialog  test_file_dialog.cpp)
wish_add_test(test_message_box  test_message_box.cpp)
wish_add_test(test_i18n         test_i18n.cpp)
# The translation-coverage tests read the .lang files and sources in place.
target_compile_definitions(test_i18n PRIVATE WISH_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
wish_add_test(test_progress_box test_progress_box.cpp)
# modules/bdg/common/command_worker.hpp (header-only, shared by module clients)
# driving a real ProgressBox through a minimal wish_app_host.
wish_add_test(test_command_worker test_command_worker.cpp)
target_include_directories(test_command_worker PRIVATE ${CMAKE_SOURCE_DIR})
wish_add_test(test_properties_dialog test_properties_dialog.cpp)
wish_add_test(test_registry       test_registry.cpp)
wish_add_test(test_object_inspector test_object_inspector.cpp)
wish_add_test(test_ui_importer    test_ui_importer.cpp)
wish_add_test(test_examples_ui    test_examples_ui.cpp)
target_compile_definitions(test_examples_ui PRIVATE
    WISH_EXAMPLES_UI_DIR="${CMAKE_SOURCE_DIR}/examples/ui")
wish_add_test(test_ui_element     test_ui_element.cpp)
wish_add_test(test_treemap_layout test_treemap_layout.cpp)
wish_add_test(test_ui_schema_help test_ui_schema_help.cpp)
wish_add_test(test_children_order test_children_order.cpp)
wish_add_test(test_context        test_context.cpp)
wish_add_test(test_renderer       test_renderer.cpp)
wish_add_test(test_file_service   test_file_service.cpp)
# Needs miniz_zip.h directly to build zip fixtures for unpack() tests --
# wish_server links miniz PRIVATE, which puts it on this target's link line
# already, but not its include path (same pattern as test_resource_store above).
target_link_libraries(test_file_service PRIVATE miniz)
# Needs civetweb.h directly to run a throwaway HTTP server (mg_start) as a
# fixture for resolve_or_fetch()'s URL-download tests -- wish_server links
# civetweb-c-library PRIVATE, which puts it on this target's link line
# already, but not its include path (same pattern as miniz above).
target_link_libraries(test_file_service PRIVATE civetweb-c-library)
wish_add_test(test_logger         test_logger.cpp)
wish_add_test(test_persistent_store test_persistent_store.cpp)
wish_add_test(test_wish_home       test_wish_home.cpp)
wish_add_test(test_settings_schema test_settings_schema.cpp)
wish_add_test(test_user_store     test_user_store.cpp)
wish_add_test(test_server         test_server.cpp)
wish_add_test(test_frame_pacer test_frame_pacer.cpp)
wish_add_test(test_external_render_loop test_external_render_loop.cpp)
wish_add_test(test_standalone     test_standalone.cpp)
wish_add_test(test_client         test_client.cpp)
# Needs miniz_zip.h directly to build a zip fixture for the upload_package
# test (same pattern as test_file_service/test_resource_store above).
target_link_libraries(test_client PRIVATE miniz)
wish_add_test(test_handlers       test_handlers.cpp)
wish_add_test(test_integration    test_integration.cpp)
wish_add_test(test_auth           test_auth.cpp)

# Exercises wish_desktop's desktop shell (DesktopShell chrome, launching,
# pins, theme, running apps) against a real wish::server upstream, and
# process_launcher. wish_desktop_app.cpp isn't
# part of the `wish` library (it's an app/ source, compiled directly into
# wish-cli/wish-desktop), so it's added as an extra source here, along with
# gflags for the DEFINE_string calls it makes at file scope.
add_executable(test_wish_desktop
    test_wish_desktop.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/desktop/wish_desktop_app.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/desktop/multi_server_transport.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/desktop/process_launcher.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/desktop/desktop_config.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/env_flags.cpp)
target_include_directories(test_wish_desktop PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/extern/bison/extern/json/single_include)
target_link_libraries(test_wish_desktop PRIVATE wish gflags gtest gmock wish_test_main uv_a)
# The launcher tests run `cmake -E echo/environment/sleep` as a portable child.
target_compile_definitions(test_wish_desktop PRIVATE CMAKE_COMMAND_PATH="${CMAKE_COMMAND}")
gtest_discover_tests(test_wish_desktop)
set_target_properties(test_wish_desktop PROPERTIES FOLDER tests)

# The `wish desktop` configuration file parser (app/ source, like
# test_wish_desktop above).
add_executable(test_desktop_config
    test_desktop_config.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/desktop/desktop_config.cpp)
target_include_directories(test_desktop_config PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/extern/bison/extern/json/single_include)
target_link_libraries(test_desktop_config PRIVATE wish_client gtest gmock wish_test_main)
gtest_discover_tests(test_desktop_config)
set_target_properties(test_desktop_config PROPERTIES FOLDER tests)

# desktop_endpoint() (src/client/desktop_endpoint.hpp), part of wish_client.
add_executable(test_desktop_endpoint test_desktop_endpoint.cpp)
target_link_libraries(test_desktop_endpoint PRIVATE wish_client gtest gmock wish_test_main)
gtest_discover_tests(test_desktop_endpoint)
set_target_properties(test_desktop_endpoint PROPERTIES FOLDER tests)

# `wish client --transport=desktop`'s argv rewrite
# (app/wish_cli/client/desktop_transport_args.hpp, header-only).
add_executable(test_desktop_transport_args test_desktop_transport_args.cpp)
target_include_directories(test_desktop_transport_args PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(test_desktop_transport_args PRIVATE gflags gtest gmock wish_test_main)
gtest_discover_tests(test_desktop_transport_args)
set_target_properties(test_desktop_transport_args PROPERTIES FOLDER tests)

# Links ONLY wish_client (not the combined `wish` target) to prove the
# lightweight client / heavy server CMake split actually works for a real
# thin client -- see tests/test_client_only_link.cpp.
add_executable(test_client_only_link test_client_only_link.cpp)
target_link_libraries(test_client_only_link PRIVATE wish_client gtest gmock wish_test_main)
gtest_discover_tests(test_client_only_link)
set_target_properties(test_client_only_link PROPERTIES FOLDER tests)

# Exercises apply_env_flag_defaults() (app/wish_cli/env_flags.hpp/.cpp), an
# app/ source not part of the `wish` library, so it's added as an extra
# source here (mirrors test_wish_desktop above).
add_executable(test_env_flags
    test_env_flags.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/env_flags.cpp)
target_include_directories(test_env_flags PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(test_env_flags PRIVATE gflags gtest gmock wish_test_main)
gtest_discover_tests(test_env_flags)
set_target_properties(test_env_flags PROPERTIES FOLDER tests)

# Exercises the CLI's saved flag defaults (app/wish_cli/config_flags.hpp),
# another app/ source; links `wish` for the persistent store.
add_executable(test_config_flags
    test_config_flags.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/config_flags.cpp
    ${CMAKE_SOURCE_DIR}/app/wish_cli/env_flags.cpp)
target_include_directories(test_config_flags PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(test_config_flags PRIVATE wish gflags gtest gmock wish_test_main)
gtest_discover_tests(test_config_flags)
set_target_properties(test_config_flags PROPERTIES FOLDER tests)

if(WISH_ENABLE_IMGUI)
  wish_add_test(test_imgui_renderer test_imgui_renderer.cpp)
  wish_add_test(test_keyboard       test_keyboard.cpp)
  wish_add_test(test_desktop_shell test_desktop_shell.cpp)
  wish_add_test(test_server_overlay test_server_overlay.cpp)
  wish_add_test(test_imgui_layout   test_imgui_layout.cpp)
  wish_add_test(test_imgui_clip     test_imgui_clip.cpp)
  wish_add_test(test_drag_drop      test_drag_drop.cpp)
  wish_add_test(test_style_service  test_style_service.cpp)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_SDL3)
  wish_add_test(test_sdl3_renderer test_sdl3_renderer.cpp)
endif()

if(WISH_ENABLE_MEDIA)
  wish_add_test(test_media test_media.cpp)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_SDL3 AND WISH_ENABLE_AUTOMATION)
  wish_add_test(test_sdl3_automation test_sdl3_automation.cpp)
  # Parses query_tree()'s TREE_SNAPSHOT-shaped JSON reply, same as
  # test_automation_query.cpp.
  target_include_directories(test_sdl3_automation PRIVATE
    ${CMAKE_SOURCE_DIR}/extern/bison/extern/json/single_include)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_WEB)
  wish_add_test(test_web_renderer test_web_renderer.cpp)
  # Needs miniz.h directly to independently recompute CRC-32 for its own
  # assertions (see GetOrLoadTexture_ComputesCrc32OnTheFlyWhenNoPrecomputedMap).
  target_link_libraries(test_web_renderer PRIVATE miniz)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_WEB AND WISH_ENABLE_AUTOMATION)
  wish_add_test(test_automation_query test_automation_query.cpp)
  # automation_query.hpp/.cpp are the only wish_server sources that need
  # nlohmann/json.hpp directly; this test parses TREE_SNAPSHOT payloads with
  # it too (see src/automation/automation_query.cpp for the same path).
  target_include_directories(test_automation_query PRIVATE
    ${CMAKE_SOURCE_DIR}/extern/bison/extern/json/single_include)
endif()

if(WISH_ENABLE_IMGUI AND WISH_ENABLE_AUTOMATION)
  # Renderer-agnostic: exercises automation_service's RMI plumbing against a
  # fake automation_backend, so it needs no SDL3/web renderer at all -- see
  # test_automation_service.cpp's own header comment.
  wish_add_test(test_automation_service test_automation_service.cpp)
  target_include_directories(test_automation_service PRIVATE
    ${CMAKE_SOURCE_DIR}/extern/bison/extern/json/single_include)
endif()


# Like wish_add_test, but only registers the test when OPTION_NAME is set
# (e.g. a WISH_MODULE_<NAME> option) -- for tests that exercise an optional
# module and would otherwise fail to link when it's disabled.
macro(wish_add_optional_test OPTION_NAME TESTNAME)
    if(${OPTION_NAME})
        wish_add_test(${TESTNAME} ${ARGN})
    endif()
endmacro()

wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_BC                 test_bc                test_bc.cpp)
if(TARGET test_bc)
  # test_bc unit-tests bc's calc_engine directly (modules/bdg/desktop/bc/server/).
  target_include_directories(test_bc PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_TAIL               test_tail              test_tail.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_NANO               test_nano              test_nano.cpp)
# nano's client runner, compiled straight into the test (client module code
# is otherwise only linked into the app targets).
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_NANO               test_nano_client       test_nano_client.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/desktop/nano/client/nano.cpp)
if(TARGET test_nano_client)
  target_include_directories(test_nano_client PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_definitions(test_nano_client PRIVATE
      WISH_MODULE_BDG_DESKTOP_NANO_ORGANIZATION="bdg"
      WISH_MODULE_BDG_DESKTOP_NANO_COLLECTION="desktop")
endif()
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_TOP                test_top               test_top.cpp)
# top's client-side sampler (process_info_<platform>.cpp), compiled straight
# into the test like nano's client above; uv_a is linked directly for the
# test's own listening socket (wish links it PRIVATE).
if(WIN32)
  set(top_process_info_source process_info_win.cpp)
else()
  set(top_process_info_source process_info_linux.cpp)
endif()
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_TOP                test_top_client        test_top_client.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/desktop/top/client/${top_process_info_source})
if(TARGET test_top_client)
  target_include_directories(test_top_client PRIVATE ${CMAKE_SOURCE_DIR})
  target_link_libraries(test_top_client PRIVATE uv_a)
endif()
# The helpers shared by the bdg/dev modules' clients (modules/bdg/common):
# run_process() against stub programs (printf/cat/sh -- never a real dev
# tool), the text helpers, and tool_source against a stub form over an
# in-memory RMI connection. Built whenever any module that uses them is.
# Needs uv_a directly since process.cpp calls uv_spawn(); wish links it
# PRIVATE, so it doesn't propagate to this target automatically -- same
# rationale as wish_finalize_app_modules()'s own uv_a linking
# (cmake/WishModules.cmake).
if(WISH_MODULE_BDG_DEV_CURL OR WISH_MODULE_BDG_DEV_DOCKER OR WISH_MODULE_BDG_DEV_GIT OR
   WISH_MODULE_BDG_DEV_HELM OR WISH_MODULE_BDG_DEV_KUBECTL OR WISH_MODULE_BDG_DEV_PIP OR
   WISH_MODULE_BDG_DEV_PKG OR WISH_MODULE_BDG_DEV_SQ)
  wish_add_test(test_dev_common test_dev_common.cpp
      ${CMAKE_SOURCE_DIR}/modules/bdg/common/process.cpp)
  target_include_directories(test_dev_common PRIVATE ${CMAKE_SOURCE_DIR})
  if(TARGET uv_a)
    target_link_libraries(test_dev_common PRIVATE uv_a)
  endif()
endif()
# The server-side code shared by the bdg modules' forms
# (modules/bdg/common/server: tool_form and the shared panels), through a
# small test form. Built whenever a bdg module with a server/ is enabled --
# that is what compiles modules/bdg/common/server into wish_server.
get_property(wish_common_server_dirs GLOBAL PROPERTY WISH_MODULE_COMMON_SERVER_DIRS)
if("${CMAKE_SOURCE_DIR}/modules/bdg" IN_LIST wish_common_server_dirs)
  wish_add_test(test_bdg_server_common test_bdg_server_common.cpp)
  target_include_directories(test_bdg_server_common PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DEV_EDITOR                test_editor            test_editor.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DEV_DOCKER               test_docker            test_docker.cpp)
# nymph's pure text handling (source splitter, CSV) and PNG metadata.
wish_add_optional_test(WISH_MODULE_BDG_DEV_NYMPH                test_nymph_document    test_nymph_document.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DEV_NYMPH                test_nymph_png_meta    test_nymph_png_meta.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DEV_NYMPH                test_nymph_bind        test_nymph_bind.cpp)
if(TARGET test_nymph_document)
  target_include_directories(test_nymph_document PRIVATE ${CMAKE_SOURCE_DIR})
  target_include_directories(test_nymph_png_meta PRIVATE ${CMAKE_SOURCE_DIR})
  target_include_directories(test_nymph_bind PRIVATE ${CMAKE_SOURCE_DIR})
  # stb_image.h decodes the PNG back, to check ordinary readers still can.
  target_link_libraries(test_nymph_png_meta PRIVATE stb_image)
endif()
# nymph's offscreen rasterizer (a wish plot tree to RGBA pixels, no window).
# Needs the SDL3 software renderer, so it only exists in an SDL3 build.
if(WISH_ENABLE_IMGUI AND WISH_ENABLE_SDL3)
  wish_add_optional_test(WISH_MODULE_BDG_DEV_NYMPH              test_nymph_render      test_nymph_render.cpp)
  # The Nymph form end to end over an in-memory connection (renders PNGs).
  wish_add_optional_test(WISH_MODULE_BDG_DEV_NYMPH              test_nymph             test_nymph.cpp)
  if(TARGET test_nymph_render)
    target_include_directories(test_nymph_render PRIVATE ${CMAKE_SOURCE_DIR})
    target_include_directories(test_nymph PRIVATE ${CMAKE_SOURCE_DIR})
    # Runs the real `wish` binary (`standalone --renderer none --run=nymph`).
    # app/ is added after tests/, so wish-cli is named by generator
    # expression; SKBUILD builds have no app/ at all.
    if(NOT SKBUILD)
      wish_add_test(test_nymph_cli test_nymph_cli.cpp)
      target_include_directories(test_nymph_cli PRIVATE ${CMAKE_SOURCE_DIR})
      target_compile_definitions(test_nymph_cli PRIVATE WISH_CLI_PATH="$<TARGET_FILE:wish-cli>")
      add_dependencies(test_nymph_cli wish-cli)
    endif()
  endif()
endif()
wish_add_optional_test(WISH_MODULE_BDG_DEV_SQ                   test_sq                test_sq.cpp)
if(TARGET test_sq)
  target_include_directories(test_sq PRIVATE ${CMAKE_SOURCE_DIR})
endif()
# Pure string handling (JSONL result parser, connection-location masking,
# read-only SQL guard) -- no framework/bison/RMI/libuv dependency.
wish_add_optional_test(WISH_MODULE_BDG_DEV_SQ                   test_sq_parsers        test_sq_parsers.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/sq/client/sq_result_parser.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/sq/client/sq_query_guard.cpp)
if(TARGET test_sq_parsers)
  target_include_directories(test_sq_parsers PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DEV_KUBECTL              test_kubectl           test_kubectl.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DEV_HELM                 test_helm              test_helm.cpp)
# The pure-string table parser and argument checks, so it needs no helm
# install. Client-side, no bison/RMI/libuv dependency.
wish_add_optional_test(WISH_MODULE_BDG_DEV_HELM                 test_helm_parsers      test_helm_parsers.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/helm/client/helm_table_parser.cpp)
if(TARGET test_helm_parsers)
  target_include_directories(test_helm_parsers PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DEV_PIP                  test_pip               test_pip.cpp)
# The pure-string output parsers and argument checks, so it needs no Python
# install. Client-side, no bison/RMI/libuv dependency.
wish_add_optional_test(WISH_MODULE_BDG_DEV_PIP                  test_pip_parsers       test_pip_parsers.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/pip/client/pip_parsers.cpp)
if(TARGET test_pip_parsers)
  target_include_directories(test_pip_parsers PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DEV_PKG                  test_pkg               test_pkg.cpp)
# The per-manager commands and output parsers (apt / dnf / pacman / brew),
# checked against captured sample output since only one manager is installed
# on any machine. Client-side, no bison/RMI/libuv dependency.
wish_add_optional_test(WISH_MODULE_BDG_DEV_PKG                  test_pkg_backend       test_pkg_backend.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/pkg/client/pkg_backend.cpp)
if(TARGET test_pkg_backend)
  target_include_directories(test_pkg_backend PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DEV_CURL                 test_curl              test_curl.cpp)
# curl_source's user-store persistence, against a stub form over a real
# wish::server/wish::client pair. Module client sources are only compiled
# into the app executables, so this test compiles curl_source and the
# shared client helpers it needs directly (same approach as test_dev_common,
# including linking uv_a for process.cpp).
wish_add_optional_test(WISH_MODULE_BDG_DEV_CURL                 test_curl_store        test_curl_store.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/curl/client/curl_source.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/curl/client/curl_response_parser.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/common/process.cpp)
if(TARGET test_curl_store)
  target_include_directories(test_curl_store PRIVATE ${CMAKE_SOURCE_DIR})
  if(TARGET uv_a)
    target_link_libraries(test_curl_store PRIVATE uv_a)
  endif()
endif()
# Pure string parsing (parse_curl_output(), curl_response_parser.cpp) --
# zero framework/bison/RMI/libuv dependency, so this compiles and links
# faster than every other curl test. See its own file comment: this split
# exists specifically so a regression like the one it catches (a JSON body
# ending in its own trailing newline being silently dropped) has a unit
# test at all, rather than only surfacing via a full automation-driven
# end-to-end run.
wish_add_optional_test(WISH_MODULE_BDG_DEV_CURL                 test_curl_response_parser test_curl_response_parser.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/curl/client/curl_response_parser.cpp)
if(TARGET test_curl_response_parser)
  target_include_directories(test_curl_response_parser PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_MC                 test_mc                test_mc.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_MPV                test_mpv               test_mpv.cpp)
if(TARGET test_mpv)
  target_include_directories(test_mpv PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_CONF               test_conf              test_conf.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_ZIP                test_zip               test_zip.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_DU                 test_du                test_du.cpp)
# The scanner has no bison/RMI dependency (see du_scan.hpp); compiled
# straight into the test rather than reached through wish_server.
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_DU                 test_du_scan           test_du_scan.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/desktop/du/client/du_scan.cpp)
if(TARGET test_du_scan)
  target_include_directories(test_du_scan PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_FIND               test_find              test_find.cpp)
# The index and query engine has no bison/RMI dependency (see find_db.hpp);
# compiled straight into the test rather than reached through wish_server.
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_FIND               test_find_db           test_find_db.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/desktop/find/client/find_db.cpp)
if(TARGET test_find_db)
  target_include_directories(test_find_db PRIVATE ${CMAKE_SOURCE_DIR})
endif()
wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_PIX                test_pix               test_pix.cpp)
wish_add_optional_test(WISH_MODULE_BDG_DEV_GIT                test_git               test_git.cpp)
# Pure algorithm, no bison/RMI dependency -- still gated on the module
# option since it lives under modules/bdg/dev/git/ and would otherwise
# fail to link when that directory isn't part of the build.
wish_add_optional_test(WISH_MODULE_BDG_DEV_GIT                test_git_graph_layout  test_git_graph_layout.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/git/server/git_graph_layout.cpp)
if(TARGET test_git_graph_layout)
  target_include_directories(test_git_graph_layout PRIVATE ${CMAKE_SOURCE_DIR})
endif()

# Exercises resolve_repo_root() (git_process.cpp) against a real, throwaway
# `git init`'d repo -- client-side, no bison/RMI dependency, same pattern as
# test_git_graph_layout above. Needs uv_a (libuv) directly since
# common/process.cpp (which run_git() runs on) calls uv_spawn(); wish links it
# PRIVATE, so it doesn't propagate to this target automatically -- same rationale as wish_finalize_app_modules()'s own
# uv_a linking for module client targets (cmake/WishModules.cmake).
wish_add_optional_test(WISH_MODULE_BDG_DEV_GIT                test_git_process       test_git_process.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/dev/git/client/git_process.cpp
    ${CMAKE_SOURCE_DIR}/modules/bdg/common/process.cpp)
if(TARGET test_git_process)
  target_include_directories(test_git_process PRIVATE ${CMAKE_SOURCE_DIR})
  if(TARGET uv_a)
    target_link_libraries(test_git_process PRIVATE uv_a)
  endif()
endif()

# Exercises process_control_linux.cpp directly (kill/pause/resume/priority/
# affinity/details against a real forked child) -- pure POSIX, no bison/RMI
# dependency, same pattern as test_git_graph_layout above. Linux/MSYS2 only
# (matches that file's own scope -- see its header comment); guarded here
# with UNIX (not WIN32/MSYS2 detection) since a native-Windows build has no
# way to compile it, unlike the module's own client sources which pick
# process_control_win.cpp instead via wish_filter_platform_sources().
if(UNIX)
  wish_add_optional_test(WISH_MODULE_BDG_DESKTOP_TOP  test_process_control_linux  test_process_control_linux.cpp
      ${CMAKE_SOURCE_DIR}/modules/bdg/desktop/top/client/process_control_linux.cpp)
  if(TARGET test_process_control_linux)
    target_include_directories(test_process_control_linux PRIVATE ${CMAKE_SOURCE_DIR})
  endif()
endif()

