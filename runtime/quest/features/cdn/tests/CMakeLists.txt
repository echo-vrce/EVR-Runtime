# The CDN's test program for the device (README.md "Tests"). Included by runtime/quest/CMakeLists.txt with the other tests.
find_package(Threads REQUIRED)
add_executable(cdn_test cdn_test.cpp ../cdn_packs_quest.cpp ../cdn_terminal_quest.cpp ../../uitext/uitext_quest.cpp)
target_link_libraries(cdn_test PRIVATE evr_quest_cdn_store Threads::Threads)
foreach(lib r15 vrapi)
    add_library(cdn_standin_${lib} SHARED standin_r15.cpp)
    set_target_properties(cdn_standin_${lib} PROPERTIES PREFIX "" OUTPUT_NAME "lib${lib}"
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/libs)
    # as the game's libraries: they import open, not the checked __open_2
    target_compile_options(cdn_standin_${lib} PRIVATE -U_FORTIFY_SOURCE)
    target_link_options(cdn_standin_${lib} PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,--build-id)
endforeach()
