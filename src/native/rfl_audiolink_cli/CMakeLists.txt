cmake_minimum_required(VERSION 3.24)

add_executable(rfl_audiolink_cli
    src/main.cpp
)

target_link_libraries(rfl_audiolink_cli PRIVATE rfl_audio_win rfl_audio_core psapi)
target_compile_features(rfl_audiolink_cli PUBLIC cxx_std_20)
