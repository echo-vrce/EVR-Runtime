# The cosmetics feature of the Quest runtime: a static library over the hook engine and module tools.
#   From runtime/quest/CMakeLists.txt:  add_subdirectory(features/cosmetics)  then link evr_quest_cosmetics.
#   Standalone (proves it compiles on its own; builds evr_quest_core from ../../ itself):
#     cmake -S runtime/quest/features/cosmetics -B build-cos -G Ninja [NDK toolchain flags as in runtime/quest]
cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(evr_quest_cosmetics LANGUAGES C CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_compile_options(-Wall -Wextra)
endif()

set(EVR_QUEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../..)
if(NOT TARGET evr_quest_core)
    add_library(evr_quest_core STATIC
        ${EVR_QUEST_DIR}/hook/arm64_reloc.cpp
        ${EVR_QUEST_DIR}/hook/hook.cpp
        ${EVR_QUEST_DIR}/hook/import_hook.cpp
        ${EVR_QUEST_DIR}/module/module.cpp
        ${EVR_QUEST_DIR}/log/log.cpp)
    target_include_directories(evr_quest_core PUBLIC ${EVR_QUEST_DIR})
    if(ANDROID)
        target_link_libraries(evr_quest_core PUBLIC log)
    endif()
endif()

add_library(evr_quest_cosmetics STATIC cosmetics_quest.cpp)
# runtime/quest (hook/, log/, module/, game/pins.h, features/...) and runtime/include (evr/symbol.h, header-only).
target_include_directories(evr_quest_cosmetics PUBLIC ${EVR_QUEST_DIR} ${EVR_QUEST_DIR}/../include)
target_link_libraries(evr_quest_cosmetics PUBLIC evr_quest_core)
