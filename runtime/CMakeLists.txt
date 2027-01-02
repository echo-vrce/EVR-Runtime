cmake_minimum_required(VERSION 3.24)
project(evr_runtime CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zstd URL https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz
  SOURCE_SUBDIR build/cmake DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_Declare(googletest URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP ON)
set(gtest_force_shared_crt OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nlohmann_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP ON)
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zlib URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_MakeAvailable(zstd googletest nlohmann_json zlib)

# Windows 7 APIs (GetTickCount64, ...); TDM-GCC defaults to an older target.
add_compile_definitions(_WIN32_WINNT=0x0601)

if(MSVC)
  # The friends code marks printf-style functions with GNU attributes; MSVC ignores them.
  add_compile_definitions("__attribute__(x)=" _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  add_compile_options(/utf-8 /W3 /permissive-)
endif()

# Pure logic shared by PC and Quest: canvas, level and package builders.
add_library(evr_friends_logic INTERFACE)
target_include_directories(evr_friends_logic INTERFACE include src ${zstd_SOURCE_DIR}/lib)
target_link_libraries(evr_friends_logic INTERFACE libzstd_static)

enable_testing()
add_executable(evr_tests
  tests/test_symbol.cpp
  tests/friends/test_ui_canvas.cpp
  tests/friends/test_friends_canvas.cpp
  tests/friends/test_friends_level.cpp
  tests/friends/test_friends_quest_tables.cpp
  tests/friends/test_friends_package.cpp
  tests/cdn/test_cdn_index.cpp
  tests/cdn/test_cdn_catalog.cpp
  tests/cdn/test_cdn_manifest.cpp
  tests/cdn/test_cdn_fetch.cpp
  tests/cdn/test_cdn_progress.cpp
  tests/cdn/test_cdn_room.cpp
  tests/cdn/test_cdn_content.cpp
  tests/cdn/test_quest_manifest.cpp
  tests/updates/test_news_texture.cpp
  tests/updates/test_offer_art.cpp
  tests/cosmetics/test_cosmetics_items.cpp
  tests/updates/test_updates.cpp
  tests/updates/test_channel_after_login.cpp
  tests/earlyquit/test_lockout_rules.cpp
  tests/login/test_meta_replies.cpp
  tests/menu/test_wording.cpp
  tests/menu/test_build_line.cpp
  tests/menu/test_region_labels.cpp
  tests/menu/test_guild_row.cpp
  tests/menu/test_queue_again.cpp
  tests/menu/test_config_list.cpp
  tests/menu/test_config_switch.cpp src/menu/config_switch.cpp
  tests/menu/test_evr_settings.cpp
  tests/menu/test_multiplayer.cpp
  tests/menu/test_match_type.cpp
  tests/social/test_roster_cell.cpp
  tests/social/test_recents.cpp
  tests/social/test_friend_accounts.cpp
  tests/friends/test_friends_layout.cpp
  tests/party/test_party_request.cpp
  tests/party/test_tablet_friend.cpp
  tests/party/test_party_download.cpp
  tests/party/test_party_rules.cpp
  tests/party/test_login_line.cpp
  tests/party/test_full_lobby.cpp
  tests/party/test_party_invite.cpp
  tests/party/test_friend_requests.cpp
  tests/party/test_party_share.cpp
  tests/party/test_party_members.cpp
  tests/content/test_content_sets.cpp
  tests/combat/test_manifest_merge.cpp
  tests/combat/test_data_open.cpp
  tests/login/test_sign_in.cpp
  tests/login/test_held_loss.cpp
  tests/login/test_login_watch.cpp
  tests/voice/test_voice.cpp src/voice/receiver.cpp tests/tablet/test_clip.cpp src/tablet/clip.cpp
  tests/tablet/test_volume.cpp src/tablet/volume_panel.cpp src/tablet/volume_page.cpp
  tests/tablet/test_moderator.cpp tests/tablet/test_moderator_site.cpp src/tablet/moderator.cpp src/tablet/moderator_page.cpp src/tablet/moderator_site.cpp src/tablet/moderator_panel.cpp
  tests/effects/test_stray_effects.cpp
  tests/maps/test_combat_terminal.cpp
  tests/maps/test_lobby_ask.cpp
  tests/maps/test_gpu_guard.cpp
  tests/core/test_gpu_report.cpp
  tests/core/test_shader_uniform.cpp
  tests/core/test_root_args.cpp
  tests/core/test_shader_records.cpp
  tests/core/test_gpu_memory.cpp
  tests/core/test_page_check.cpp
  tests/core/test_listener_threads.cpp src/cdn/cdn_terminal_pc.cpp src/updates/updates_pc.cpp
  tests/core/test_plugin_guard.cpp
  tests/core/test_launch_args.cpp
  tests/core/test_log_writer.cpp
  tests/core/test_seh.cpp src/core/seh_pc.cpp)
target_link_libraries(evr_tests PRIVATE evr_friends_logic GTest::gtest_main nlohmann_json::nlohmann_json zlibstatic)
target_include_directories(evr_tests PRIVATE ${zlib_SOURCE_DIR} ${zlib_BINARY_DIR})
# SEND LOGS: a program of its own, it stands in for the whole menu and the log server.
add_executable(evr_logs_tests tests/logs/test_logs.cpp src/logs/logs.cpp)
target_link_libraries(evr_logs_tests PRIVATE evr_friends_logic GTest::gtest_main nlohmann_json::nlohmann_json)
if(MINGW)
  target_link_options(evr_logs_tests PRIVATE -static)
endif()
add_test(NAME evr_logs_tests COMMAND evr_logs_tests)
# A stand-in for the loader, in a folder of its own: it has the name of a Windows DLL.
add_library(evr_fake_loader SHARED tests/updates/fake_loader.cpp)
set_target_properties(evr_fake_loader PROPERTIES PREFIX "" OUTPUT_NAME hid
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/fake_loader/$<0:>)
add_dependencies(evr_tests evr_fake_loader)
target_compile_definitions(evr_tests PRIVATE FAKE_LOADER_DIR="${CMAKE_BINARY_DIR}/fake_loader")
add_test(NAME evr_tests COMMAND evr_tests)
# The combat Detours shim runs on MinHook (built below); its test joins evr_tests once MinHook exists.

# Dev tool: writes a one-texture package set (the UPDATE card, solid magenta) to test which mounted set wins.
add_executable(evr_make_test_set tools/make_test_set.cpp)
target_link_libraries(evr_make_test_set PRIVATE evr_friends_logic)
add_executable(evr_make_set tools/make_set.cpp)
target_link_libraries(evr_make_set PRIVATE evr_friends_logic)

# ---- PC runtime DLL ----
FetchContent_Declare(minhook URL https://github.com/TsudaKageyu/minhook/archive/refs/tags/v1.3.3.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_MakeAvailable(minhook)

# MinHook 1.3.3 ships no CMake project: build its four sources here (BSD-2-Clause).
add_library(evr_minhook STATIC
  ${minhook_SOURCE_DIR}/src/buffer.c ${minhook_SOURCE_DIR}/src/hook.c
  ${minhook_SOURCE_DIR}/src/trampoline.c ${minhook_SOURCE_DIR}/src/hde/hde64.c)
target_include_directories(evr_minhook PUBLIC ${minhook_SOURCE_DIR}/include)

add_library(evr_core STATIC src/core/core_pc.cpp src/core/resources_pc.cpp src/core/ui_text_pc.cpp src/core/frame_pc.cpp
  src/core/events_pc.cpp src/core/actors_pc.cpp src/core/crashlog_pc.cpp src/core/packages_pc.cpp
  src/core/seh_pc.cpp)
target_include_directories(evr_core PUBLIC include)
target_link_libraries(evr_core PUBLIC evr_minhook winhttp)

add_library(evr_runtime SHARED src/runtime_main.cpp src/maps/combat_terminal.cpp src/menu/create_join_pc.cpp src/menu/invite_pc.cpp src/menu/regions_pc.cpp src/menu/config_switch.cpp src/menu/config_switch_pc.cpp
  src/effects/effects_pc.cpp src/voice/receiver.cpp src/voice/voice_pc.cpp src/tablet/volume_panel.cpp src/tablet/volume_page.cpp src/tablet/volume_pc.cpp src/tablet/moderator_call.cpp src/tablet/clip.cpp
  src/tablet/moderator.cpp src/tablet/moderator_page.cpp src/tablet/moderator_site.cpp src/tablet/moderator_panel.cpp
  src/core/script_library_pc.cpp src/party/tablet_friend_pc.cpp src/maps/maps_pc.cpp src/maps/lobby_ask_pc.cpp src/core/gpu_lost_pc.cpp
  src/friends/friends_install_pc.cpp src/friends/friends_panel_resources.cpp src/friends/friends_panel_pc.cpp
  src/logs/logs.cpp src/friends/menu_friends_pack.cpp src/friends/menu_friends_recents.cpp src/friends/menu_friends_profile.cpp src/friends/menu_friends_avatars.cpp
  src/social/social_pc.cpp src/login/login_pc.cpp src/login/sign_in_pc.cpp src/login/sign_in_card.cpp src/login/ovr_platform_pc.cpp src/login/ovr_diag_pc.cpp
  src/login/unlocks_probe_pc.cpp src/cdn/cdn_pc.cpp src/cdn/cdn_store_pc.cpp src/cdn/cdn_terminal_pc.cpp
  src/updates/news_texture_pc.cpp src/updates/updates_pc.cpp
  src/earlyquit/lockout_pc.cpp src/menu/multiplayer_pc.cpp src/menu/settings_page_pc.cpp src/menu/wording_pc.cpp src/menu/queue_pc.cpp
  src/content/content_pc.cpp src/cosmetics/cosmetics_pc.cpp)
# Parties (src/party, tablet parties): built into every runtime DLL, stable and beta alike.
target_sources(evr_runtime PRIVATE src/party/party_pc.cpp)
# EchoCombat (src/combat): its content pack server, DroneFix, PowerBoost and VeilNet, built in. The sources were
# MSVC plugins (EchoCombat's nevr-pack branch): compat.h is included first, shim/ stands in for Detours and nEVR's
# plugin API, and each part's entry points get their own names; combat_pc.cpp starts them.
set(EVR_COMBAT_PARTS content dronefix powerboost veilnet)
foreach(part ${EVR_COMBAT_PARTS})
  target_sources(evr_runtime PRIVATE src/combat/${part}.cpp)
  set_source_files_properties(src/combat/${part}.cpp PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/combat/compat.h;-Wno-unused-function;-Wno-unused-variable;-Wno-cast-function-type"
    COMPILE_DEFINITIONS "NvrPluginInitEx=evr_combat_${part}_init;NvrPluginInit=evr_combat_${part}_init0;NvrPluginShutdown=evr_combat_${part}_shutdown;NvrPluginGetInfo=evr_combat_${part}_info;NvrPluginGetApiVersion=evr_combat_${part}_api;NvrPluginGetCapabilities=evr_combat_${part}_caps;DllMain=evr_combat_${part}_dllmain")
endforeach()
target_sources(evr_runtime PRIVATE src/combat/detours_shim_pc.cpp src/combat/combat_pc.cpp)
target_include_directories(evr_runtime PRIVATE src/combat/shim src/combat)
target_link_libraries(evr_runtime PRIVATE ws2_32)
target_sources(evr_tests PRIVATE tests/combat/test_detours_shim.cpp tests/combat/test_gun_event.cpp src/combat/detours_shim_pc.cpp)
target_include_directories(evr_tests PRIVATE src/combat)
target_link_libraries(evr_tests PRIVATE evr_minhook)
set_target_properties(evr_runtime PROPERTIES OUTPUT_NAME "evr-runtime" PREFIX "")
target_link_libraries(evr_runtime PRIVATE evr_core evr_friends_logic nlohmann_json::nlohmann_json zlibstatic
  bcrypt shell32 psapi)
# zlib's CMake puts zconf.h in its build tree.
target_include_directories(evr_runtime PRIVATE ${zlib_SOURCE_DIR} ${zlib_BINARY_DIR})
if(MINGW)
  # Ship a self-contained DLL: no libstdc++/libgcc/winpthread DLLs next to the game.
  target_link_options(evr_runtime PRIVATE -static -static-libgcc -static-libstdc++)
  target_link_options(evr_tests PRIVATE -static)
  target_link_options(evr_make_test_set PRIVATE -static)
  target_link_options(evr_make_set PRIVATE -static)
endif()

# The evr_runtime login declaration's build and commit (git describe of this tree; "dev" outside git).
execute_process(COMMAND git describe --always --dirty --tags WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE EVR_GIT_BUILD OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE EVR_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
# This build's own version, the workspace Cargo.toml's (the release's and the Quest's number).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../Cargo.toml" EVR_CARGO_VERSION REGEX "^version = ")
string(REGEX REPLACE "^version = \"([^\"]+)\".*" "\\1" EVR_CARGO_VERSION "${EVR_CARGO_VERSION}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../Cargo.toml")
target_compile_definitions(evr_runtime PRIVATE EVR_VERSION="${EVR_CARGO_VERSION}")
if(EVR_GIT_BUILD)
  target_compile_definitions(evr_runtime PRIVATE EVR_BUILD="${EVR_GIT_BUILD}" EVR_COMMIT="${EVR_GIT_COMMIT}")
endif()
