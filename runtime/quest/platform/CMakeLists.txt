# The Quest platform layer (README.md): HTTP(S), files, paths, log, SHA-256, Ed25519 for evr-runtime.so.
# Builds on its own (the tests) or by add_subdirectory(platform) from runtime/quest/CMakeLists.txt (target
# evr_quest_platform). The Rust part is built first with cargo-ndk:
#   cargo ndk -t arm64-v8a --platform 29 build --release --locked -p evr-http-quest
# and found at EVR_HTTP_QUEST_LIB (default: the workspace's target folder for aarch64-linux-android).
cmake_minimum_required(VERSION 3.22)
project(evr_quest_platform LANGUAGES C CXX)
include(FetchContent)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

get_filename_component(EVR_REPO "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(EVR_HTTP_QUEST_LIB "${EVR_REPO}/target/aarch64-linux-android/release/libevr_http_quest.a"
    CACHE FILEPATH "libevr_http_quest.a built by cargo for this target")
if(NOT EXISTS "${EVR_HTTP_QUEST_LIB}")
    message(FATAL_ERROR "build crates/evr-http-quest first (see the top of this file); not found: ${EVR_HTTP_QUEST_LIB}")
endif()
add_library(evr_http_quest STATIC IMPORTED)
set_target_properties(evr_http_quest PROPERTIES IMPORTED_LOCATION "${EVR_HTTP_QUEST_LIB}")

# Every download is pinned by sha256 (the PC CMakeLists fetches the same versions unpinned).
FetchContent_Declare(evrq_monocypher URL https://monocypher.org/download/monocypher-4.0.2.tar.gz
    URL_HASH SHA256=38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_MakeAvailable(evrq_monocypher)
set(MONO ${evrq_monocypher_SOURCE_DIR}/src)
add_library(evr_quest_monocypher STATIC ${MONO}/monocypher.c ${MONO}/optional/monocypher-ed25519.c)
target_include_directories(evr_quest_monocypher PUBLIC ${MONO} ${MONO}/optional)

add_library(evr_quest_platform STATIC http_quest.cpp files_quest.cpp crypto_quest.cpp)
target_include_directories(evr_quest_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/.. ${EVR_REPO}/runtime/include)
target_link_libraries(evr_quest_platform PUBLIC evr_quest_monocypher evr_http_quest ${CMAKE_DL_LIBS} m)
# The Rust archive's symbols have default visibility: without this, a shared library that links it exports thousands
# of them (and the linker cannot drop them). Applies to whatever links evr_quest_platform (evr-runtime.so).
target_link_options(evr_quest_platform INTERFACE "-Wl,--exclude-libs,libevr_http_quest.a"
    "-Wl,--exclude-libs,libevr_quest_monocypher.a")
if(ANDROID)
    target_link_libraries(evr_quest_platform PUBLIC log)
endif()

option(EVR_QUEST_PLATFORM_TESTS "Build the platform tests, the CDN tests and the size probe" ON)
if(EVR_QUEST_PLATFORM_TESTS)
    find_package(Threads REQUIRED)
    FetchContent_Declare(evrq_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_Declare(evrq_gtest URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
        URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_Declare(evrq_zstd URL https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz
        URL_HASH SHA256=8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1 DOWNLOAD_EXTRACT_TIMESTAMP ON)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(evrq_json evrq_gtest)
    FetchContent_Populate(evrq_zstd)  # sources only: the few files are compiled below
    file(GLOB ZSTD_SRC ${evrq_zstd_SOURCE_DIR}/lib/common/*.c ${evrq_zstd_SOURCE_DIR}/lib/compress/*.c
        ${evrq_zstd_SOURCE_DIR}/lib/decompress/*.c)
    add_library(evrq_zstd_static STATIC ${ZSTD_SRC})
    target_include_directories(evrq_zstd_static PUBLIC ${evrq_zstd_SOURCE_DIR}/lib)

    add_executable(platform_test tests/platform_test.cpp)
    target_link_libraries(platform_test PRIVATE evr_quest_platform nlohmann_json::nlohmann_json Threads::Threads)

    foreach(t test_cdn_index test_cdn_catalog)
        add_executable(${t} ${EVR_REPO}/runtime/tests/cdn/${t}.cpp)
        target_include_directories(${t} PRIVATE ${EVR_REPO}/runtime/include ${EVR_REPO}/runtime/src)
        target_link_libraries(${t} PRIVATE GTest::gtest_main nlohmann_json::nlohmann_json evrq_zstd_static)
    endforeach()

    # What the layer adds to evr-runtime.so: two shared libraries alike but for the platform calls (README.md).
    foreach(p size_probe size_empty)
        add_library(${p} SHARED tests/${p}.cpp)
        set_target_properties(${p} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
        target_link_options(${p} PRIVATE -Wl,--gc-sections -Wl,--no-undefined -Wl,-z,relro -Wl,-z,now)
        target_compile_options(${p} PRIVATE -ffunction-sections -fdata-sections)
    endforeach()
    target_link_libraries(size_probe PRIVATE evr_quest_platform)
    target_include_directories(size_empty PRIVATE ${EVR_REPO}/runtime/include)
endif()
