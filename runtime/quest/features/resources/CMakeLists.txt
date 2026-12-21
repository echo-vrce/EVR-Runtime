# The resources feature of the Quest runtime: a static library (the PC registry API of evr/resources.h and
# evr/packages.h, the slot chain, the package observer) over the log function of evr_quest_core.
#   From runtime/quest/CMakeLists.txt:  add_subdirectory(features/resources)  then link evr_quest_resources.
#   Standalone (proves it compiles on its own; builds evr_quest_core from ../../ itself):
#     cmake -S runtime/quest/features/resources -B build-res -G Ninja [NDK toolchain flags as in runtime/quest]
cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(evr_quest_resources LANGUAGES C CXX)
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

add_library(evr_quest_resources STATIC resources_core.cpp resources_quest.cpp packages_quest.cpp)
# runtime/quest (log/, game/pins.h, features/...) and runtime/include (evr/resources.h, evr/packages.h, evr/symbol.h).
target_include_directories(evr_quest_resources PUBLIC ${EVR_QUEST_DIR} ${EVR_QUEST_DIR}/../include)
target_link_libraries(evr_quest_resources PUBLIC evr_quest_core ${CMAKE_DL_LIBS})
