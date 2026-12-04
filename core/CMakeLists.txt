# Kerf core: the sampler engine, with no user interface and no audio-device code.
#
#   cmake -S core -B build/core && cmake --build build/core && ctest --test-dir build/core
#
# The handheld project (../handheld) pulls this in with add_subdirectory.

cmake_minimum_required(VERSION 3.16)
project(kerf_core LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_kerf_top_level ON)
else()
    set(_kerf_top_level OFF)
endif()

if(_kerf_top_level AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# dr_wav.h, dr_mp3.h and dr_flac.h (single-file decoders, public domain / MIT-0).
set(KERF_THIRD_PARTY_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party" CACHE PATH
    "Folder that holds dr_wav.h, dr_mp3.h, dr_flac.h and font8x8_*.h")

option(KERF_BUILD_CORE_TESTS "Build and register the core tests" ${_kerf_top_level})

find_package(Threads REQUIRED)

add_library(kerf_core STATIC
    src/engine.cpp
    src/project.cpp
    src/sample.cpp
    src/voice.cpp)

target_compile_features(kerf_core PUBLIC cxx_std_20)
target_include_directories(kerf_core PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(kerf_core PRIVATE "${KERF_THIRD_PARTY_DIR}")
target_link_libraries(kerf_core PUBLIC Threads::Threads)

if(MSVC)
    target_compile_options(kerf_core PRIVATE /utf-8 /W3)
else()
    target_compile_options(kerf_core PRIVATE -Wall -Wextra)
endif()

# Resona's DSP (the ambient resynthesis program, see handheld/PLAN-RESONA.md): no user interface,
# no audio-device code, nothing allocated while rendering.
add_library(resona_core STATIC
    src/resona/character.cpp
    src/resona/convolver.cpp
    src/resona/fft.cpp
    src/resona/harmony.cpp
    src/resona/pitch.cpp
    src/resona/resona_engine.cpp
    src/resona/space.cpp
    src/resona/synth.cpp)

target_compile_features(resona_core PUBLIC cxx_std_20)
target_include_directories(resona_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

if(MSVC)
    target_compile_options(resona_core PRIVATE /utf-8 /W3)
else()
    target_compile_options(resona_core PRIVATE -Wall -Wextra)
endif()

# Times Resona's DSP as a share of one core (see core/tools/resona_bench.cpp).
add_executable(resona_bench tools/resona_bench.cpp)
target_link_libraries(resona_bench PRIVATE resona_core)

# Renders the engine to a WAV file, for listening and for comparing with the web app.
add_executable(resona_render tools/resona_render.cpp)
target_link_libraries(resona_render PRIVATE resona_core)

# The tiny test framework, shared with the handheld tests.
add_library(kerf_minitest INTERFACE)
target_include_directories(kerf_minitest INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/tests")

# main() for test programs that only need the framework's runner.
add_library(kerf_test_main STATIC tests/test_main.cpp)
target_link_libraries(kerf_test_main PUBLIC kerf_minitest)
target_compile_features(kerf_test_main PUBLIC cxx_std_20)

if(KERF_BUILD_CORE_TESTS)
    enable_testing()

    add_executable(kerf_core_tests
        tests/test_engine_parity.cpp
        tests/test_core_new.cpp
        tests/test_project.cpp
        tests/test_sequencer.cpp)
    target_link_libraries(kerf_core_tests PRIVATE kerf_core kerf_test_main)

    if(MSVC)
        target_compile_options(kerf_core_tests PRIVATE /utf-8 /W3)
    else()
        target_compile_options(kerf_core_tests PRIVATE -Wall -Wextra)
    endif()

    add_test(NAME kerf_core_tests COMMAND kerf_core_tests)

    add_executable(resona_core_tests
        tests/test_resona_dsp.cpp
        tests/test_resona_engine.cpp
        tests/test_resona_harmony.cpp
        tests/test_resona_synth.cpp)
    target_link_libraries(resona_core_tests PRIVATE resona_core kerf_test_main)

    if(MSVC)
        target_compile_options(resona_core_tests PRIVATE /utf-8 /W3)
    else()
        target_compile_options(resona_core_tests PRIVATE -Wall -Wextra)
    endif()

    add_test(NAME resona_core_tests COMMAND resona_core_tests)
endif()
