cmake_minimum_required(VERSION 3.25)
project(rex_midi_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(sdk "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(CATCH_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${sdk}/thirdparty/catch2" catch2 EXCLUDE_FROM_ALL)
add_executable(midi_tests
    ../unit/input/midi_drums_test.cpp
    ../unit/input/midi_assignment_test.cpp
    "${sdk}/src/input/midi/midi_drums_state.cpp"
    "${sdk}/src/input/sdl/midi_input.cpp"
    "${sdk}/src/input/device_assignment.cpp")
target_include_directories(midi_tests PRIVATE "${sdk}/src" "${sdk}/include")
target_link_libraries(midi_tests PRIVATE Catch2::Catch2WithMain)
if(WIN32)
    target_link_libraries(midi_tests PRIVATE winmm)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(midi_tests PRIVATE -Wall -Wextra -Wconversion -Wshadow -Werror)
endif()
enable_testing()
add_test(NAME midi_input COMMAND midi_tests "[midi]")
