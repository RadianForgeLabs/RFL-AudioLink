cmake_minimum_required(VERSION 3.24)

add_library(rfl_audio_engine SHARED
    src/c_api.cpp
)

target_include_directories(rfl_audio_engine
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../rfl_audiolink_capi/include
)

target_compile_definitions(rfl_audio_engine PRIVATE RFL_AUDIO_ENGINE_EXPORTS)
target_link_libraries(rfl_audio_engine PRIVATE rfl_audio_win rfl_audio_core)
target_compile_features(rfl_audio_engine PUBLIC cxx_std_20)

if(RFL_BUILD_HOST)
    add_executable(rfl_audio_host
        src/host_main.cpp
    )
    target_link_libraries(rfl_audio_host PRIVATE rfl_audio_win rfl_audio_core)
    target_compile_features(rfl_audio_host PUBLIC cxx_std_20)
endif()
