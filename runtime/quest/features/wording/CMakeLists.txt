# The wording feature of the Quest runtime: a static library over the hook engine. From runtime/quest/CMakeLists.txt:
#   add_subdirectory(features/wording)  then link evr_quest_wording.
# The table is runtime/src/menu/wording.h (the PC one, unchanged), hence the include of runtime/src.
set(EVR_QUEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../..)
add_library(evr_quest_wording STATIC wording_quest.cpp)
target_include_directories(evr_quest_wording PUBLIC ${EVR_QUEST_DIR} ${EVR_QUEST_DIR}/../src)
target_compile_definitions(evr_quest_wording PRIVATE EVR_QUEST_VERSION="${EVR_QUEST_VERSION}")
target_link_libraries(evr_quest_wording PUBLIC evr_quest_core)
