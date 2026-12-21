# The CREATE GAME / JOIN VIA CODE cards of the Quest runtime: a static library over the resources registry
# (features/resources). The byte logic is the PC's (runtime/src/menu/menu_page.h, menu_slots.h).
#   From runtime/quest/CMakeLists.txt, after add_subdirectory(features/resources):
#     add_subdirectory(features/createjoin)  then link evr_quest_createjoin.
#   Standalone: cmake -S runtime/quest/features/createjoin -B build-cj -G Ninja [NDK toolchain flags]
cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(evr_quest_createjoin LANGUAGES C CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_compile_options(-Wall -Wextra)
endif()

set(EVR_QUEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../..)
if(NOT TARGET evr_quest_resources)
    add_subdirectory(${EVR_QUEST_DIR}/features/resources ${CMAKE_CURRENT_BINARY_DIR}/resources)
endif()

add_library(evr_quest_createjoin STATIC createjoin_quest.cpp)
target_include_directories(evr_quest_createjoin PUBLIC ${EVR_QUEST_DIR} ${EVR_QUEST_DIR}/../include
                           ${EVR_QUEST_DIR}/../src)
target_link_libraries(evr_quest_createjoin PUBLIC evr_quest_resources evr_quest_core)
