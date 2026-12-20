# The UPDATES card and panel of the Quest runtime: a static library over the resources registry (features/resources)
# and the log function of evr_quest_core. The pure logic is the PC's (runtime/src/updates/updates_level.h,
# updates_panel.h), hence the include of runtime/src.
#   From runtime/quest/CMakeLists.txt, after add_subdirectory(features/resources):
#     add_subdirectory(features/updates)  then link evr_quest_updates.
#   Standalone (proves it compiles on its own; builds evr_quest_core and evr_quest_resources itself):
#     cmake -S runtime/quest/features/updates -B build-upd -G Ninja [NDK toolchain flags as in runtime/quest]
cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(evr_quest_updates LANGUAGES C CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_compile_options(-Wall -Wextra)
endif()

set(EVR_QUEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../..)
if(NOT TARGET evr_quest_resources)
    add_subdirectory(${EVR_QUEST_DIR}/features/resources ${CMAKE_CURRENT_BINARY_DIR}/resources)
endif()

add_library(evr_quest_updates STATIC updates_quest.cpp)
target_include_directories(evr_quest_updates PUBLIC ${EVR_QUEST_DIR} ${EVR_QUEST_DIR}/../include ${EVR_QUEST_DIR}/../src)
target_link_libraries(evr_quest_updates PUBLIC evr_quest_resources evr_quest_core ${CMAKE_DL_LIBS})
