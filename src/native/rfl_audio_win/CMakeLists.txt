cmake_minimum_required(VERSION 3.24)

add_library(rfl_audio_win STATIC
    src/device_enumerator.cpp
    src/endpoint_volume_watcher.cpp
    src/acoustic_calibrator.cpp
    src/wasapi_capture.cpp
    src/output_pipeline.cpp
    src/multi_output_engine.cpp
    src/ipc_server.cpp
)

target_include_directories(rfl_audio_win
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(rfl_audio_win
    PUBLIC
        rfl_audio_core
    PRIVATE
        ole32
        mmdevapi
        avrt
        uuid
        cfgmgr32
        advapi32
        propsys
)

target_compile_features(rfl_audio_win PUBLIC cxx_std_20)
