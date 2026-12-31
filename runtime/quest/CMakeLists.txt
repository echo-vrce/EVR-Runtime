# EVR-Runtime, Quest half: evr-runtime.so for arm64-v8a plus its test programs. No dependency beyond the NDK.
#   cmake -S runtime/quest -B build-quest -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
#     -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
#   cmake --build build-quest
# Also builds on AArch64 Linux with a plain compiler (that is how the tests run in a container; README.md).
cmake_minimum_required(VERSION 3.22)
project(evr_runtime_quest LANGUAGES C CXX ASM)

if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    message(FATAL_ERROR "runtime/quest is AArch64 only (got ${CMAKE_SYSTEM_PROCESSOR})")
endif()

# One version for the whole project: the workspace Cargo.toml.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../../Cargo.toml" _evr_v REGEX "^version = ")
string(REGEX REPLACE "^version = \"([^\"]+)\".*" "\\1" EVR_QUEST_VERSION "${_evr_v}")
message(STATUS "evr-runtime (quest) version ${EVR_QUEST_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra)

add_library(evr_quest_core STATIC
    hook/arm64_reloc.cpp
    hook/hook.cpp
    hook/import_hook.cpp
    module/module.cpp
    log/log.cpp
    crash/crash.cpp     # lane CS1: the [EVR.CRASH] handler (crash/crash.h)
    crash/freeze.cpp    # where every thread was when the game froze (crash/freeze.h)
    crash/guard.cpp)    # lane CS1: the hook-read guard, header-only (crash/guard.h)
target_include_directories(evr_quest_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(ANDROID)
    target_link_libraries(evr_quest_core PUBLIC log)
endif()

# The platform layer (platform/README.md): HTTP(S) on crates/evr-http-quest (build that Rust library first:
# quest/build.sh does), files, data folder, evr::Log, SHA-256, Ed25519. Its own tests are built from its own folder.
set(EVR_QUEST_PLATFORM_TESTS OFF)
add_subdirectory(platform)

add_library(evr-runtime SHARED runtime_quest.cpp selfcheck.S game/game.cpp)
set_target_properties(evr-runtime PROPERTIES PREFIX "" OUTPUT_NAME "evr-runtime"
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_compile_definitions(evr-runtime PRIVATE EVR_QUEST_VERSION="${EVR_QUEST_VERSION}")
target_link_libraries(evr-runtime PRIVATE evr_quest_core evr_quest_platform)
# Features (lane P1's integrator lines for cosmetics; wording by lane B6). Each is a static library over evr_quest_core.
add_subdirectory(features/cosmetics)
add_subdirectory(features/wording)
target_link_libraries(evr-runtime PRIVATE evr_quest_cosmetics evr_quest_wording)

# Friends (lane P2), the asset client (lane Q1) and the resources module (lane R1), wired by lane B7 with their READMEs'
# integrator lines. Both downloads are pinned by SHA-256: nlohmann/json (friends' and the CDN's JSON) and zstd (its
# header only: friends_package.h includes zstd.h; nothing calls a zstd function).
include(FetchContent)
FetchContent_Declare(evrq_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_Declare(evrq_zstd URL https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz
    URL_HASH SHA256=8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1 DOWNLOAD_EXTRACT_TIMESTAMP ON)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(evrq_json)
FetchContent_Populate(evrq_zstd)
add_library(evr_quest_friends STATIC features/friends/friends_roster.cpp features/friends/friends_quest.cpp)
target_include_directories(evr_quest_friends PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${evrq_zstd_SOURCE_DIR}/lib)
target_link_libraries(evr_quest_friends PUBLIC evr_quest_core evr_quest_platform nlohmann_json::nlohmann_json)
# The FRIENDS panel in the menu: the PC's panel (runtime/src/friends) over the Quest's game calls.
target_sources(evr-runtime PRIVATE features/friends/panel_quest.cpp ../src/friends/menu_friends_pack.cpp
    ../src/friends/menu_friends_profile.cpp ../src/friends/menu_friends_avatars.cpp ../src/friends/menu_friends_recents.cpp ../src/logs/logs.cpp)
# The CDN (features/cdn). It unpacks zips (zlib, in the NDK) and rewrites manifests (zstd: its sources, no assembly).
file(GLOB EVRQ_ZSTD_SRC ${evrq_zstd_SOURCE_DIR}/lib/common/*.c ${evrq_zstd_SOURCE_DIR}/lib/compress/*.c
    ${evrq_zstd_SOURCE_DIR}/lib/decompress/*.c)
add_library(evr_quest_zstd STATIC ${EVRQ_ZSTD_SRC})
target_include_directories(evr_quest_zstd PUBLIC ${evrq_zstd_SOURCE_DIR}/lib)
target_compile_options(evr_quest_zstd PRIVATE -w)
add_library(evr_quest_cdn_store STATIC features/cdn/cdn_net.cpp features/cdn/cdn_store_quest.cpp
    features/cdn/cdn_content_quest.cpp features/cdn/cdn_redirect.cpp
    features/cdn/cdn_sight.cpp features/cdn/cdn_sight_data.S)
set_property(SOURCE features/cdn/cdn_sight_data.S PROPERTY INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/features/cdn)
target_include_directories(evr_quest_cdn_store PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(evr_quest_cdn_store PUBLIC evr_quest_core evr_quest_platform evr_quest_zstd nlohmann_json::nlohmann_json z)
# A map's own scripts (features/mapscripts): EchoConstruct's script host, compiled here. Its checker is Rust and comes with
# libevr_http_quest.a. Multiply and add stay two steps, as on PC.
set(ECHOCONSTRUCT_LOADER ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/echoconstruct/loader)
file(GLOB SCRIPT_HOST_SRC CONFIGURE_DEPENDS ${ECHOCONSTRUCT_LOADER}/script-host/*.cpp)
add_library(evr_quest_script_host STATIC ${SCRIPT_HOST_SRC})
target_compile_features(evr_quest_script_host PUBLIC cxx_std_20)
target_compile_options(evr_quest_script_host PRIVATE -ffp-contract=off)
target_include_directories(evr_quest_script_host PUBLIC ${ECHOCONSTRUCT_LOADER})
target_link_libraries(evr_quest_script_host PUBLIC evr_quest_platform)
# In the runtime itself, not in a static library: --exclude-libs would hide setup_bindings from the game.
target_sources(evr-runtime PRIVATE features/mapscripts/mapscripts_quest.cpp)
target_link_libraries(evr-runtime PRIVATE evr_quest_script_host)
target_sources(evr-runtime PRIVATE features/cdn/cdn_install.cpp features/cdn/cdn_observers.cpp features/cdn/cdn_packs_quest.cpp
    features/cdn/cdn_terminal_quest.cpp)
target_include_directories(evr-runtime PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src ${evrq_zstd_SOURCE_DIR}/lib)
target_link_libraries(evr-runtime PRIVATE evr_quest_cdn_store)
add_subdirectory(features/resources)
target_link_libraries(evr-runtime PRIVATE evr_quest_friends evr_quest_resources nlohmann_json::nlohmann_json)

# The six features of lanes U1, Y1 and E1, wired by lane B8 with their READMEs' integrator lines. No new download:
# social, party and invite use the nlohmann/json above; earlyquit and invite include runtime/src (already above).
add_subdirectory(features/updates)
add_subdirectory(features/createjoin)
target_link_libraries(evr_quest_wording PUBLIC evr_quest_updates)  # wording's SetText hands texts to updates
add_library(evr_quest_social STATIC features/social/social_token.cpp features/social/social_quest.cpp)
target_include_directories(evr_quest_social PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(evr_quest_social PUBLIC evr_quest_core evr_quest_platform nlohmann_json::nlohmann_json)
add_library(evr_quest_party STATIC features/party/party_object.cpp features/party/party_quest.cpp)
target_include_directories(evr_quest_party PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(evr_quest_party PUBLIC evr_quest_social evr_quest_friends evr_quest_core
    nlohmann_json::nlohmann_json)
target_sources(evr-runtime PRIVATE features/earlyquit/earlyquit_core.cpp features/earlyquit/earlyquit_quest.cpp
    features/invite/invite_logic.cpp features/invite/invite_quest.cpp features/uitext/uitext_quest.cpp)
# Lane U2's features/regions (0.10.4 SERVER REGION), wired by lane B11 with U2's integrator line.
target_sources(evr-runtime PRIVATE features/regions/regions_logic.cpp features/regions/regions_quest.cpp features/regions/guild_hint.cpp features/regions/guild_row_logic.cpp features/regions/guild_row_hooks.cpp)
# CHANGE CONFIG: the PC's feature over the Quest's canvas calls and restart.
target_sources(evr-runtime PRIVATE features/configswitch/configswitch_quest.cpp ../src/menu/config_switch.cpp)
# Lane VS1's features/veilnet (stage A only: looks at the game's broadcaster behind evr-observe-veilnet, sends nothing).
target_sources(evr-runtime PRIVATE features/veilnet/veilnet_core.cpp features/veilnet/veilnet_quest.cpp)
# Lane ST1's features/station (stage A only: logs what the equipment station reads for its cells, writes nothing).
target_sources(evr-runtime PRIVATE features/actors/actors_quest.cpp)  # evr/actors.h, evr/events.h
target_sources(evr-runtime PRIVATE features/scripts/scripts_quest.cpp  # scripts from outside the APK
    features/scripts/script_patches.cpp features/queue/queue_quest.cpp)
target_sources(evr-runtime PRIVATE features/station/station_core.cpp features/station/station_quest.cpp)
# EchoCombat's PC half and the Christmas lobby (features/combat, features/maps), behind evr-on-combat / evr-on-maps.
target_sources(evr-runtime PRIVATE features/combat/combat_quest.cpp features/maps/maps_quest.cpp
    features/maps/manifest_mem.cpp)
# The frame profiler, the pipeline cache saver and the menu's sharpening, each behind its evr-on- file.
target_sources(evr-runtime PRIVATE features/profiler/profiler_quest.cpp features/profiler/draw_census.cpp features/pipelines/pipelines_quest.cpp
    features/sharpmenu/sharpmenu_quest.cpp features/nullbuffers/nullbuffers_quest.cpp
    features/gameheap/gameheap_quest.cpp
    features/fullview/fullview_quest.cpp features/drawset/drawset_quest.cpp features/leandraw/leandraw_quest.cpp features/framewait/framewait_quest.cpp features/vkheap/vkheap_quest.cpp features/settingspage/settingspage_quest.cpp
    features/quit/quit_quest.cpp features/effects/effects_quest.cpp features/gunvent/gunvent_quest.cpp features/voice/voice_quest.cpp ../src/voice/receiver.cpp
    features/tablet/volume_quest.cpp ../src/tablet/volume_panel.cpp ../src/tablet/volume_page.cpp
    ../src/tablet/moderator.cpp ../src/tablet/moderator_page.cpp ../src/tablet/moderator_site.cpp ../src/tablet/moderator_call.cpp ../src/tablet/moderator_panel.cpp features/arena/arena_quest.cpp
    features/foveation/foveation_quest.cpp
    features/permissions/permissions_quest.cpp)
target_link_libraries(evr-runtime PRIVATE evr_quest_updates evr_quest_createjoin evr_quest_social evr_quest_party android)
# Sign-in (features/login). EVR_QUEST_HTTP_KEY: the community server's RPC key, given at release, never in git.
target_sources(evr-runtime PRIVATE features/login/login_core.cpp features/login/login_quest.cpp
    features/login/sign_in_quest.cpp ../src/login/sign_in_card.cpp)
# The login declaration's build and commit, as on PC (runtime/CMakeLists.txt).
execute_process(COMMAND git describe --always --dirty --tags WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE EVR_GIT_BUILD OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE EVR_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(EVR_GIT_BUILD)
    set_property(SOURCE features/login/login_quest.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "EVR_BUILD=\"${EVR_GIT_BUILD}\"" "EVR_COMMIT=\"${EVR_GIT_COMMIT}\"")
endif()
set(EVR_QUEST_HTTP_KEY "" CACHE STRING "Atlas runtime HTTP key for the device sign-in RPCs")
if(EVR_QUEST_HTTP_KEY)
    set_property(SOURCE features/login/login_quest.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "EVR_QUEST_HTTP_KEY=\"${EVR_QUEST_HTTP_KEY}\"")
endif()
target_compile_options(evr-runtime PRIVATE -ffunction-sections -fdata-sections)
target_link_options(evr-runtime PRIVATE -Wl,--no-undefined -Wl,-z,relro -Wl,-z,now -Wl,--gc-sections
    -Wl,--exclude-libs,ALL)  # the static libraries' symbols stay inside: EvrRuntimeStart and setup_bindings are the exports

option(EVR_QUEST_TESTS "Build the test programs" ON)
if(EVR_QUEST_TESTS)
    find_package(Threads REQUIRED)
    add_executable(reloc_test tests/reloc_test.cpp)
    target_include_directories(reloc_test PRIVATE tests)
    target_link_libraries(reloc_test PRIVATE evr_quest_core)

    add_executable(e2e_test tests/e2e_test.cpp tests/e2e_funcs.S)
    target_link_libraries(e2e_test PRIVATE evr_quest_core Threads::Threads)

    add_library(evrt SHARED tests/libevrt.cpp)
    target_compile_options(evrt PRIVATE -fno-builtin)
    target_link_options(evrt PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,--build-id)
    add_executable(module_test tests/module_test.cpp)
    target_compile_options(module_test PRIVATE -fno-builtin)
    target_link_libraries(module_test PRIVATE evr_quest_core evrt)

    add_executable(bti_test tests/bti_test.cpp tests/bti_funcs.S)
    target_compile_options(bti_test PRIVATE -mbranch-protection=standard)
    target_link_libraries(bti_test PRIVATE evr_quest_core)

    add_executable(runtime_start_test tests/runtime_start_test.cpp)
    target_link_libraries(runtime_start_test PRIVATE ${CMAKE_DL_LIBS})

    # The unknown-build rule, off the game: a library NAMED libr15.so that is not the game's (wrong md5 and build id),
    # loaded before evr-runtime.so; the runtime must log "not the known build" and install nothing.
    add_library(fake_r15 SHARED tests/fake_libr15.cpp)
    set_target_properties(fake_r15 PROPERTIES PREFIX "" OUTPUT_NAME "libr15")
    target_link_options(fake_r15 PRIVATE -Wl,--build-id)
    add_executable(identity_test tests/identity_test.cpp)
    target_link_libraries(identity_test PRIVATE ${CMAKE_DL_LIBS})
    # Event write-back, build list, scripts from outside the APK; runs on a device or emulator.
    add_executable(kit_test tests/kit_test.cpp features/scripts/scripts_quest.cpp features/mapscripts/mapscripts_quest.cpp)
    target_link_libraries(kit_test PRIVATE evr_quest_core evr_quest_script_host ${CMAKE_DL_LIBS})
    add_library(kit_script SHARED tests/kit_script.cpp)
    set_target_properties(kit_script PROPERTIES PREFIX "" OUTPUT_NAME "lib0123456789abcdef")
    add_subdirectory(features/cdn/tests)
endif()
