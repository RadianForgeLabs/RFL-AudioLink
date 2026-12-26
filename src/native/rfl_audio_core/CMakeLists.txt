cmake_minimum_required(VERSION 3.24)

add_library(rfl_audio_core STATIC
    src/format_converter.cpp
    src/resampler.cpp
    src/delay_line.cpp
    src/sync_controller.cpp
    src/signal_generator.cpp
)

target_include_directories(rfl_audio_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(rfl_audio_core PUBLIC cxx_std_20)
