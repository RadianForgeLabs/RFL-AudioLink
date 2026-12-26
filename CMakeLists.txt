cmake_minimum_required(VERSION 3.24)

project(RFL-AudioLink
    VERSION 1.0.0
    DESCRIPTION "RadianForgeLabs Multi-Bluetooth Audio Engine and Windows Application"
    LANGUAGES CXX C
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/W4 /permissive- /Zc:__cplusplus /EHsc /utf-8 /MP /Gy)
    add_link_options($<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    add_compile_definitions(
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A00000C
    )
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

option(RFL_BUILD_TESTS "Build native unit tests" ON)
option(RFL_BUILD_CLI "Build diagnostic and prototype CLI" ON)
option(RFL_BUILD_HOST "Build background IPC engine host" ON)
option(RFL_ENABLE_GTEST "Try finding GoogleTest for native unit tests" OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

add_subdirectory(src/native/rfl_audio_core)
add_subdirectory(src/native/rfl_audio_win)
add_subdirectory(src/native/rfl_audio_engine)

if(RFL_BUILD_CLI)
    add_subdirectory(src/native/rfl_audiolink_cli)
endif()

if(RFL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/native)
endif()
